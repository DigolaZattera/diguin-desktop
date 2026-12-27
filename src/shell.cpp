#include "pch.h"
#include "shell.h"
#include "version.h"
#include "app.h"
#include "config.h"
#include "cursors.h"
#include "util.h"
#include "winanim.h"
#include "wins.h"
#include <exdisp.h>
#include <shldisp.h>
#include <shlguid.h>
#include <servprov.h>
#include <tlhelp32.h>

namespace shell {

using namespace winrt;

namespace {

const wchar_t* kOldController = L"Diguin.Blue.Controller.2";
const wchar_t* kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const wchar_t* kOldRunName = L"DiguinDesktop";
const wchar_t* kNewRunName = L"DiguinDesktop2";
// Nome da pasta, do atalho e da chave de desinstalação. Só os testes trocam (useTestIdentity).
std::wstring g_product = L"Diguin Desktop 2";
std::wstring g_uninstallKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\DiguinDesktop2";
bool g_testIdentity = false;
const wchar_t* kMutex = L"Local\\DiguinDesktop2.Instance";
const ULONG_PTR kInjected = 0xD16E2; // marca dos eventos de teclado que nós mesmos geramos
const UINT kWinTapMsg = WM_APP + 61;
const UINT kAltF4Msg = WM_APP + 62;
const UINT kAltSpaceMsg = WM_APP + 63;
const int kHotkeyAltSpace = 0x5D01;

struct State
{
    bool started = false;
    bool hooked = false; // mensagens e eventos já assinados
    bool hidden = false; // estamos ocultando a barra do Windows
    DWORD hookPid = 0;
    HWINEVENTHOOK showHook = nullptr;
    bool retryQueued = false;
    int retries = 0;
    bool suspended = false; // há um app em tela cheia em foco
    bool verifyQueued = false;
    HANDLE cleanEvent = nullptr;
    HANDLE watchdog = nullptr;
};
State g;

// ================================================================ barra de tarefas do Windows

DWORD explorerPid()
{
    DWORD pid = 0;
    if (HWND h = GetShellWindow()) GetWindowThreadProcessId(h, &pid);
    return pid;
}

bool isTaskbar(HWND w, DWORD pid)
{
    if (!w || !pid) return false;
    DWORD owner = 0;
    GetWindowThreadProcessId(w, &owner);
    if (owner != pid) return false; // nunca a nossa janela de escuta da bandeja
    wchar_t cls[64]{};
    GetClassNameW(w, cls, 64);
    return !wcscmp(cls, L"Shell_TrayWnd") || !wcscmp(cls, L"Shell_SecondaryTrayWnd");
}

std::vector<HWND> taskbars(DWORD pid)
{
    std::vector<HWND> out;
    for (auto cls : { L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd" })
    {
        HWND h = nullptr;
        while ((h = FindWindowExW(nullptr, h, cls, nullptr)) != nullptr)
            if (isTaskbar(h, pid)) out.push_back(h);
    }
    return out;
}

HWND mainTaskbar(DWORD pid)
{
    HWND h = nullptr;
    while ((h = FindWindowExW(nullptr, h, L"Shell_TrayWnd", nullptr)) != nullptr)
        if (isTaskbar(h, pid)) return h;
    return nullptr;
}

// assíncrono: nunca ficamos presos se o Explorer estiver travado
void showAsync(HWND w, bool visible)
{
    SetWindowPos(w, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_ASYNCWINDOWPOS | (visible ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
}

UINT taskbarState(HWND bar)
{
    APPBARDATA abd{ sizeof(abd) };
    abd.hWnd = bar;
    return (UINT)SHAppBarMessage(ABM_GETSTATE, &abd);
}

void setTaskbarState(HWND bar, UINT state)
{
    APPBARDATA abd{ sizeof(abd) };
    abd.hWnd = bar;
    abd.lParam = (LPARAM)state;
    SHAppBarMessage(ABM_SETSTATE, &abd);
}

void hideTaskbar();

// Confere a barra daqui a pouco; com um jogo em tela cheia, só depois que ele sair.
void verifyQuietly(UINT ms)
{
    if (g.verifyQueued) return;
    g.verifyQueued = true;
    util::after(ms, [] {
        g.verifyQueued = false;
        if (!g.started || !g.hidden || !cfg().hideTaskbar) return;
        if (wins::playing()) return verifyQuietly(500);
        hideTaskbar();
    });
}

void CALLBACK onShown(HWINEVENTHOOK, DWORD, HWND hwnd, LONG idObject, LONG idChild, DWORD, DWORD)
{
    if (!g.hidden || idObject != OBJID_WINDOW || idChild != CHILDID_SELF) return;
    if (!isTaskbar(hwnd, g.hookPid)) return;
    if (!wins::playing()) showAsync(hwnd, false); // com jogo não se mexe em nada; vídeo de navegador pode
    // alguém mexeu na barra (o Explorer ou outro programa): confere o resto com calma
    verifyQuietly(600);
}

void unhookShow()
{
    if (g.showHook) UnhookWinEvent(g.showHook);
    g.showHook = nullptr;
    g.hookPid = 0;
}

void hideTaskbar()
{
    DWORD pid = explorerPid();
    HWND bar = mainTaskbar(pid);
    if (!bar)
    {
        // o Explorer ainda não subiu (começo da sessão): tenta de novo em instantes
        if (!g.retryQueued && g.retries < 60)
        {
            g.retryQueued = true;
            ++g.retries;
            util::after(1500, [] {
                g.retryQueued = false;
                if (g.started && !g.hidden) apply();
            });
        }
        return;
    }
    g.retries = 0;
    UINT state = taskbarState(bar);
    if (cfg().taskbarPrevState < 0)
    {
        // Se o Diguin antigo deixou a barra recolhida, o estado original era "visível".
        bool oldOwns = util::fileExists(util::knownFolder(FOLDERID_LocalAppData) + L"\\DiguinDesktop\\barra.restaurar");
        cfg().taskbarPrevState = (int)(oldOwns ? (state & ~(UINT)ABS_AUTOHIDE) : state);
        saveConfigNow(); // gravado antes de mexer: se algo der errado, dá para desfazer
    }
    // "ocultar automaticamente" libera a área que a barra reservava…
    if (!(state & ABS_AUTOHIDE)) setTaskbarState(bar, state | ABS_AUTOHIDE);
    bool was = g.hidden;
    g.hidden = true;
    if (g.hookPid != pid)
    {
        unhookShow();
        g.hookPid = pid;
        g.showHook = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, nullptr, onShown, pid, 0, WINEVENT_OUTOFCONTEXT);
    }
    // …e a janela escondida impede que ela suba quando o mouse encosta na borda.
    bool changed = !was || !(state & ABS_AUTOHIDE);
    for (HWND w : taskbars(pid))
        if (IsWindowVisible(w))
        {
            showAsync(w, false);
            changed = true;
        }
    if (changed) util::log(L"shell: barra do Windows oculta (estado anterior %d)", cfg().taskbarPrevState);
}

// Confere de novo, sem pressa: outro programa (o Diguin antigo terminando de sair, o
// próprio Explorer) pode ter mexido na barra logo depois de nós.
void verifyTaskbarSoon(UINT ms)
{
    util::after(ms, [] {
        if (g.started && g.hidden && cfg().hideTaskbar) hideTaskbar();
    });
}

void restoreTaskbarWindows(int prev)
{
    DWORD pid = explorerPid();
    for (HWND w : taskbars(pid))
        if (!IsWindowVisible(w)) showAsync(w, true);
    if (prev < 0 || (prev & ABS_AUTOHIDE)) return;
    if (HWND bar = mainTaskbar(pid))
    {
        UINT state = taskbarState(bar);
        if (state & ABS_AUTOHIDE) setTaskbarState(bar, state & ~(UINT)ABS_AUTOHIDE);
    }
}

void restoreTaskbar()
{
    unhookShow();
    bool was = g.hidden;
    g.hidden = false;
    int prev = cfg().taskbarPrevState;
    if (!was && prev < 0) return;
    restoreTaskbarWindows(prev);
    if (prev >= 0)
    {
        cfg().taskbarPrevState = -1;
        saveConfigNow();
    }
    util::log(L"shell: barra do Windows devolvida");
}

// ================================================================ atalhos

struct KeyState
{
    bool winDown = false;
    bool alone = false;
    DWORD vk = 0;
    DWORD tick = 0;
    DWORD last = 0; // último "pressionada" visto (a repetição automática chega várias vezes por segundo)
};
KeyState g_key; // só na thread do gancho
HHOOK g_hook = nullptr;
std::thread g_hookThread;
DWORD g_hookTid = 0;
std::atomic<bool> g_hookOn{ false };
std::atomic<bool> g_wantWin{ false }, g_wantAlt{ false };
std::atomic<bool> g_altTaken{ false }; // outro programa é dono do Alt+Espaço
bool g_altHeld = false;                // só na thread do gancho: o atalho está registrado agora
UINT_PTR g_altTimer = 0;

// Alt+Espaço só fica registrado enquanto a tecla Alt está pressionada. Registrado o tempo todo ele
// impediria outros programas de usar o mesmo atalho (o Skydive, por exemplo, desiste de abrir).
// Se outro programa já é o dono, o registro falha e o atalho segue sendo dele.
void holdAltSpace(bool on)
{
    if (on == g_altHeld) return;
    if (on)
    {
        g_altHeld = RegisterHotKey(nullptr, kHotkeyAltSpace, MOD_ALT | MOD_NOREPEAT, VK_SPACE) != FALSE;
        g_altTaken = !g_altHeld;
        if (g_altHeld) g_altTimer = SetTimer(nullptr, 0, 1000, nullptr); // a soltura do Alt pode não chegar (Win+L)
        return;
    }
    UnregisterHotKey(nullptr, kHotkeyAltSpace);
    g_altHeld = false;
    if (g_altTimer) KillTimer(nullptr, g_altTimer);
    g_altTimer = 0;
}
HWND g_notify = nullptr;

// Toque sozinho na tecla Windows: em vez do menu Iniciar, avisa a thread de UI.
// O truque para o menu Iniciar não abrir é o clássico "tecla de máscara": antes de
// a tecla Windows ser solta, o sistema vê outra tecla (sem função) ser pressionada.
// Nenhuma tecla do usuário é engolida aqui — o gancho só observa.
LRESULT CALLBACK keyProc(int code, WPARAM wp, LPARAM lp)
{
    if (code == HC_ACTION)
    {
        auto* k = reinterpret_cast<KBDLLHOOKSTRUCT*>(lp);
        if (k->dwExtraInfo != kInjected)
        {
            bool down = wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN;
            bool isWin = k->vkCode == VK_LWIN || k->vkCode == VK_RWIN;
            if (k->vkCode == VK_LMENU || k->vkCode == VK_RMENU || k->vkCode == VK_MENU) holdAltSpace(down && g_wantAlt);
            if (isWin)
            {
                if (down)
                {
                    // mais de um segundo sem repetição: é um toque novo (a soltura do
                    // anterior não chegou até nós — Win+L, por exemplo, bloqueia a tela)
                    if (!g_key.winDown || k->time - g_key.last > 1000)
                    {
                        g_key.winDown = true;
                        g_key.vk = k->vkCode;
                        g_key.tick = k->time;
                        g_key.alone = !(GetAsyncKeyState(VK_CONTROL) < 0 || GetAsyncKeyState(VK_SHIFT) < 0 || GetAsyncKeyState(VK_MENU) < 0 || GetAsyncKeyState(VK_LBUTTON) < 0 ||
                                        GetAsyncKeyState(VK_RBUTTON) < 0);
                    }
                    g_key.last = k->time;
                }
                else
                {
                    bool tap = g_wantWin && g_key.winDown && g_key.alone && k->vkCode == g_key.vk && (k->time - g_key.tick) < 420;
                    g_key.winDown = false;
                    if (tap && g_notify)
                    {
                        // A tecla Windows nunca é retida: só entra uma tecla sem função
                        // antes da soltura. Se o Windows recusar a injeção, nada muda e
                        // o menu Iniciar abre como sempre.
                        INPUT in[2]{};
                        for (auto& i : in)
                        {
                            i.type = INPUT_KEYBOARD;
                            i.ki.wVk = 0xE8; // código sem função atribuída
                            i.ki.dwExtraInfo = kInjected;
                        }
                        in[1].ki.dwFlags = KEYEVENTF_KEYUP;
                        if (SendInput(2, in, sizeof(INPUT)) == 2) PostMessageW(g_notify, kWinTapMsg, 0, 0);
                    }
                }
            }
            else if (down)
            {
                g_key.alone = false;
                // Alt+F4: dá tempo de guardar o retrato da janela para a animação de fechar
                if (k->vkCode == VK_F4 && (k->flags & LLKHF_ALTDOWN) && g_notify) PostMessageW(g_notify, kAltF4Msg, 0, 0);
            }
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

void hookThreadMain(HANDLE ready)
{
    g_hookTid = GetCurrentThreadId();
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST); // nunca atrasar o teclado
    MSG msg;
    PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE); // cria a fila de mensagens
    SetEvent(ready);
    while (GetMessageW(&msg, nullptr, 0, 0) > 0)
    {
        if (msg.message == WM_APP + 1)
        {
            if (!g_hook) g_hook = SetWindowsHookExW(WH_KEYBOARD_LL, keyProc, GetModuleHandleW(nullptr), 0);
            g_key = {};
            g_hookOn = g_hook != nullptr;
        }
        else if (msg.message == WM_APP + 2)
        {
            if (g_hook) UnhookWindowsHookEx(g_hook);
            g_hook = nullptr;
            g_hookOn = false;
            holdAltSpace(false);
        }
        else if (msg.message == WM_APP + 3)
        {
            KBDLLHOOKSTRUCT k{};
            k.vkCode = (DWORD)msg.wParam;
            k.time = GetTickCount();
            keyProc(HC_ACTION, msg.lParam ? WM_SYSKEYDOWN : WM_SYSKEYUP, reinterpret_cast<LPARAM>(&k));
        }
        else if (msg.message == WM_HOTKEY && msg.wParam == (WPARAM)kHotkeyAltSpace)
        {
            if (g_notify) PostMessageW(g_notify, kAltSpaceMsg, 0, 0);
        }
        else if (msg.message == WM_TIMER && msg.wParam == g_altTimer)
        {
            if (GetAsyncKeyState(VK_MENU) >= 0) holdAltSpace(false);
        }
    }
    holdAltSpace(false);
    if (g_hook) UnhookWindowsHookEx(g_hook);
    g_hook = nullptr;
    g_hookOn = false;
}

void keyHook(bool on)
{
    if (on && !g_hookThread.joinable())
    {
        HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        g_hookThread = std::thread(hookThreadMain, ready);
        WaitForSingleObject(ready, 2000);
        CloseHandle(ready);
    }
    if (g_hookThread.joinable() && g_hookTid) PostThreadMessageW(g_hookTid, on ? WM_APP + 1 : WM_APP + 2, 0, 0);
}

void stopKeyHook()
{
    if (!g_hookThread.joinable()) return;
    if (g_hookTid) PostThreadMessageW(g_hookTid, WM_QUIT, 0, 0);
    g_hookThread.join();
    g_hookTid = 0;
}

void applyHotkeys()
{
    bool allowed = g.started && !g.suspended && !app::options().noHooks;
    g_wantAlt = allowed && cfg().altSpaceSpotlight;
    g_wantWin = allowed && cfg().winKeySpotlight;
    if (!cfg().altSpaceSpotlight) g_altTaken = false;
    keyHook(g_wantAlt || g_wantWin);
}

// Com um jogo ou vídeo em tela cheia em foco, os atalhos saem do caminho.
void evaluateSuspend()
{
    if (!g.started) return;
    bool fs = false;
    if (HWND a = wins::active())
        if (const wins::Win* w = wins::get(a)) fs = w->fullscreen;
    fs = fs || wins::gaming();
    if (fs == g.suspended) return;
    g.suspended = fs;
    applyHotkeys();
}

void sendChord(WORD modifier, WORD key)
{
    INPUT in[4]{};
    for (auto& i : in)
    {
        i.type = INPUT_KEYBOARD;
        i.ki.dwExtraInfo = kInjected;
    }
    in[0].ki.wVk = modifier;
    in[0].ki.dwFlags = KEYEVENTF_EXTENDEDKEY;
    in[1].ki.wVk = key;
    in[2].ki.wVk = key;
    in[2].ki.dwFlags = KEYEVENTF_KEYUP;
    in[3].ki.wVk = modifier;
    in[3].ki.dwFlags = KEYEVENTF_KEYUP | KEYEVENTF_EXTENDEDKEY;
    SendInput(4, in, sizeof(INPUT));
}

// ================================================================ vigia e travamentos

wchar_t g_crashPath[MAX_PATH * 2]{};

void writeCrash(DWORD code, void* address)
{
    HANDLE h = CreateFileW(g_crashPath, FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    SYSTEMTIME st;
    GetLocalTime(&st);
    char line[300];
    auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    auto addr = reinterpret_cast<uintptr_t>(address);
    int n = wsprintfA(line, "%04d-%02d-%02d %02d:%02d:%02d  versao=" DIGUIN_VERSION "  codigo=%08X  endereco=%p  base=%p  deslocamento=%08X\r\n", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, code, address,
                      reinterpret_cast<void*>(base), (unsigned)(addr >= base ? addr - base : 0));
    DWORD written = 0;
    WriteFile(h, line, (DWORD)n, &written, nullptr);
    CloseHandle(h);
}

LONG WINAPI crashFilter(EXCEPTION_POINTERS* info)
{
    static LONG entered = 0;
    if (InterlockedExchange(&entered, 1) == 0)
        writeCrash(info && info->ExceptionRecord ? info->ExceptionRecord->ExceptionCode : 0, info && info->ExceptionRecord ? info->ExceptionRecord->ExceptionAddress : nullptr);
    // O processo vigia percebe a saída e devolve a barra do Windows.
    TerminateProcess(GetCurrentProcess(), 0xDEAD);
    return EXCEPTION_EXECUTE_HANDLER;
}

void fatal() { RaiseException(0xE0D16001, EXCEPTION_NONCONTINUABLE, 0, nullptr); }

std::wstring cleanEventName(DWORD pid) { return util::format(L"Local\\DiguinDesktop2.Clean.%u", pid); }

// ================================================================ instalação

std::wstring shortcutPath() { return util::knownFolder(FOLDERID_Programs) + L"\\" + g_product + L".lnk"; }

bool createShortcut(const std::wstring& target, const std::wstring& dir)
{
    std::wstring lnk = shortcutPath();
    com_ptr<IShellLinkW> link;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(link.put())))) return false;
    link->SetPath(target.c_str());
    link->SetWorkingDirectory(dir.c_str());
    link->SetDescription(L"Barra, Dock, Spotlight e Launchpad para o Windows");
    link->SetIconLocation(target.c_str(), 0);
    com_ptr<IPersistFile> file;
    if (FAILED(link->QueryInterface(IID_PPV_ARGS(file.put())))) return false;
    return SUCCEEDED(file->Save(lnk.c_str(), TRUE));
}

void removeShortcut() { DeleteFileW(shortcutPath().c_str()); }

void registerUninstall(const std::wstring& target, const std::wstring& dir)
{
    HKEY root = HKEY_CURRENT_USER;
    const wchar_t* kUninstallKey = g_uninstallKey.c_str();
    util::regSetString(root, kUninstallKey, L"DisplayName", g_product);
    util::regSetString(root, kUninstallKey, L"DisplayVersion", TEXT(DIGUIN_VERSION));
    util::regSetString(root, kUninstallKey, L"Publisher", L"Diguin");
    util::regSetString(root, kUninstallKey, L"DisplayIcon", target);
    util::regSetString(root, kUninstallKey, L"InstallLocation", dir);
    util::regSetString(root, kUninstallKey, L"UninstallString", L"\"" + target + L"\" --uninstall");
    util::regSetDword(root, kUninstallKey, L"NoModify", 1);
    util::regSetDword(root, kUninstallKey, L"NoRepair", 1);
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (GetFileAttributesExW(target.c_str(), GetFileExInfoStandard, &info)) util::regSetDword(root, kUninstallKey, L"EstimatedSize", (DWORD)((((unsigned long long)info.nFileSizeHigh << 32) | info.nFileSizeLow) / 1024));
}

BSTR bstr(const std::wstring& s) { return SysAllocStringLen(s.data(), (UINT)s.size()); }

// Pede ao Explorer para abrir o programa. O processo nasce como filho do Explorer,
// e não de quem nos abriu (terminal, instalador…), então sobrevive a eles.
bool launchViaExplorer(const std::wstring& file, const std::wstring& args, const std::wstring& dir)
{
    try
    {
        com_ptr<IShellWindows> windows;
        check_hresult(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(windows.put())));
        VARIANT loc{};
        loc.vt = VT_I4;
        loc.lVal = CSIDL_DESKTOP;
        VARIANT empty{};
        long hwnd = 0;
        com_ptr<IDispatch> desktop;
        if (windows->FindWindowSW(&loc, &empty, SWC_DESKTOP, &hwnd, SWFO_NEEDDISPATCH, desktop.put()) != S_OK || !desktop) return false;
        com_ptr<IServiceProvider> provider = desktop.as<IServiceProvider>();
        com_ptr<IShellBrowser> browser;
        check_hresult(provider->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(browser.put())));
        com_ptr<IShellView> view;
        check_hresult(browser->QueryActiveShellView(view.put()));
        com_ptr<IDispatch> background;
        check_hresult(view->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(background.put())));
        com_ptr<IShellFolderViewDual> folderView = background.as<IShellFolderViewDual>();
        com_ptr<IDispatch> application;
        check_hresult(folderView->get_Application(application.put()));
        com_ptr<IShellDispatch2> dispatch = application.as<IShellDispatch2>();

        BSTR bFile = bstr(file);
        VARIANT vArgs{}, vDir{}, vVerb{}, vShow{};
        vArgs.vt = VT_BSTR;
        vArgs.bstrVal = bstr(args);
        vDir.vt = VT_BSTR;
        vDir.bstrVal = bstr(dir);
        vVerb.vt = VT_BSTR;
        vVerb.bstrVal = bstr(L"open");
        vShow.vt = VT_I4;
        vShow.lVal = SW_SHOWNORMAL;
        HRESULT hr = dispatch->ShellExecute(bFile, vArgs, vDir, vVerb, vShow);
        SysFreeString(bFile);
        VariantClear(&vArgs);
        VariantClear(&vDir);
        VariantClear(&vVerb);
        return SUCCEEDED(hr);
    }
    catch (...)
    {
        return false;
    }
}

bool waitMutexFree(DWORD ms)
{
    ULONGLONG until = GetTickCount64() + ms;
    for (;;)
    {
        HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, kMutex);
        if (!m) return true;
        CloseHandle(m);
        if (GetTickCount64() >= until) return false;
        Sleep(120);
    }
}

} // namespace

