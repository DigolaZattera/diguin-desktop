#include "pch.h"
#include "wins.h"
#include "apps.h"
#include "util.h"
#include "winanim.h"

namespace wins {

using namespace winrt;

namespace {

struct Resolved
{
    std::wstring appId;
    DWORD pid = 0;
    bool final = false; // falso enquanto o catálogo não carregou ou o app UWP ainda não apareceu
};

struct State
{
    std::vector<Win> list;
    std::unordered_map<HWND, Resolved> resolved;
    std::unordered_map<HMONITOR, bool> fullscreen;
    std::unordered_map<HWND, RECT> places; // onde cada janela estava antes de ser minimizada
    HWND active = nullptr;
    std::wstring activeApp;
    bool desktop = true;
    std::vector<std::function<void()>> changed, moved;
    UINT shellMsg = 0;
    std::vector<HWINEVENTHOOK> hooks;
    HWINEVENTHOOK locHook = nullptr;
    HWND locTarget = nullptr;
    bool rescanQueued = false;
    DWORD ownPid = 0;
    bool started = false;
    std::unordered_set<HWND> games;
    double gamingAt = -1; // quando a resposta abaixo foi calculada
    bool gaming = false;
    std::unordered_set<HMONITOR> videoOn; // monitores cuja tela cheia é de um navegador
    bool video = false; // quem tomou a tela é um navegador
};

State& st()
{
    static State s;
    return s;
}

std::wstring className(HWND h)
{
    wchar_t cls[128]{};
    GetClassNameW(h, cls, 128);
    return cls;
}

bool cloaked(HWND h)
{
    DWORD v = 0;
    return SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &v, sizeof(v))) && v != 0;
}

RECT visibleRect(HWND h)
{
    RECT r{};
    if (FAILED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r))) || IsRectEmpty(&r)) GetWindowRect(h, &r);
    return r;
}

bool isAppWindow(HWND h)
{
    auto& s = st();
    if (!IsWindowVisible(h)) return false;
    LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
    bool appWindow = (ex & WS_EX_APPWINDOW) != 0;
    if ((ex & WS_EX_TOOLWINDOW) && !appWindow) return false;
    if ((ex & WS_EX_NOACTIVATE) && !appWindow) return false;
    if (GetWindow(h, GW_OWNER) && !appWindow) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid == s.ownPid) return false;
    if (GetWindowTextLengthW(h) == 0) return false;
    if (cloaked(h) && !winanim::holding(h)) return false;
    if (GetPropW(h, L"ITaskList_Deleted")) return false;
    std::wstring cls = className(h);
    static const wchar_t* skip[] = { L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd", L"Windows.UI.Core.CoreWindow", L"XamlExplorerHostIslandWindow",
                                     L"TopLevelWindowForOverflowXamlIsland", L"Xaml_WindowedPopupClass", L"NotifyIconOverflowWindow", L"MultitaskingViewFrame" };
    for (auto* c : skip)
        if (cls == c) return false;
    return true;
}

std::wstring processPath(DWORD pid)
{
    std::wstring path;
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return path;
    wchar_t buf[1024];
    DWORD n = ARRAYSIZE(buf);
    if (QueryFullProcessImageNameW(proc, 0, buf, &n)) path.assign(buf, n);
    CloseHandle(proc);
    return path;
}

std::wstring processAumid(DWORD pid)
{
    std::wstring id;
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return id;
    wchar_t buf[512];
    UINT32 n = ARRAYSIZE(buf);
    if (GetApplicationUserModelId(proc, &n, buf) == ERROR_SUCCESS && n > 1) id = buf;
    CloseHandle(proc);
    return id;
}

