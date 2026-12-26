#include "pch.h"
#include "tray.h"
#include "wins.h"
#include "gfx.h"
#include "util.h"

namespace tray {

using namespace winrt;

namespace {

const wchar_t* kTrayClass = L"Shell_TrayWnd";
const DWORD kTraySignature = 0x34753423;

// NOTIFYICONDATA como viaja dentro do WM_COPYDATA: identificadores sempre com 32 bits.
struct NotifyData32
{
    DWORD cbSize;
    DWORD hWnd;
    UINT uID;
    UINT uFlags;
    UINT uCallbackMessage;
    DWORD hIcon;
    WCHAR szTip[128];
    DWORD dwState;
    DWORD dwStateMask;
    WCHAR szInfo[256];
    UINT uVersion;
    WCHAR szInfoTitle[64];
    DWORD dwInfoFlags;
    GUID guidItem;
    DWORD hBalloonIcon;
};
struct TrayMessage
{
    DWORD signature;
    DWORD message;
    NotifyData32 nid;
};
static_assert(sizeof(NotifyData32) == 956, "layout do NOTIFYICONDATA de 32 bits");

struct IconIdentifier
{
    DWORD magic;
    DWORD message; // 1: canto superior esquerdo · 2: canto inferior direito
    DWORD cbSize;
    DWORD padding;
    DWORD hWnd;
    UINT uID;
    GUID guidItem;
};

struct Entry
{
    int key = 0;
    HWND hwnd = nullptr;
    UINT uid = 0;
    GUID guid{};
    bool hasGuid = false;
    UINT callback = 0;
    UINT version = 0;
    bool hidden = false;
    std::wstring tip;
    com_ptr<ID2D1Bitmap1> bmp;
    uint64_t iconHash = 0;
    RECT rect{};
};

std::vector<Entry> g_entries;
std::vector<Icon> g_public;
std::vector<std::function<void()>> g_listeners;
HWND g_fake = nullptr;
UINT_PTR g_timer = 0;
int g_nextKey = 1;
bool g_notifyQueued = false;
bool g_classRegistered = false;

HWND findReal()
{
    // a barra verdadeira pertence ao processo do shell (Explorer); se não der para
    // saber qual é, serve a primeira que não for a nossa
    DWORD me = GetCurrentProcessId(), shellPid = 0;
    if (HWND sh = GetShellWindow()) GetWindowThreadProcessId(sh, &shellPid);
    HWND fallback = nullptr;
    for (HWND h = nullptr; (h = FindWindowExW(nullptr, h, kTrayClass, nullptr)) != nullptr;)
    {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid == me) continue;
        if (shellPid && pid == shellPid) return h;
        if (!fallback) fallback = h;
    }
    return fallback;
}

// Pede aos apps que registrem seus ícones de novo — agora passando por nós.
// O Diguin Desktop antigo se perde com esse aviso (desloca a própria barra);
// enquanto ele estiver aberto, os ícones entram aos poucos, conforme os apps os atualizam.
void askForIcons()
{
    if (FindWindowW(L"Diguin.Blue.Controller.2", nullptr)) return;
    SendNotifyMessageW(HWND_BROADCAST, RegisterWindowMessageW(L"TaskbarCreated"), 0, 0);
}

// Volume, rede e bateria do próprio Windows: a barra já tem indicadores para os três.
bool builtIn(const GUID& g)
{
    return (g.Data1 == 0x7820AE73 || g.Data1 == 0x7820AE74 || g.Data1 == 0x7820AE75) && g.Data2 == 0x23E3 && g.Data3 == 0x4229;
}

void rebuildPublic()
{
    g_public.clear();
    for (auto& e : g_entries)
    {
        if (e.hidden) continue;
        if (e.hasGuid && builtIn(e.guid)) continue;
        Icon i;
        i.key = e.key;
        GetWindowThreadProcessId(e.hwnd, &i.pid);
        i.tip = e.tip;
        i.bmp = e.bmp;
        g_public.push_back(std::move(i));
    }
}

void notifySoon()
{
    if (g_notifyQueued) return;
    g_notifyQueued = true;
    util::post([] {
        g_notifyQueued = false;
        if (!g_fake) return;
        rebuildPublic();
        auto copy = g_listeners;
        for (auto& fn : copy)
            if (fn) fn();
    });
}

Entry* find(const NotifyData32& nid)
{
    bool byGuid = (nid.uFlags & NIF_GUID) != 0;
    HWND hwnd = reinterpret_cast<HWND>(static_cast<ULONG_PTR>(nid.hWnd));
    for (auto& e : g_entries)
    {
        if (byGuid && e.hasGuid && IsEqualGUID(e.guid, nid.guidItem)) return &e;
        if (!byGuid && !e.hasGuid && e.hwnd == hwnd && e.uid == nid.uID) return &e;
    }
    return nullptr;
}

Entry* find(int key)
{
    for (auto& e : g_entries)
        if (e.key == key) return &e;
    return nullptr;
}

uint64_t hashPixels(const gfx::Pixels& px)
{
    uint64_t h = 1469598103934665603ull;
    for (uint8_t b : px.data) h = (h ^ b) * 1099511628211ull;
    return h ^ ((uint64_t)px.w << 32) ^ (uint64_t)px.h;
}

bool apply(Entry& e, const NotifyData32& nid)
{
    bool changed = false;
    HWND hwnd = reinterpret_cast<HWND>(static_cast<ULONG_PTR>(nid.hWnd));
    if (hwnd && hwnd != e.hwnd)
    {
        e.hwnd = hwnd;
        e.uid = nid.uID;
    }
    if (nid.uFlags & NIF_MESSAGE) e.callback = nid.uCallbackMessage;
    if (nid.uFlags & NIF_ICON)
    {
        HICON source = reinterpret_cast<HICON>(static_cast<ULONG_PTR>(nid.hIcon));
        if (!source)
        {
            if (e.bmp) changed = true;
            e.bmp = nullptr;
            e.iconHash = 0;
        }
        else if (HICON copy = CopyIcon(source))
        {
            gfx::Pixels px = gfx::pixelsFromHICON(copy);
            DestroyIcon(copy);
            if (px.ok())
            {
                uint64_t h = hashPixels(px);
                if (h != e.iconHash || !e.bmp)
                {
                    e.iconHash = h;
                    e.bmp = gfx::bitmapFromPixels(px);
                    changed = true;
                }
            }
        }
    }
    if (nid.uFlags & NIF_TIP)
    {
        std::wstring tip(nid.szTip, wcsnlen(nid.szTip, ARRAYSIZE(nid.szTip)));
        if (tip != e.tip)
        {
            e.tip = std::move(tip);
            changed = true;
        }
    }
    if ((nid.uFlags & NIF_STATE) && (nid.dwStateMask & NIS_HIDDEN))
    {
        bool hidden = (nid.dwState & NIS_HIDDEN) != 0;
        if (hidden != e.hidden)
        {
            e.hidden = hidden;
            changed = true;
        }
    }
    return changed;
}

// Devolve true quando o pedido foi registrado por nós.
bool handleNotify(DWORD message, const NotifyData32& nid)
{
    Entry* e = find(nid);
    switch (message)
    {
    case NIM_ADD:
    case NIM_MODIFY:
    {
        if (!e)
        {
            HWND hwnd = reinterpret_cast<HWND>(static_cast<ULONG_PTR>(nid.hWnd));
            if (!hwnd || !IsWindow(hwnd)) return false;
            // NIM_MODIFY de um ícone que já existia antes de abrirmos: adota
            Entry fresh;
            fresh.key = g_nextKey++;
            fresh.hwnd = hwnd;
            fresh.uid = nid.uID;
            fresh.hasGuid = (nid.uFlags & NIF_GUID) != 0;
            if (fresh.hasGuid) fresh.guid = nid.guidItem;
            g_entries.push_back(std::move(fresh));
            e = &g_entries.back();
        }
        if (apply(*e, nid)) notifySoon();
        return true;
    }
    case NIM_DELETE:
        if (e)
        {
            int key = e->key;
            g_entries.erase(std::remove_if(g_entries.begin(), g_entries.end(), [key](const Entry& x) { return x.key == key; }), g_entries.end());
            notifySoon();
        }
        return true;
    case NIM_SETVERSION:
        if (e) e->version = nid.uVersion;
        return true;
    }
    return false;
}

LRESULT forward(HWND real, WPARAM wp, LPARAM lp)
{
    if (!real) return 0;
    DWORD_PTR result = 0;
    // sem SMTO_BLOCK: enquanto esperamos o Explorer, continuamos atendendo quem nos chama
    if (!SendMessageTimeoutW(real, WM_COPYDATA, wp, lp, SMTO_ABORTIFHUNG, 2000, &result)) return 0;
    return static_cast<LRESULT>(result);
}

// Mensagens de "barra de aplicativo" (SHAppBarMessage) que esperam resposta trazem um
// bloco de memória compartilhada que só vale para o processo dono da janela que as
// recebeu — isto é, nós. Repassar a mensagem crua faria o Explorer não achar o bloco
// e a resposta (a posição corrigida de uma barra, por exemplo) se perderia. Então
// fazemos a ponte: um bloco igual, válido no Explorer, e a resposta copiada de volta.
struct AppBarMessage
{
    BYTE data[40];     // APPBARDATA no formato comum a programas de 32 e 64 bits
    DWORD message;
    DWORD pad1;
    ULONGLONG shared;  // bloco compartilhado (0 quando não há resposta em dados)
    DWORD processId;   // processo em que `shared` é válido
    DWORD pad2;
};
static_assert(sizeof(AppBarMessage) == 64, "layout da mensagem de appbar");

LRESULT onAppBar(HWND real, WPARAM wp, LPARAM lp)
{
    auto* cds = reinterpret_cast<COPYDATASTRUCT*>(lp);
    if (!real) return 0;
    if (cds->cbData != sizeof(AppBarMessage)) return forward(real, wp, lp); // formato desconhecido: vai como veio
    AppBarMessage in;
    memcpy(&in, cds->lpData, sizeof(in));
    if (!in.shared || in.processId != GetCurrentProcessId()) return forward(real, wp, lp);
    DWORD realPid = 0;
    GetWindowThreadProcessId(real, &realPid);
    void* mine = realPid ? SHLockShared(reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(in.shared)), in.processId) : nullptr;
    if (!mine) return forward(real, wp, lp);
    LRESULT result = 0;
    if (HANDLE theirs = SHAllocShared(mine, sizeof(in.data), realPid))
    {
        AppBarMessage out = in;
        out.shared = static_cast<ULONGLONG>(reinterpret_cast<ULONG_PTR>(theirs));
        out.processId = realPid;
        COPYDATASTRUCT copy{ cds->dwData, sizeof(out), &out };
        DWORD_PTR answer = 0;
        if (SendMessageTimeoutW(real, WM_COPYDATA, wp, reinterpret_cast<LPARAM>(&copy), SMTO_ABORTIFHUNG, 2000, &answer)) result = static_cast<LRESULT>(answer);
        if (void* back = SHLockShared(theirs, realPid))
        {
            memcpy(mine, back, sizeof(in.data));
            SHUnlockShared(back);
        }
        SHFreeShared(theirs, realPid);
    }
    else
        result = forward(real, wp, lp);
    SHUnlockShared(mine);
    return result;
}