// ================================================================ ciclo de vida

void init()
{
    if (g.started) return;
    g.started = true;
    g_notify = util::messageWindow();
    if (!g.hooked)
    {
        g.hooked = true;
        util::addMessageHook([](UINT m, [[maybe_unused]] WPARAM w, LPARAM, LRESULT&) {
            if (m == kAltSpaceMsg)
            {
                if (g.started) app::toggleSpotlight();
                return true;
            }
            if (m == kWinTapMsg)
            {
                if (g.started) app::toggleSpotlight();
                return true;
            }
            if (m == kAltF4Msg)
            {
                winanim::prepareClose(GetAncestor(GetForegroundWindow(), GA_ROOT));
                return true;
            }
            // a área útil da tela mudou: se foi a barra do Windows voltando a reservar
            // espaço (alguém desligou o "ocultar automaticamente"), arruma
            if (m == WM_SETTINGCHANGE && w == SPI_SETWORKAREA && g.started && g.hidden) verifyQuietly(900);
            return false;
        });
        wins::onChanged([] { evaluateSuspend(); });
        onConfigChanged([] { apply(); });
    }
    apply();
    evaluateSuspend();
    verifyTaskbarSoon(3000);
    verifyTaskbarSoon(12000);
}

void apply()
{
    if (!g.started) return;
    bool wantHidden = cfg().hideTaskbar && !app::options().dev && !app::options().noTaskbar;
    if (wantHidden)
        hideTaskbar();
    else if (g.hidden || cfg().taskbarPrevState >= 0)
        restoreTaskbar();
    applyHotkeys();
}