std::wstring windowAumid(HWND h)
{
    std::wstring id;
    com_ptr<IPropertyStore> store;
    if (FAILED(SHGetPropertyStoreForWindow(h, IID_PPV_ARGS(store.put())))) return id;
    PROPVARIANT pv;
    PropVariantInit(&pv);
    if (SUCCEEDED(store->GetValue(PKEY_AppUserModel_ID, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal) id = pv.pwszVal;
    PropVariantClear(&pv);
    return id;
}

std::wstring itemFor(const std::wstring& aumid, const std::wstring& path, DWORD pid)
{
    if (!aumid.empty() && apps::find(aumid)) return L"app:" + aumid;
    if (path.empty()) return aumid.empty() ? util::format(L"pid:%u", pid) : L"app:" + aumid;
    // antes da busca por atalho: há atalhos de outros programas que apontam para o explorer.exe
    if (util::iequals(util::fileName(path), L"explorer.exe") && apps::find(L"Microsoft.Windows.Explorer")) return L"app:Microsoft.Windows.Explorer";
    if (auto* a = apps::findByExe(path)) return apps::itemId(*a);
    if (!aumid.empty() && aumid.find(L'!') != std::wstring::npos) return L"app:" + aumid; // app empacotado fora do catálogo
    apps::unknownExe(path); // instalado há pouco? relê o catálogo
    return L"exe:" + path;
}

Resolved resolve(HWND h)
{
    Resolved r;
    GetWindowThreadProcessId(h, &r.pid);
    bool catalog = apps::ready();
    r.final = catalog;

    std::wstring aumid = windowAumid(h);
    DWORD pid = r.pid;
    if (className(h) == L"ApplicationFrameWindow")
    {
        // janela-moldura de app UWP: o processo real é o dono do CoreWindow filho
        bool found = false;
        for (HWND child = nullptr; (child = FindWindowExW(h, child, L"Windows.UI.Core.CoreWindow", nullptr)) != nullptr;)
        {
            DWORD cp = 0;
            GetWindowThreadProcessId(child, &cp);
            if (cp && cp != r.pid)
            {
                pid = cp;
                found = true;
                break;
            }
        }
        if (!found && aumid.empty()) r.final = false;
    }
    if (aumid.empty()) aumid = processAumid(pid);
    r.appId = itemFor(aumid, processPath(pid), pid);
    return r;
}

bool coversMonitor(const RECT& r, HMONITOR mon)
{
    MONITORINFO mi{ sizeof(mi) };
    if (!GetMonitorInfoW(mon, &mi)) return false;
    return r.left <= mi.rcMonitor.left && r.top <= mi.rcMonitor.top && r.right >= mi.rcMonitor.right && r.bottom >= mi.rcMonitor.bottom;
}

bool isFullscreenWindow(HWND h, const RECT& r, HMONITOR mon)
{
    if (!coversMonitor(r, mon)) return false;
    LONG_PTR style = GetWindowLongPtrW(h, GWL_STYLE);
    // janela maximizada comum (com moldura) não conta como tela cheia
    if (IsZoomed(h) && ((style & WS_CAPTION) == WS_CAPTION || (style & WS_THICKFRAME))) return false;
    return true;
}

void fill(Win& w)
{
    HWND h = w.hwnd;
    wchar_t title[512]{};
    GetWindowTextW(h, title, 512);
    w.title = title;
    w.minimized = IsIconic(h) != FALSE;
    w.zoomed = IsZoomed(h) != FALSE;
    w.topmost = (GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
    w.rect = visibleRect(h);
    w.monitor = MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST);
    w.fullscreen = !w.minimized && isFullscreenWindow(h, w.rect, w.monitor);
}

bool sameWin(const Win& a, const Win& b)
{
    return a.hwnd == b.hwnd && a.minimized == b.minimized && a.zoomed == b.zoomed && a.fullscreen == b.fullscreen && a.monitor == b.monitor && a.appId == b.appId && a.title == b.title && EqualRect(&a.rect, &b.rect);
}

// maximizou ou voltou ao tamanho normal
void noteZoom(const Win& before, const Win& after)
{
    if (before.zoomed == after.zoomed || before.minimized || after.minimized || before.fullscreen || after.fullscreen || before.monitor != after.monitor) return;
    winanim::zoomed(after.hwnd, before.rect, after.rect);
}

bool bare(HWND h) { return (GetWindowLongPtrW(h, GWL_STYLE) & WS_CAPTION) != WS_CAPTION; }

// Em tela cheia exclusiva o jogo troca a resolução só enquanto está aberto, sem gravá-la no Windows.
bool borrowedMode(HMONITOR mon)
{
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    DEVMODEW now{}, saved{};
    now.dmSize = saved.dmSize = sizeof(DEVMODEW);
    if (!GetMonitorInfoW(mon, &mi) || !EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &now) || !EnumDisplaySettingsW(mi.szDevice, ENUM_REGISTRY_SETTINGS, &saved)) return false;
    return saved.dmPelsWidth && (now.dmPelsWidth != saved.dmPelsWidth || now.dmPelsHeight != saved.dmPelsHeight);
}

// Navegadores (e apps feitos com eles) nunca usam a tela cheia exclusiva nem se minimizam ao perder o
// foco: uma janela por cima do vídeo não derruba nada.
bool browserWindow(HWND h)
{
    std::wstring cls = className(h);
    return cls == L"Chrome_WidgetWin_1" || cls == L"MozillaWindowClass";
}

// Pergunta direto ao Windows: na troca de resolução, a nossa lista de janelas ainda está atrasada.
bool askGaming()
{
    auto& s = st();
    s.video = false;
    HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    if (fg) GetWindowThreadProcessId(fg, &pid);
    if (fg && (pid == s.ownPid || isShellWindow(fg))) return false;
    HMONITOR mon = MonitorFromWindow(fg, MONITOR_DEFAULTTOPRIMARY);
    bool borrowed = borrowedMode(mon);
    if (fg && !IsIconic(fg) && bare(fg) && (isFullscreenWindow(fg, visibleRect(fg), mon) || borrowed))
    {
        s.video = !borrowed && browserWindow(fg);
        s.games.insert(fg);
        return true;
    }
    if (!fg && borrowed) return true; // no meio da troca, ninguém tem o foco
    QUERY_USER_NOTIFICATION_STATE q{};
    return SUCCEEDED(SHQueryUserNotificationState(&q)) && q == QUNS_RUNNING_D3D_FULL_SCREEN;
}

void updateFullscreen()
{
    auto& s = st();
    std::unordered_map<HMONITOR, bool> fs;
    std::unordered_set<HMONITOR> decided, videos;
    HWND fg = GetForegroundWindow();
    HWND fgRoot = fg ? GetAncestor(fg, GA_ROOTOWNER) : nullptr;
    for (auto& w : s.list)
    {
        if (w.minimized) continue;
        // janelas "sempre no topo" (mini player, sobreposições) não decidem — a não
        // ser que seja o próprio app em tela cheia que está em uso (jogos fazem isso)
        if (w.topmost && !(w.fullscreen && (w.hwnd == fg || w.hwnd == fgRoot))) continue;
        if (!decided.insert(w.monitor).second) continue; // só a janela da frente decide
        fs[w.monitor] = w.fullscreen;
        if (w.fullscreen && browserWindow(w.hwnd)) videos.insert(w.monitor);
    }
    s.gamingAt = -1;
    if (gaming() && fg)
    {
        HMONITOR mon = MonitorFromWindow(fg, MONITOR_DEFAULTTOPRIMARY);
        fs[mon] = true;
        if (s.video)
            videos.insert(mon);
        else
            videos.erase(mon);
    }
    s.videoOn = std::move(videos);
    s.fullscreen = std::move(fs);
}

void notify(std::vector<std::function<void()>>& list)
{
    auto copy = list;
    for (auto& fn : copy)
        if (fn) fn();
}

void CALLBACK winEvent(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD, DWORD);

void watchLocation(HWND target)
{
    auto& s = st();
    if (target == s.locTarget) return;
    if (s.locHook)
    {
        UnhookWinEvent(s.locHook);
        s.locHook = nullptr;
    }
    s.locTarget = target;
    if (!target) return;
    DWORD pid = 0;
    DWORD tid = GetWindowThreadProcessId(target, &pid);
    if (!tid || pid == s.ownPid) return;
    s.locHook = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr, winEvent, pid, tid, WINEVENT_OUTOFCONTEXT);
}