LRESULT onCopyData(WPARAM wp, LPARAM lp)
{
    auto* cds = reinterpret_cast<COPYDATASTRUCT*>(lp);
    HWND real = findReal();
    if (!cds || !cds->lpData) return forward(real, wp, lp);
    if (cds->dwData == 0) return onAppBar(real, wp, lp);
    if (cds->dwData == 1 && cds->cbData >= sizeof(TrayMessage))
    {
        auto* tm = static_cast<TrayMessage*>(cds->lpData);
        bool ours = false;
        DWORD message = tm->message;
        if (tm->signature == kTraySignature) ours = handleNotify(message, tm->nid);
        LRESULT r = forward(real, wp, lp);
        // a barra verdadeira recusa NIM_ADD repetido; para o app, o ícone existe
        if (ours && (message == NIM_ADD || message == NIM_SETVERSION)) return TRUE;
        return r;
    }
    if (cds->dwData == 3 && cds->cbData >= sizeof(IconIdentifier))
    {
        auto* id = static_cast<IconIdentifier*>(cds->lpData);
        HWND hwnd = reinterpret_cast<HWND>(static_cast<ULONG_PTR>(id->hWnd));
        for (auto& e : g_entries)
        {
            bool match = e.hasGuid ? IsEqualGUID(e.guid, id->guidItem) != 0 : (e.hwnd == hwnd && e.uid == id->uID);
            if (!match || IsRectEmpty(&e.rect)) continue;
            if (id->message == 1) return MAKELPARAM(e.rect.left, e.rect.top);
            if (id->message == 2) return MAKELPARAM(e.rect.right, e.rect.bottom);
        }
    }
    return forward(real, wp, lp);
}