void explorerRestarted()
{
    if (!g.started) return;
    util::log(L"shell: o Explorer reiniciou");
    // as janelas da barra são novas: esconde de novo (o estado "ocultar
    // automaticamente" fica gravado no Windows e continua valendo)
    util::after(400, [] { apply(); });
}

void endSession()
{
    if (!g.started) return;
    restoreTaskbar();
    if (g.cleanEvent) SetEvent(g.cleanEvent);
}

void shutdown()
{
    if (g.started)
    {
        stopKeyHook();
        restoreTaskbar();
        g.started = false;
    }
    if (g.cleanEvent) SetEvent(g.cleanEvent);
    if (g.watchdog)
    {
        WaitForSingleObject(g.watchdog, 600);
        CloseHandle(g.watchdog);
        g.watchdog = nullptr;
    }
    if (g.cleanEvent) CloseHandle(g.cleanEvent);
    g.cleanEvent = nullptr;
}

bool taskbarHidden() { return g.hidden; }

int taskbarInset(HMONITOR mon)
{
    DWORD pid = explorerPid();
    if (!pid || g.hidden) return 0;
    MONITORINFO mi{ sizeof(mi) };
    if (!GetMonitorInfoW(mon, &mi)) return 0;
    for (HWND w : taskbars(pid))
    {
        if (!IsWindowVisible(w) || MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST) != mon) continue;
        RECT r;
        if (!GetWindowRect(w, &r)) continue;
        // só conta quando está deitada na borda de baixo e de fato ocupa espaço
        // (recolhida automaticamente, sobra uma faixa de poucos pixels)
        bool horizontal = (r.right - r.left) > (r.bottom - r.top);
        LONG inset = mi.rcMonitor.bottom - r.top;
        if (horizontal && r.bottom >= mi.rcMonitor.bottom - 2 && inset >= 12 && inset < (mi.rcMonitor.bottom - mi.rcMonitor.top) / 4) return (int)inset;
    }
    return 0;
}
void testKey(DWORD vk, bool down)
{
    if (!g.started && !g_hookTid)
    {
        g_wantAlt = true; // nos testes o shell não sobe: liga só o gancho
        keyHook(true);
    }
    if (g_hookTid) PostThreadMessageW(g_hookTid, WM_APP + 3, vk, down);
}
bool altSpaceOk() { return !g_altTaken; }
bool winKeyOk() { return !cfg().winKeySpotlight || g.suspended || !g.started || app::options().noHooks || g_hookOn.load(); }