void updateActive(HWND fg)
{
    auto& s = st();
    if (!fg) fg = GetForegroundWindow();
    if (!fg || isOurs(fg)) return;
    HWND rootOwner = GetAncestor(fg, GA_ROOTOWNER);
    if (!rootOwner) rootOwner = fg;
    HWND before = s.active;
    bool beforeDesktop = s.desktop;
    std::wstring cls = className(rootOwner);
    if (cls == L"Progman" || cls == L"WorkerW")
    {
        s.active = nullptr;
        s.activeApp.clear();
        s.desktop = true;
        watchLocation(nullptr);
    }
    else if (isShellWindow(rootOwner))
    {
        return; // barra do Windows, menu Iniciar: mantém o app anterior
    }
    else
    {
        const Win* w = get(rootOwner);
        if (!w && rootOwner != fg) w = get(fg);
        if (w)
        {
            s.active = w->hwnd;
            s.activeApp = w->appId;
        }
        else
        {
            // janela fora da lista (ferramenta, diálogo sem dono): identifica só o app
            Resolved r = resolve(rootOwner);
            s.active = rootOwner;
            s.activeApp = r.appId;
        }
        s.desktop = false;
        watchLocation(s.active);
    }
    if (before != s.active || beforeDesktop != s.desktop) notify(s.changed);
}