LRESULT CALLBACK fakeProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_COPYDATA) return onCopyData(w, l);
    if (m == WM_COMMAND || (m >= WM_USER && m < 0xC000))
    {
        // comandos destinados à barra de tarefas (minimizar tudo etc.)
        if (HWND real = findReal()) SendNotifyMessageW(real, m, w, l);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

void removeDead()
{
    bool removed = false;
    for (auto it = g_entries.begin(); it != g_entries.end();)
    {
        if (!IsWindow(it->hwnd))
        {
            it = g_entries.erase(it);
            removed = true;
        }
        else
            ++it;
    }
    if (removed) notifySoon();
}

void housekeeping()
{
    if (!g_fake || wins::gaming()) return;
    removeDead();
    // a nossa janela precisa ser a primeira "Shell_TrayWnd" da pilha
    if (FindWindowW(kTrayClass, nullptr) != g_fake) SetWindowPos(g_fake, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    // …e ocupar o mesmo lugar da verdadeira: há programas que medem a barra por ela
    if (HWND real = findReal())
    {
        RECT a{}, b{};
        if (GetWindowRect(real, &a) && GetWindowRect(g_fake, &b) && !EqualRect(&a, &b))
            SetWindowPos(g_fake, nullptr, a.left, a.top, a.right - a.left, a.bottom - a.top, SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

} // namespace

void sweep() { removeDead(); }
HWND realTaskbar() { return findReal(); }
bool active() { return g_fake != nullptr; }
const std::vector<Icon>& icons() { return g_public; }
void onChanged(std::function<void()> fn) { g_listeners.push_back(std::move(fn)); }

void setRect(int key, const RECT& rc)
{
    if (Entry* e = find(key)) e->rect = rc;
}

void mouse(int key, UINT message, POINT screen)
{
    Entry* e = find(key);
    if (!e || !e->callback) return;
    if (!IsWindow(e->hwnd))
    {
        housekeeping();
        return;
    }
    HWND hwnd = e->hwnd;
    UINT callback = e->callback, uid = e->uid, version = e->version;
    auto send = [&](UINT event) {
        if (version >= 4)
            SendNotifyMessageW(hwnd, callback, MAKEWPARAM(screen.x, screen.y), MAKELPARAM(event, uid));
        else
            SendNotifyMessageW(hwnd, callback, uid, event);
    };
    if (message != WM_MOUSEMOVE)
    {
        // deixa o app trazer o próprio menu para a frente
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid) AllowSetForegroundWindow(pid);
    }
    send(message);
    if (message == WM_LBUTTONUP && version > 0) send(NIN_SELECT);
    if (message == WM_RBUTTONUP && version > 0) send(WM_CONTEXTMENU);
}

void init()
{
    if (g_fake) return;
    HINSTANCE inst = GetModuleHandleW(nullptr);
    if (!g_classRegistered)
    {
        WNDCLASSEXW wc{ sizeof(wc) };
        wc.lpfnWndProc = fakeProc;
        wc.hInstance = inst;
        wc.lpszClassName = kTrayClass;
        if (!RegisterClassExW(&wc)) return;
        g_classRegistered = true;
    }
    RECT rc{ 0, 0, 0, 0 };
    if (HWND real = findReal()) GetWindowRect(real, &rc);
    g_fake = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, kTrayClass, nullptr, WS_POPUP, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr, inst, nullptr);
    if (!g_fake) return;
    SetWindowPos(g_fake, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    g_timer = util::every(5000, [] { housekeeping(); });
    askForIcons();
}

void shutdown()
{
    util::cancel(g_timer);
    if (g_fake) DestroyWindow(g_fake);
    g_fake = nullptr;
    g_entries.clear();
    g_public.clear();
    g_notifyQueued = false;
    // quem desenha os ícones (a barra) precisa saber que eles sumiram
    auto copy = g_listeners;
    for (auto& fn : copy)
        if (fn) fn();
}

void resync()
{
    if (!g_fake) return;
    SetWindowPos(g_fake, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    for (auto& e : g_entries) e.rect = RECT{};
    askForIcons();
}

} // namespace tray