void taskView() { sendChord(VK_LWIN, VK_TAB); }
void showDesktop() { sendChord(VK_LWIN, 'D'); }

// ================================================================ instalação

std::wstring installDir() { return util::knownFolder(FOLDERID_UserProgramFiles) + L"\\" + g_product; }
std::wstring installedExe() { return installDir() + L"\\Diguin.exe"; }
bool runningInstalled() { return util::iequals(util::exePath(), installedExe()); }

std::wstring previousExe() { return installDir() + L"\\Diguin-anterior.exe"; }

std::wstring fileVersion(const std::wstring& exe)
{
    DWORD z = 0, size = GetFileVersionInfoSizeW(exe.c_str(), &z);
    std::vector<BYTE> data(size);
    VS_FIXEDFILEINFO* f = nullptr;
    UINT len = 0;
    if (!size || !GetFileVersionInfoW(exe.c_str(), 0, size, data.data()) || !VerQueryValueW(data.data(), L"\\", (void**)&f, &len) || !f) return {};
    return util::format(L"%u.%u.%u", HIWORD(f->dwProductVersionMS), LOWORD(f->dwProductVersionMS), HIWORD(f->dwProductVersionLS));
}

std::wstring previousVersion()
{
    std::wstring v = fileVersion(previousExe());
    return v == fileVersion(util::exePath()) ? L"" : v;
}