void scan()
{
    auto& s = st();
    std::vector<HWND> handles;
    EnumWindows(
        [](HWND h, LPARAM lp) -> BOOL {
            if (isAppWindow(h)) reinterpret_cast<std::vector<HWND>*>(lp)->push_back(h);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&handles));

    std::vector<Win> next;
    next.reserve(handles.size());
    std::unordered_map<HWND, Resolved> keep;
    for (HWND h : handles)
    {
        Win w;
        w.hwnd = h;
        auto it = s.resolved.find(h);
        Resolved r = (it != s.resolved.end() && it->second.final) ? it->second : resolve(h);
        w.appId = r.appId;
        w.pid = r.pid;
        keep[h] = r;
        fill(w);
        apps::adoptWindow(w.appId, h, w.title);
        if (!w.minimized && w.rect.left > -30000) s.places[h] = w.rect;
        next.push_back(std::move(w));
    }
    s.resolved = std::move(keep);
    std::erase_if(s.games, [](HWND h) { return !IsWindow(h); });
    for (auto it = s.places.begin(); it != s.places.end();) it = s.resolved.count(it->first) ? std::next(it) : s.places.erase(it);

    bool same = next.size() == s.list.size();
    if (same)
        for (size_t i = 0; i < next.size(); ++i)
            if (!sameWin(next[i], s.list[i]))
            {
                same = false;
                break;
            }
    if (!same)
    {
        std::vector<Win> gone;
        for (auto& w : s.list)
            if (std::none_of(next.begin(), next.end(), [&](const Win& n) { return n.hwnd == w.hwnd; }) && (!IsWindow(w.hwnd) || !IsWindowVisible(w.hwnd))) gone.push_back(w);
        for (auto& w : s.list)
            for (auto& n : next)
                if (n.hwnd == w.hwnd) noteZoom(w, n);
        s.list = std::move(next);
        updateFullscreen();
        // fechou, ou se escondeu na bandeja
        for (auto& w : gone) winanim::closed(w);
    }
    // o foco pode ter caído em uma janela que acabou de sumir
    if (s.active && !IsWindow(s.active))
    {
        s.active = nullptr;
        s.activeApp.clear();
        same = false;
    }
    if (!same) notify(s.changed);
}