bool goBack()
{
    if (previousVersion().empty()) return false;
    return launchDetached(previousExe(), L"--update" + carriedArgs());
}

// Antes de trocar de versão, guarda a que está instalada.
void keepPrevious(const std::wstring& self, const std::wstring& target)
{
    std::wstring now = fileVersion(target);
    // voltando: quem está sendo instalada é a própria cópia guardada
    if (now.empty() || now == fileVersion(self) || util::iequals(self, previousExe())) return;
    if (!CopyFileW(target.c_str(), previousExe().c_str(), FALSE)) util::log(L"instalação: não foi possível guardar a versão %s (%u)", now.c_str(), GetLastError());
}

bool install(std::wstring& error)
{
    std::wstring dir = installDir(), target = installedExe(), self = util::exePath();
    if (dir.size() < 12)
    {
        error = L"Não foi possível localizar a pasta de programas do usuário.";
        return false;
    }
    if (!util::iequals(self, target))
    {
        SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
        keepPrevious(self, target);
        if (!CopyFileW(self.c_str(), target.c_str(), FALSE))
        {
            // a cópia anterior pode estar em uso: tira do caminho e tenta de novo
            std::wstring old = target + L".antigo";
            DeleteFileW(old.c_str());
            if (!MoveFileExW(target.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING) || !CopyFileW(self.c_str(), target.c_str(), FALSE))
            {
                error = util::format(L"Não foi possível copiar o Diguin para\n%s (erro %u).", dir.c_str(), GetLastError());
                return false;
            }
        }
        DeleteFileW((target + L".antigo").c_str());
    }
    createShortcut(target, dir);
    registerUninstall(target, dir);
    return true;
}