void CALLBACK winEvent(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD, DWORD tick)
{
    auto& s = st();
    if (!s.started) return;
    switch (event)
    {
    case EVENT_SYSTEM_FOREGROUND:
        scan();
        updateActive(hwnd);
        break;
    case EVENT_OBJECT_SHOW:
        if (idObject == OBJID_WINDOW && idChild == CHILDID_SELF && hwnd) winanim::shown(hwnd, tick);
        break;
    case EVENT_SYSTEM_CAPTURESTART:
        winanim::pressed();
        break;
    case EVENT_SYSTEM_MINIMIZESTART:
        winanim::minimizing(hwnd);
        rescanSoon();
        break;
    case EVENT_SYSTEM_MINIMIZEEND:
        rescanSoon();
        break;
    case EVENT_OBJECT_CLOAKED:
    case EVENT_OBJECT_UNCLOAKED:
        if (idObject != OBJID_WINDOW || idChild != CHILDID_SELF) break;
        if (event == EVENT_OBJECT_UNCLOAKED) winanim::uncloaked(hwnd);
        rescanSoon();
        break;
    case EVENT_SYSTEM_MOVESIZEEND:
    case EVENT_OBJECT_LOCATIONCHANGE:
    {
        if (idObject != OBJID_WINDOW || idChild != CHILDID_SELF || !hwnd) break;
        if (event == EVENT_OBJECT_LOCATIONCHANGE && hwnd != s.locTarget) break;
        for (auto& w : s.list)
        {
            if (w.hwnd != hwnd) continue;
            Win copy = w;
            fill(copy);
            if (!sameWin(copy, w))
            {
                bool fsChanged = copy.fullscreen != w.fullscreen || copy.monitor != w.monitor || copy.minimized != w.minimized;
                noteZoom(w, copy);
                w = std::move(copy);
                if (!w.minimized && w.rect.left > -30000) s.places[hwnd] = w.rect;
                winanim::moved(hwnd);
                if (fsChanged) updateFullscreen();
                notify(s.moved);
            }
            break;
        }
        break;
    }
    }
}

} // namespace

const std::vector<Win>& list() { return st().list; }

const Win* get(HWND hwnd)
{
    for (auto& w : st().list)
        if (w.hwnd == hwnd) return &w;
    return nullptr;
}

std::vector<const Win*> ofApp(const std::wstring& appId)
{
    std::vector<const Win*> out;
    for (auto& w : st().list)
        if (w.appId == appId) out.push_back(&w);
    return out;
}

bool running(const std::wstring& appId)
{
    for (auto& w : st().list)
        if (w.appId == appId) return true;
    return false;
}

HWND active() { return st().active; }
const std::wstring& activeApp() { return st().activeApp; }
bool desktopActive() { return st().desktop; }

bool gaming()
{
    auto& s = st();
    double now = util::now();
    if (s.gamingAt >= 0 && now - s.gamingAt < 0.05) return s.gaming;
    s.gaming = askGaming();
    s.gamingAt = now;
    return s.gaming;
}

bool gameOn(HMONITOR mon) { return fullscreen(mon) && !st().videoOn.count(mon); }

bool playing() { return gaming() && !st().video; }

bool isGame(HWND hwnd) { return st().games.count(hwnd) && bare(hwnd); }

void screenModeChanged() { st().gamingAt = -1; }

bool fullscreen(HMONITOR mon)
{
    auto& s = st();
    auto it = s.fullscreen.find(mon);
    return it != s.fullscreen.end() && it->second;
}

bool overlaps(const RECT& area)
{
    for (auto& w : st().list)
    {
        if (w.minimized) continue;
        RECT x;
        if (IntersectRect(&x, &w.rect, &area)) return true;
    }
    return false;
}