bool launchDetached(const std::wstring& file, const std::wstring& args)
{
    std::wstring dir = util::parentDir(file);
    if (launchViaExplorer(file, args, dir)) return true;
    std::wstring cmd = L"\"" + file + L"\"" + (args.empty() ? L"" : L" " + args);
    STARTUPINFOW si{ sizeof(si) };
    PROCESS_INFORMATION pi{};
    for (DWORD flags : { (DWORD)CREATE_BREAKAWAY_FROM_JOB, (DWORD)0 })
    {
        if (CreateProcessW(file.c_str(), cmd.data(), nullptr, nullptr, FALSE, flags, nullptr, dir.c_str(), &si, &pi))
        {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            return true;
        }
    }
    return false;
}

// Quem nos abriu foi o Explorer (duplo clique, menu Iniciar, início da sessão)?
bool startedByExplorer()
{
    DWORD me = GetCurrentProcessId(), parent = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return true; // sem como saber: segue como está
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    std::map<DWORD, std::wstring> names;
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe))
    {
        if (pe.th32ProcessID == me) parent = pe.th32ParentProcessID;
        names[pe.th32ProcessID] = pe.szExeFile;
    }
    CloseHandle(snap);
    auto it = names.find(parent);
    if (!parent || it == names.end() || !util::iequals(it->second, L"explorer.exe")) return false;
    // o número do processo pode ter sido reaproveitado depois que o pai verdadeiro saiu
    HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, parent);
    if (!hp) return false;
    FILETIME c1{}, c2{}, e{}, k{}, u{};
    bool older = GetProcessTimes(hp, &c1, &e, &k, &u) && GetProcessTimes(GetCurrentProcess(), &c2, &e, &k, &u) && CompareFileTime(&c1, &c2) <= 0;
    CloseHandle(hp);
    return older;
}

// Os argumentos com que fomos chamados, sem o nome do programa.
std::wstring commandTail()
{
    const wchar_t* p = GetCommandLineW();
    if (*p == L'"')
    {
        ++p;
        while (*p && *p != L'"') ++p;
        if (*p == L'"') ++p;
    }
    else
        while (*p && *p != L' ' && *p != L'\t') ++p;
    while (*p == L' ' || *p == L'\t') ++p;
    return p;
}

std::wstring carriedArgs();

// Recomeça como filho do Explorer, com os mesmos argumentos. Aberto por um terminal ou por
// outro programa, o Diguin herdaria o ambiente dele: o grupo de processos que morre junto
// com o terminal e, dentro de um app empacotado, um registro do Windows só de mentira (o
// que gravássemos ali não valeria para o resto do sistema).
bool restartFromExplorer()
{
    std::wstring args = commandTail();
    args += args.empty() ? L"--direct" : L" --direct";
    if (args.find(L"--data=") == std::wstring::npos) args += carriedArgs();
    std::wstring exe = util::exePath();
    return launchViaExplorer(exe, args, util::parentDir(exe));
}

// Opções que a próxima instância precisa herdar (ela nasce do Explorer, sem o nosso ambiente).
std::wstring carriedArgs()
{
    std::wstring out;
    wchar_t data[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"DIGUIN_DATA", data, ARRAYSIZE(data));
    if (n > 0 && n < ARRAYSIZE(data)) out += std::wstring(L" \"--data=") + data + L"\"";
    return out;
}

void relaunch(const std::wstring& args)
{
    std::wstring all = util::format(L"--handoff=%u", GetCurrentProcessId()) + carriedArgs();
    if (!args.empty()) all += L" " + args;
    if (launchDetached(util::exePath(), all)) app::quit();
}