void onChanged(std::function<void()> fn) { st().changed.push_back(std::move(fn)); }
void onMoved(std::function<void()> fn) { st().moved.push_back(std::move(fn)); }

void rescan()
{
    scan();
    updateActive(nullptr);
}

void rescanSoon()
{
    auto& s = st();
    if (s.rescanQueued || !s.started) return;
    s.rescanQueued = true;
    util::after(70, [] {
        st().rescanQueued = false;
        if (st().started) rescan();
    });
}

std::wstring appOfProcess(DWORD pid) { return itemFor(processAumid(pid), processPath(pid), pid); }

std::wstring appOfProcess(const std::wstring& aumid, const std::wstring& path, DWORD pid) { return itemFor(aumid, path, pid); }

bool isOurs(HWND hwnd)
{
    if (!hwnd) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    return pid == GetCurrentProcessId();
}

bool isShellWindow(HWND hwnd)
{
    std::wstring cls = className(hwnd);
    return cls == L"Progman" || cls == L"WorkerW" || cls == L"Shell_TrayWnd" || cls == L"Shell_SecondaryTrayWnd" || cls == L"Windows.UI.Core.CoreWindow" ||
           cls == L"XamlExplorerHostIslandWindow" || cls == L"TopLevelWindowForOverflowXamlIsland" || cls == L"NotifyIconOverflowWindow";
}

std::wstring appOf(HWND hwnd)
{
    auto it = st().resolved.find(hwnd);
    return it != st().resolved.end() ? it->second.appId : resolve(hwnd).appId;
}

RECT lastRect(HWND hwnd)
{
    auto it = st().places.find(hwnd);
    if (it != st().places.end()) return it->second;
    // já estava minimizada quando começamos: pergunta ao Windows (coordenadas da área útil)
    WINDOWPLACEMENT wp{ sizeof(wp) };
    if (!GetWindowPlacement(hwnd, &wp)) return {};
    RECT r = wp.rcNormalPosition;
    MONITORINFO mi{ sizeof(mi) };
    if ((wp.flags & WPF_RESTORETOMAXIMIZED) && GetMonitorInfoW(MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), &mi)) return mi.rcWork;
    if (!(GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) && GetMonitorInfoW(MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), &mi))
        OffsetRect(&r, mi.rcWork.left - mi.rcMonitor.left, mi.rcWork.top - mi.rcMonitor.top);
    return r;
}

static void bringToFront(HWND hwnd)
{
    // janelas com diálogo modal aberto: ativa o diálogo
    HWND target = GetLastActivePopup(hwnd);
    if (!target || !IsWindowVisible(target)) target = hwnd;
    SetForegroundWindow(target);
    if (GetForegroundWindow() == target) return;
    HWND fg = GetForegroundWindow();
    DWORD other = fg ? GetWindowThreadProcessId(fg, nullptr) : 0, me = GetCurrentThreadId();
    if (other && other != me && AttachThreadInput(other, me, TRUE))
    {
        BringWindowToTop(target);
        SetForegroundWindow(target);
        AttachThreadInput(other, me, FALSE);
    }
    // Com a janela ainda minimizada, SwitchToThisWindow manda "restaurar" mais uma vez: se ela
    // já estiver voltando maximizada, o segundo pedido a encolhe.
    if (GetForegroundWindow() != target && !IsIconic(target)) SwitchToThisWindow(target, TRUE);
}

static void waitRestored(HWND hwnd, int tries)
{
    if (!IsWindow(hwnd)) return;
    if (IsIconic(hwnd) && tries < 150) return util::after(10, [hwnd, tries] { waitRestored(hwnd, tries + 1); });
    bringToFront(hwnd);
}

static void activateNow(HWND hwnd)
{
    if (!hwnd || !IsWindow(hwnd)) return;
    if (!IsIconic(hwnd)) return bringToFront(hwnd);
    if (!ShowWindowAsync(hwnd, SW_RESTORE) && GetLastError() == ERROR_ACCESS_DENIED)
        return SwitchToThisWindow(hwnd, TRUE); // programas de administrador recusam o pedido direto, mas atendem a este
    SetForegroundWindow(hwnd);
    waitRestored(hwnd, 0);
}

void activate(HWND hwnd)
{
    if (!hwnd || !IsWindow(hwnd)) return;
    if (IsIconic(hwnd) && winanim::restore(hwnd, [hwnd] { activateNow(hwnd); })) return;
    activateNow(hwnd);
}

void minimize(HWND hwnd)
{
    if (!hwnd || !IsWindow(hwnd)) return;
    auto act = [hwnd] { PostMessageW(hwnd, WM_SYSCOMMAND, SC_MINIMIZE, 0); };
    if (!winanim::minimize(hwnd, act)) act();
}

void toggleMaximize(HWND hwnd)
{
    if (!hwnd || !IsWindow(hwnd)) return;
    auto act = [hwnd] { PostMessageW(hwnd, WM_SYSCOMMAND, IsZoomed(hwnd) ? SC_RESTORE : SC_MAXIMIZE, 0); };
    if (!winanim::prepareZoom(hwnd, act)) act();
}

void close(HWND hwnd)
{
    if (!hwnd || !IsWindow(hwnd)) return;
    winanim::prepareClose(hwnd);
    // um instante para o retrato da janela ficar pronto
    util::after(winanim::enabled() ? 60 : 1, [hwnd] {
        if (IsWindow(hwnd)) PostMessageW(hwnd, WM_SYSCOMMAND, SC_CLOSE, 0);
    });
}

void init()
{
    auto& s = st();
    if (s.started) return;
    s.started = true;
    s.ownPid = GetCurrentProcessId();
    winanim::init();
    s.shellMsg = RegisterWindowMessageW(L"SHELLHOOK");
    RegisterShellHookWindow(util::messageWindow());
    util::addMessageHook([](UINT m, WPARAM wp, LPARAM lp, LRESULT&) {
        auto& s = st();
        if (s.started && s.shellMsg && m == s.shellMsg)
        {
            HWND h = reinterpret_cast<HWND>(lp);
            int code = (int)wp & 0x7FFF;
            if (code == HSHELL_WINDOWCREATED)
                winanim::opened(h);
            else if (code == HSHELL_WINDOWDESTROYED)
            {
                if (const Win* w = get(h))
                {
                    Win copy = *w; // a lista muda logo em seguida
                    winanim::closed(copy);
                }
            }
            rescanSoon();
        }
        return false;
    });
    auto hook = [&](DWORD from, DWORD to) {
        if (HWINEVENTHOOK h = SetWinEventHook(from, to, nullptr, winEvent, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS)) s.hooks.push_back(h);
    };
    hook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND);
    hook(EVENT_SYSTEM_CAPTURESTART, EVENT_SYSTEM_CAPTURESTART);
    hook(EVENT_SYSTEM_MOVESIZEEND, EVENT_SYSTEM_MOVESIZEEND);
    hook(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND);
    hook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW);
    hook(EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED);
    apps::onChanged([] {
        // com o catálogo carregado, as janelas podem ser reagrupadas nos apps certos
        st().resolved.clear();
        rescan();
    });
    rescan();
}

void shutdown()
{
    auto& s = st();
    if (!s.started) return;
    s.started = false;
    winanim::shutdown();
    DeregisterShellHookWindow(util::messageWindow());
    for (auto h : s.hooks) UnhookWinEvent(h);
    s.hooks.clear();
    if (s.locHook) UnhookWinEvent(s.locHook);
    s.locHook = nullptr;
    s.changed.clear();
    s.moved.clear();
}

} // namespace wins