int uninstall()
{
    if (MessageBoxW(nullptr, L"Remover o Diguin Desktop 2 deste computador?\n\nA barra de tarefas do Windows volta ao normal.", L"Diguin Desktop 2", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return 0;

    // encerra a instância em execução (ela devolve a barra do Windows ao sair)
    if (HWND running = FindWindowW(L"Diguin2.Dispatch", L"Diguin2"))
    {
        const wchar_t* cmd = L"quit";
        COPYDATASTRUCT cds{};
        cds.dwData = 0xD16072;
        cds.cbData = (DWORD)((wcslen(cmd) + 1) * sizeof(wchar_t));
        cds.lpData = (PVOID)cmd;
        DWORD_PTR result = 0;
        SendMessageTimeoutW(running, WM_COPYDATA, 0, (LPARAM)&cds, SMTO_ABORTIFHUNG, 3000, &result);
    }
    if (!waitMutexFree(8000))
    {
        MessageBoxW(nullptr, L"O Diguin Desktop ainda está em execução.\nEncerre-o pelo menu da barra e tente de novo.", L"Diguin Desktop 2", MB_OK | MB_ICONWARNING);
        return 1;
    }

    // se a barra ficou oculta por algum motivo, devolve agora
    {
        util::Ini ini;
        int prev = -1;
        if (ini.load(util::dataDir() + L"\\config.ini")) prev = ini.getInt(L"Estado", L"barraWindowsAntes", -1);
        if (prev >= 0) restoreTaskbarWindows(prev);
        // e os cursores de antes, enquanto as preferências ainda existem
        if (ini.getInt(L"Estado", L"cursoresAplicados", -1) >= 0)
        {
            cursors::restore(ini.entries(L"CursoresAntes"));
            ini.setInt(L"Estado", L"cursoresAplicados", -1);
            ini.clearSection(L"CursoresAntes");
            ini.save(util::dataDir() + L"\\config.ini");
        }
        std::wstring old = ini.get(L"Estado", L"diguinAntigo");
        // o Diguin antigo volta a iniciar com o Windows, como era antes
        if (!old.empty() && !util::regString(HKEY_CURRENT_USER, kRunKey, kOldRunName)) util::regSetString(HKEY_CURRENT_USER, kRunKey, kOldRunName, old);
    }
    util::regDeleteValue(HKEY_CURRENT_USER, kRunKey, kNewRunName);
    RegDeleteTreeW(HKEY_CURRENT_USER, g_uninstallKey.c_str());
    removeShortcut();

    bool wipe = MessageBoxW(nullptr, L"Apagar também as suas preferências (ícones fixados, aparência…)?", L"Diguin Desktop 2", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES;
    std::wstring script = L"/c ping -n 3 127.0.0.1 >nul";
    // só apaga as duas pastas que são nossas, pelos nomes exatos
    std::wstring dir = installDir();
    if (util::endsWith(dir, L"\\Programs\\" + g_product) && util::dirExists(dir)) script += L" & rmdir /s /q \"" + dir + L"\"";
    std::wstring data = util::knownFolder(FOLDERID_LocalAppData) + L"\\Diguin2";
    if (wipe && data.size() > 20 && util::dirExists(data)) script += L" & rmdir /s /q \"" + data + L"\"";
    wchar_t comspec[MAX_PATH]{};
    GetEnvironmentVariableW(L"ComSpec", comspec, MAX_PATH);
    std::wstring cmd = std::wstring(L"\"") + comspec + L"\" " + script;
    STARTUPINFOW si{ sizeof(si) };
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    MessageBoxW(nullptr, L"O Diguin Desktop 2 foi removido.", L"Diguin Desktop 2", MB_OK | MB_ICONINFORMATION);
    // a pasta só pode ser apagada depois que este processo terminar: o comando
    // espera uns segundos e nós saímos logo em seguida
    if (CreateProcessW(comspec, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, temp, &si, &pi))
    {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    return 0;
}

// Aberto de dentro de um aplicativo empacotado (o terminal embutido de outro app, por
// exemplo), o processo herda a "caixa" dele: o que gravássemos em AppData e no registro
// ficaria visível só ali dentro. Devolve o nome do pacote, ou vazio no caso normal.
std::wstring hostPackage()
{
    UINT32 len = 0;
    if (GetCurrentPackageFullName(&len, nullptr) != ERROR_INSUFFICIENT_BUFFER || !len) return {};
    std::wstring name(len, L'\0');
    if (GetCurrentPackageFullName(&len, name.data()) != ERROR_SUCCESS) return {};
    name.resize(wcslen(name.c_str()));
    return name;
}

// ---- testes ----

void useTestIdentity()
{
    g_testIdentity = true;
    g_product = L"Diguin Desktop 2 (teste)";
    g_uninstallKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\DiguinDesktop2Teste";
}

bool removeTestInstall()
{
    if (!g_testIdentity) return false; // nunca a instalação de verdade
    removeShortcut();
    RegDeleteTreeW(HKEY_CURRENT_USER, g_uninstallKey.c_str());
    std::wstring dir = installDir();
    DeleteFileW((dir + L"\\Diguin.exe").c_str());
    DeleteFileW((dir + L"\\Diguin.exe.antigo").c_str());
    DeleteFileW(previousExe().c_str());
    RemoveDirectoryW(dir.c_str());
    return !util::dirExists(dir) && !util::fileExists(shortcutPath());
}

// ================================================================ Diguin antigo

bool oldDiguinRunning() { return FindWindowW(kOldController, nullptr) != nullptr; }

void closeOldDiguin(std::function<void(bool)> done)
{
    HWND h = FindWindowW(kOldController, nullptr);
    if (!h)
    {
        if (done) done(true);
        return;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    HANDLE proc = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : nullptr;
    PostMessageW(h, WM_CLOSE, 0, 0); // o antigo encerra normalmente e devolve a barra do Windows
    util::taskWorker().run([proc, done] {
        bool ok = true;
        if (proc)
        {
            ok = WaitForSingleObject(proc, 8000) == WAIT_OBJECT_0;
            CloseHandle(proc);
        }
        else
            Sleep(2000);
        Sleep(400); // tempo para o Explorer assentar a barra
        util::post([done, ok] {
            if (done) done(ok);
        });
    });
}

bool oldAutostartPresent()
{
    auto v = util::regString(HKEY_CURRENT_USER, kRunKey, kOldRunName);
    return v && !v->empty();
}

void disableOldAutostart()
{
    auto v = util::regString(HKEY_CURRENT_USER, kRunKey, kOldRunName);
    if (!v || v->empty()) return;
    cfg().oldDiguinRun = *v;
    saveConfigNow(); // primeiro guarda, depois remove
    util::regDeleteValue(HKEY_CURRENT_USER, kRunKey, kOldRunName);
}

// Pasta do programa antigo, só se for ele mesmo.
std::wstring oldDiguinDir()
{
    std::wstring dir = util::knownFolder(FOLDERID_UserProgramFiles) + L"\\Diguin Desktop";
    if (app::options().dev) // testes: uma pasta de mentira
    {
        wchar_t over[MAX_PATH]{};
        DWORD n = GetEnvironmentVariableW(L"DIGUIN_OLD_DIR", over, ARRAYSIZE(over));
        if (n == 0 || n >= ARRAYSIZE(over)) return {};
        dir = over;
    }
    return util::fileExists(dir + L"\\Diguin Desktop.exe") ? dir : L"";
}

bool oldDiguinPresent() { return !oldDiguinDir().empty() || oldDiguinRunning() || oldAutostartPresent() || oldAutostartSaved(); }

void removeOldDiguin(std::function<void(const std::wstring&)> done)
{
    closeOldDiguin([done](bool closed) {
        if (!closed) return done(L"O Diguin antigo não fechou. Encerre-o e tente de novo.");
        // a pasta de dados dele fica: o papel de parede em uso pode estar lá
        std::wstring dir = oldDiguinDir();
        util::taskWorker().run([done, dir] {
            bool ok = true;
            if (!dir.empty())
            {
                std::wstring from = dir;
                from.push_back(L'\0'); // a lista termina com dois zeros
                SHFILEOPSTRUCTW op{};
                op.wFunc = FO_DELETE;
                op.pFrom = from.c_str();
                op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
                ok = SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted && !util::dirExists(dir);
            }
            util::post([done, ok] {
                util::log(L"shell: Diguin antigo %s", ok ? L"removido" : L"não pôde ser removido");
                if (!ok) return done(L"Alguns arquivos estão em uso. Reinicie o computador e tente de novo.");
                if (!app::options().dev) util::regDeleteValue(HKEY_CURRENT_USER, kRunKey, kOldRunName);
                cfg().oldDiguinRun.clear();
                saveConfigNow();
                done(L"");
            });
        });
    });
}

void forgetOldDiguin()
{
    auto& c = cfg();
    bool changed = false;
    if (c.oldDiguinRun.size() > 2)
    {
        size_t q = c.oldDiguinRun[0] == L'"' ? c.oldDiguinRun.find(L'"', 1) : std::wstring::npos;
        std::wstring exe = q == std::wstring::npos ? c.oldDiguinRun : c.oldDiguinRun.substr(1, q - 1);
        if (!util::fileExists(exe))
        {
            c.oldDiguinRun.clear();
            changed = true;
        }
    }
    // os cursores dele também se foram: os "de antes" passam a ser os do Windows
    for (auto& [name, raw] : c.cursorsPrev)
        if (raw.find(L"\\DiguinDesktop\\Visual\\Ponteiros\\") != std::wstring::npos && !util::fileExists(util::expandEnv(raw.substr(2))))
        {
            for (auto& [n, r] : c.cursorsPrev)
                if (n == L"(esquema)" && r != L"s|")
                {
                    r = L"s|";
                    changed = true;
                }
            break;
        }
    if (!changed) return;
    util::log(L"shell: Diguin antigo removido, referências a ele descartadas");
    saveConfigSoon();
}

bool oldAutostartSaved() { return !cfg().oldDiguinRun.empty(); }

void restoreOldAutostart()
{
    if (cfg().oldDiguinRun.empty()) return;
    if (util::regSetString(HKEY_CURRENT_USER, kRunKey, kOldRunName, cfg().oldDiguinRun))
    {
        cfg().oldDiguinRun.clear();
        saveConfigNow();
    }
}

// ================================================================ proteção

void installCrashHandler()
{
    std::wstring path = util::dataDir() + L"\\travamentos.log";
    wcsncpy_s(g_crashPath, path.c_str(), _TRUNCATE);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    SetUnhandledExceptionFilter(crashFilter);
    std::set_terminate(fatal);
    _set_purecall_handler(fatal);
    _set_invalid_parameter_handler([](const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t) { fatal(); });
}

void startWatchdog(bool recovered)
{
    if (g.watchdog || g.cleanEvent) return;
    g.cleanEvent = CreateEventW(nullptr, TRUE, FALSE, cleanEventName(GetCurrentProcessId()).c_str());
    if (!g.cleanEvent) return;
    std::wstring exe = util::exePath();
    std::wstring cmd = util::format(L"\"%s\" --watchdog=%u%s", exe.c_str(), GetCurrentProcessId(), recovered ? L"r" : L"");
    STARTUPINFOW si{ sizeof(si) };
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
    {
        CloseHandle(pi.hThread);
        g.watchdog = pi.hProcess;
    }
    else
        util::log(L"shell: não foi possível iniciar o vigia (%u)", GetLastError());
}

// Processo adormecido: não tem janela, temporizador nem gancho. Só acorda se o
// Diguin sumir sem se despedir, para devolver a barra do Windows e reabri-lo.
int runWatchdog(const wchar_t* arg)
{
    wchar_t* end = nullptr;
    DWORD pid = wcstoul(arg, &end, 10);
    if (!pid || pid == GetCurrentProcessId()) return 1;
    // "r": o Diguin que estamos vigiando já é uma reabertura depois de um travamento
    bool recovered = end && *end == L'r';
    HANDLE parent = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    HANDLE clean = OpenEventW(SYNCHRONIZE, FALSE, cleanEventName(pid).c_str());
    if (!parent || !clean) return 1;
    // confere que o processo é mesmo o Diguin (o número pode ter sido reaproveitado)
    wchar_t image[MAX_PATH * 2]{};
    DWORD n = ARRAYSIZE(image);
    if (!QueryFullProcessImageNameW(parent, 0, image, &n) || !util::iequals(image, util::exePath())) return 1;

    ULONGLONG started = GetTickCount64();
    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
    HANDLE waits[2] = { clean, parent };
    DWORD why = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
    if (why == WAIT_OBJECT_0 + 1 && WaitForSingleObject(clean, 0) != WAIT_OBJECT_0)
    {
        // "barraWindowsAntes" é gravado antes de o Diguin tocar na barra do Windows:
        // se não está lá, a barra não foi alterada por nós e ninguém mexe nela
        util::Ini ini;
        int prev = -1;
        if (ini.load(util::dataDir() + L"\\config.ini")) prev = ini.getInt(L"Estado", L"barraWindowsAntes", -1);
        if (prev >= 0) restoreTaskbarWindows(prev);
        // viveu o bastante para não ser um travamento em laço: abre de novo
        // (depois de uma reabertura, só se tiver durado dez minutos)
        if (GetTickCount64() - started > (recovered ? 600000ull : 20000ull) && !GetSystemMetrics(SM_SHUTTINGDOWN))
        {
            std::wstring exe = util::exePath();
            std::wstring cmd = L"\"" + exe + L"\" --recovered --direct";
            STARTUPINFOW si{ sizeof(si) };
            PROCESS_INFORMATION pi{};
            if (CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi))
            {
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
            }
        }
        else if (!GetSystemMetrics(SM_SHUTTINGDOWN) && runningInstalled() && !previousVersion().empty())
        {
            // não para em pé logo depois de uma atualização: a saída não pode depender da própria janela dele
            std::wstring v = previousVersion();
            if (MessageBoxW(nullptr, (L"O Diguin fechou logo depois de abrir.\n\nVoltar para a versão " + v + L", que funcionava antes?").c_str(), L"Diguin Desktop 2", MB_YESNO | MB_ICONWARNING | MB_SETFOREGROUND) == IDYES)
            {
                CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
                goBack();
            }
        }
    }
    CloseHandle(parent);
    CloseHandle(clean);
    return 0;
}

} // namespace shell
