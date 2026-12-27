// Diguin Desktop 2 — ponto de entrada.
//
// Modos de execução:
//   Diguin.exe                 abre o shell (ou as boas-vindas, na primeira vez)
//   Diguin.exe --prefs         abre as Preferências (na instância que já estiver aberta)
//   Diguin.exe --quit          encerra a instância aberta
//   Diguin.exe --update        substitui a cópia instalada por este executável
//   Diguin.exe --uninstall     remove a instalação
//   Diguin.exe --watchdog=PID  processo vigia (uso interno)
//   Diguin.exe --dev …         modo de desenvolvimento: não toca em nada do sistema
#include "pch.h"
#include "app.h"
#include "apps.h"
#include "bar.h"
#include "background.h"
#include "chooser.h"
#include "config.h"
#include "cursors.h"
#include "dock.h"
#include "gfx.h"
#include "launchpad.h"
#include "panels.h"
#include "prefs.h"
#include "report.h"
#include "shell.h"
#include "spotlight.h"
#include "sys.h"
#include "tray.h"
#include "ui.h"
#include "update.h"
#include "util.h"
#include "winanim.h"
#include "wins.h"
#include <wtsapi32.h>

using namespace winrt;

namespace {

app::Options g_options;
HINSTANCE g_instance = nullptr;
std::map<HMONITOR, bool> g_fullscreen;
const wchar_t* kMutex = L"Local\\DiguinDesktop2.Instance";
const wchar_t* kDispatchClass = L"Diguin2.Dispatch";
const ULONG_PTR kCommandMagic = 0xD16072;

struct Launch
{
    std::vector<std::wstring> cmds;
    std::wstring backdrop;
    std::wstring watchdog;
    DWORD handoff = 0;
    bool uninstall = false;
    bool update = false;
    bool welcome = false;
    bool fresh = false;     // primeira abertura depois das boas-vindas
    bool recovered = false; // reaberto pelo vigia depois de um travamento
    bool autostart = false;
    bool direct = false; // não recomeçar pelo Explorer (já recomeçou, ou é um teste)
    bool quiet = false;  // as boas-vindas aparecem sem tomar o foco
};
Launch g_launch;

bool g_shell = false; // barra, dock e integração com o Windows ativos
bool g_seedPending = false;
UINT g_taskbarCreated = 0;
HWND g_knownTaskbar = nullptr;
bool g_displayQueued = false;

// Fundo de teste: cobre o monitor com uma imagem, para avaliar o vidro sem depender do que está aberto.
class Backdrop : public ui::Window
{
public:
    gfx::Surface surf;
    gfx::wuc::SpriteVisual sprite{ nullptr };
    bool show(HMONITOR mon, const std::wstring& image)
    {
        RECT rc = ui::monitorRect(mon, false);
        if (!create(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, WS_POPUP, L"Diguin backdrop", rc)) return false;
        int w = rc.right - rc.left, h = rc.bottom - rc.top;
        surf.ensure(w, h);
        auto px = gfx::pixelsFromFile(image, 0);
        auto bmp = gfx::bitmapFromPixels(px);
        surf.draw([&](gfx::Painter& p) {
            p.fill(D2D1::RectF(0, 0, (float)w, (float)h), gfx::hex(0x20303a));
            if (bmp) p.bitmapRound(bmp.get(), D2D1::RectF(0, 0, (float)w, (float)h), 0.f);
        });
        sprite = gfx::comp().CreateSpriteVisual();
        sprite.RelativeSizeAdjustment({ 1, 1 });
        sprite.Brush(surf.brush());
        root.Children().InsertAtTop(sprite);
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        return true;
    }
};
std::unique_ptr<Backdrop> g_backdrop;

void parseArgs()
{
    int argc = 0;
    PWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return;
    for (int i = 1; i < argc; ++i)
    {
        std::wstring a = argv[i];
        auto value = [&](const wchar_t* key) -> std::optional<std::wstring> {
            std::wstring k = std::wstring(key) + L"=";
            if (util::startsWith(a, k)) return a.substr(k.size());
            return std::nullopt;
        };
        if (a == L"--dev") g_options.dev = true;
        else if (a == L"--no-appbar") g_options.noAppBar = true;
        else if (a == L"--no-hooks") g_options.noHooks = true;
        else if (a == L"--no-tray") g_options.noTray = true;
        else if (a == L"--with-tray") g_options.withTray = true;
        else if (a == L"--no-taskbar") g_options.noTaskbar = true;
        else if (a == L"--log") g_options.log = true;
        else if (a == L"--cmd" && i + 1 < argc) g_launch.cmds.push_back(argv[++i]);
        else if (a == L"--prefs") g_launch.cmds.push_back(L"prefs");
        else if (a == L"--quit") g_launch.cmds.push_back(L"quit");
        else if (a == L"--spotlight") g_launch.cmds.push_back(L"spotlight");
        else if (a == L"--launchpad") g_launch.cmds.push_back(L"launchpad");
        else if (a == L"--uninstall") g_launch.uninstall = true;
        else if (a == L"--update") g_launch.update = true;
        else if (a == L"--welcome") g_launch.welcome = true;
        else if (a == L"--fresh") g_launch.fresh = true;
        else if (a == L"--recovered") g_launch.recovered = true;
        else if (a == L"--autostart") g_launch.autostart = true;
        else if (a == L"--direct") g_launch.direct = true;
        else if (a == L"--quiet") g_launch.quiet = true;
        else if (auto v = value(L"--monitor")) g_options.monitor = _wtoi(v->c_str());
        else if (auto v2 = value(L"--dock-lift")) g_options.dockLift = _wtoi(v2->c_str());
        else if (auto v3 = value(L"--bar-drop")) g_options.barDrop = _wtoi(v3->c_str());
        else if (auto v9 = value(L"--scale")) g_options.scale = (float)_wtof(v9->c_str());
        else if (auto v10 = value(L"--screen"))
        {
            auto wh = util::split(*v10, L'x');
            if (wh.size() == 2) g_options.screen = { _wtoi(wh[0].c_str()), _wtoi(wh[1].c_str()) };
        }
        else if (auto v4 = value(L"--exit-after")) g_options.exitAfterMs = _wtoi(v4->c_str());
        else if (auto v5 = value(L"--backdrop")) g_launch.backdrop = *v5;
        else if (auto v6 = value(L"--watchdog")) g_launch.watchdog = *v6;
        else if (auto v7 = value(L"--handoff")) g_launch.handoff = wcstoul(v7->c_str(), nullptr, 10);
        else if (auto v8 = value(L"--data")) SetEnvironmentVariableW(L"DIGUIN_DATA", v8->c_str()); // pasta de dados alternativa
    }
    LocalFree(argv);
}

bool sendToRunning(const std::vector<std::wstring>& cmds)
{
    HWND target = FindWindowW(kDispatchClass, L"Diguin2");
    if (!target) return false;
    for (auto& c : cmds)
    {
        COPYDATASTRUCT cds{};
        cds.dwData = kCommandMagic;
        cds.cbData = (DWORD)((c.size() + 1) * sizeof(wchar_t));
        cds.lpData = (PVOID)c.c_str();
        DWORD_PTR result = 0;
        SendMessageTimeoutW(target, WM_COPYDATA, 0, (LPARAM)&cds, SMTO_ABORTIFHUNG, 3000, &result);
    }
    return true;
}

bool waitInstanceGone(DWORD ms)
{
    ULONGLONG until = GetTickCount64() + ms;
    for (;;)
    {
        HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, kMutex);
        if (!m) return true;
        CloseHandle(m);
        if (GetTickCount64() >= until) return false;
        Sleep(100);
    }
}

BOOL CALLBACK enumMonitors(HMONITOR mon, HDC, LPRECT, LPARAM lp)
{
    reinterpret_cast<std::vector<HMONITOR>*>(lp)->push_back(mon);
    return TRUE;
}

// ---------------------------------------------------------------- fixados iniciais

void seedPins()
{
    auto& c = cfg();
    if (c.pinsSeeded) return;
    if (c.pins.empty()) c.pins = oldDiguinPins(); // quem vem do Diguin antigo mantém o dock que já tinha
    if (c.pins.empty())
    {
        if (!apps::ready())
        {
            g_seedPending = true; // o catálogo ainda está carregando
            return;
        }
        static const wchar_t* candidates[] = {
            L"Microsoft.Windows.Explorer",
            L"MSEdge",
            L"Chrome",
            L"Brave",
            L"Microsoft.WindowsTerminal_8wekyb3d8bbwe!App",
            L"Microsoft.WindowsCalculator_8wekyb3d8bbwe!App",
            L"Microsoft.WindowsStore_8wekyb3d8bbwe!App",
            L"windows.immersivecontrolpanel_cw5n1h2txyewy!microsoft.windows.immersivecontrolpanel",
        };
        for (auto id : candidates)
            if (apps::find(id)) c.pins.push_back(std::wstring(L"app:") + id);
    }
    g_seedPending = false;
    c.pinsSeeded = true;
    notifyConfigChanged();
}

// ---------------------------------------------------------------- shell

void syncTray()
{
    bool want = g_shell && cfg().trayHost && !g_options.noTray && (!g_options.dev || g_options.withTray);
    if (want && !tray::active())
        tray::init();
    else if (!want && tray::active())
        tray::shutdown();
}

void showTip(const wchar_t* tip)
{
    // no primeiro monitor que não esteja ocupado por um app em tela cheia
    HMONITOR mon = nullptr;
    for (HMONITOR m : app::monitors())
        if (!wins::fullscreen(m))
        {
            mon = m;
            break;
        }
    if (!mon) return;
    RECT rc = ui::monitorRect(mon, false);
    float sc = ui::scaleForMonitor(mon);
    LONG cx = (rc.left + rc.right) / 2;
    LONG y = rc.top + (LONG)((cfg().barEnabled ? cfg().barHeight : 0) * sc) + g_options.barDrop;
    RECT anchor{ cx - 1, y, cx + 1, y + (LONG)(4 * sc) };
    ui::showHint(tip, anchor, false, 900.f);
    util::after(11000, [] { ui::hideHint(); });
}

void showStartTip()
{
    showTip(cfg().dockEnabled && cfg().dockHide != 0
                ? L"Tudo pronto!  Alt + Espaço abre a busca  ·  o mouse na borda de baixo traz o Dock  ·  botão direito mostra as opções"
                : L"Tudo pronto!  Alt + Espaço abre a busca  ·  botão direito na barra e no Dock mostra as opções");
}

void startShell()
{
    if (g_shell) return;
    g_shell = true;
    bool real = !g_options.dev;
    wins::init();
    sys::init();
    seedPins();
    if (real)
    {
        shell::startWatchdog(g_launch.recovered);
        shell::init(); // barra do Windows e atalhos
    }
    bar::init();
    if (g_launch.fresh) dock::showIntro(8000); // antes de criar: ele já nasce à mostra
    dock::init();
    background::init();
    syncTray();
    sys::applyKeepAwake(cfg().keepAwake);
    if (!g_options.dev) shell::forgetOldDiguin();
    cursors::init();
    onConfigChanged([] {
        syncTray();
        // a barra do Windows pode ter aparecido ou sumido: o dock se ajusta
        util::after(700, [] { dock::refresh(); });
    });
    g_knownTaskbar = tray::realTaskbar();
    update::init();
    util::log(L"shell iniciado (versão %s, instalado=%d, recuperado=%d)", update::current().c_str(), shell::runningInstalled() ? 1 : 0, g_launch.recovered ? 1 : 0);

    // depois de assentar, devolve ao sistema a memória usada só na partida
    util::after(7000, [] {
        gfx::trimMemory();
        SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
    });
    if (g_launch.fresh) util::after(1700, [] { showStartTip(); });
    if (g_launch.recovered) util::after(2500, [] { showTip(L"O Diguin travou e reabriu sozinho  ·  conte o que houve em Preferências › Sobre › Relatar um problema"); });
}

void stopShell()
{
    if (!g_shell) return;
    g_shell = false;
    update::shutdown();
    ui::hideHint();
    tray::shutdown();
    shell::shutdown(); // a barra do Windows volta antes de qualquer outra coisa
    background::shutdown();
    chooser::shutdown();
    dock::shutdown();
    bar::shutdown();
    sys::applyKeepAwake(false);
}

void displaysChanged()
{
    wins::screenModeChanged();
    if (g_displayQueued) return;
    g_displayQueued = true;
    util::after(450, [] {
        g_displayQueued = false;
        if (wins::gaming())
        {
            // foi um jogo entrando em tela cheia: recriar a barra e o Dock por cima o derrubaria.
            // Fica para quando ele sair, se a tela ainda estiver diferente.
            wins::rescanSoon();
            return displaysChanged();
        }
        gfx::checkDevice();
        app::closeTransientPanels();
        bar::refresh();
        dock::refresh();
        wins::rescanSoon();
    });
}

void explorerRestarted()
{
    HWND now = tray::realTaskbar();
    if (!now || now == g_knownTaskbar) return; // aviso repetido (o nosso próprio, por exemplo)
    g_knownTaskbar = now;
    if (!g_shell) return;
    shell::explorerRestarted();
    util::after(900, [] {
        if (!g_shell) return;
        bar::reset(); // o espaço reservado na tela se perde com o Explorer
        dock::refresh();
        tray::resync();
        wins::rescanSoon();
    });
}

// ---------------------------------------------------------------- boas-vindas

void finishWelcome(const prefs::WelcomeChoice* choice)
{
    if (!choice)
    {
        app::quit(); // "Agora não": nada foi alterado
        return;
    }
    prefs::WelcomeChoice c = *choice;
    auto proceed = [c](bool) {
        prefs::welcomeStatus(L"Instalando…", false);
        if (c.replaceOld) shell::disableOldAutostart();
        cfg().hideTaskbar = c.hideTaskbar;
        cfg().cursors = c.cursors;
        cfg().firstRun = false;
        seedPins();
        std::wstring error;
        bool installed = shell::install(error);
        if (!installed) util::log(L"instalação: %s", error.c_str());
        std::wstring exe = installed ? shell::installedExe() : util::exePath();
        setAutostartFor(exe, c.autostart);
        saveConfigNow();
        if (installed && !shell::runningInstalled())
        {
            // continua a partir da cópia instalada, aberta pelo próprio Windows
            if (shell::launchDetached(exe, util::format(L"--handoff=%u --fresh", GetCurrentProcessId()) + shell::carriedArgs()))
            {
                prefs::closeWelcome();
                app::quit();
                return;
            }
        }
        prefs::closeWelcome();
        g_launch.fresh = true;
        startShell();
    };
    if (c.replaceOld && shell::oldDiguinRunning())
    {
        prefs::welcomeStatus(L"Fechando o Diguin Desktop antigo…", false);
        shell::closeOldDiguin(proceed);
    }
    else
        proceed(true);
}

// Substitui a cópia instalada por este executável e a reabre.
int runUpdate()
{
    if (shell::runningInstalled()) return 0;
    sendToRunning({ L"quit" });
    if (!waitInstanceGone(15000))
    {
        MessageBoxW(nullptr, L"O Diguin Desktop não fechou a tempo. Encerre-o pelo menu da barra e tente de novo.", L"Diguin Desktop 2", MB_OK | MB_ICONWARNING);
        return 1;
    }
    std::wstring error;
    if (!shell::install(error))
    {
        MessageBoxW(nullptr, error.c_str(), L"Diguin Desktop 2", MB_OK | MB_ICONWARNING);
        // a versão que estava instalada continua lá: não deixa a pessoa sem o Diguin
        if (util::fileExists(shell::installedExe())) shell::launchDetached(shell::installedExe(), L"");
        return 1;
    }
    if (autostartEnabled()) setAutostartFor(shell::installedExe(), true);
    return shell::launchDetached(shell::installedExe(), L"") ? 0 : 1;
}

} // namespace

// ================================================================ app

namespace app {

Options& options() { return g_options; }
HINSTANCE instance() { return g_instance; }
void quit() { PostQuitMessage(0); }

std::vector<HMONITOR> monitors()
{
    std::vector<HMONITOR> all;
    EnumDisplayMonitors(nullptr, nullptr, enumMonitors, reinterpret_cast<LPARAM>(&all));
    // principal primeiro
    std::stable_sort(all.begin(), all.end(), [](HMONITOR a, HMONITOR b) {
        MONITORINFO ma{ sizeof(ma) }, mb{ sizeof(mb) };
        GetMonitorInfoW(a, &ma);
        GetMonitorInfoW(b, &mb);
        return (ma.dwFlags & MONITORINFOF_PRIMARY) > (mb.dwFlags & MONITORINFOF_PRIMARY);
    });
    if (g_options.monitor >= 0 && g_options.monitor < (int)all.size()) return { all[g_options.monitor] };
    return all;
}

HMONITOR primaryMonitor()
{
    auto all = monitors();
    return all.empty() ? MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY) : all.front();
}

HMONITOR cursorMonitor()
{
    POINT pt;
    GetCursorPos(&pt);
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    auto allowed = monitors();
    if (!allowed.empty() && std::find(allowed.begin(), allowed.end(), mon) == allowed.end()) mon = allowed.front();
    return mon;
}

bool fullscreenOn(HMONITOR mon)
{
    auto it = g_fullscreen.find(mon);
    return it != g_fullscreen.end() && it->second;
}

void setFullscreen(HMONITOR mon, bool on) { g_fullscreen[mon] = on; }

void toggleSpotlight()
{
    if (g_shell) spotlight::toggle();
}
void toggleLaunchpad()
{
    if (g_shell) launchpad::toggle();
}
void toggleControlCenter(const RECT& a) { panels::toggleControlCenter(a); }
void toggleCalendar(const RECT& a) { panels::toggleCalendar(a); }
void openPrefs(int page)
{
    if (g_shell)
        prefs::open(page);
    else
        prefs::focusWelcome(); // ainda nas boas-vindas: é ela que vem para a frente
}
void closeTransientPanels()
{
    panels::closeAll();
    background::closePanel();
    chooser::close();
    spotlight::close();
    launchpad::close();
    ui::closeMenu();
}
bool controlCenterOpen() { return panels::controlCenterOpen(); }
bool calendarOpen() { return panels::calendarOpen(); }

// Testes automatizados: entrega eventos de mouse à nossa janela sob o ponto,
// sem mover o ponteiro de verdade.
static void fakeMouse(const std::wstring& args, int kind)
{
    auto parts = util::split(args, L',');
    if (parts.size() < 2) return;
    POINT pt{ _wtoi(parts[0].c_str()), _wtoi(parts[1].c_str()) };
    HWND target = WindowFromPoint(pt);
    DWORD pid = 0;
    if (target) GetWindowThreadProcessId(target, &pid);
    wchar_t cls[64]{};
    if (target) GetClassNameW(target, cls, 64);
    util::log(L"mouse %d em %d,%d -> %p (%s)%s", kind, pt.x, pt.y, (void*)target, cls, pid == GetCurrentProcessId() ? L"" : L" [fora]");
    if (!target || pid != GetCurrentProcessId()) return;
    // Uma mensagem por vez, com a posição refeita: o Dock cresce ao sentir o ponteiro.
    auto send = [&](UINT m, WPARAM w) {
        POINT c = pt;
        ScreenToClient(target, &c);
        SendMessageW(target, m, w, MAKELPARAM(c.x, c.y));
    };
    send(WM_MOUSEMOVE, 0);
    if (kind == 1)
    {
        send(WM_LBUTTONDOWN, MK_LBUTTON);
        send(WM_LBUTTONUP, 0);
    }
    else if (kind == 2)
    {
        send(WM_RBUTTONDOWN, MK_RBUTTON);
        send(WM_RBUTTONUP, 0);
    }
    else if (kind == 3 && parts.size() > 2)
        PostMessageW(target, WM_MOUSEWHEEL, MAKEWPARAM(0, _wtoi(parts[2].c_str()) * 120), MAKELPARAM(pt.x, pt.y));
}

void command(const std::wstring& cmd)
{
    util::log(L"comando: %s", cmd.c_str());
    if (cmd == L"quit")
        quit();
    else if (cmd == L"spotlight")
        toggleSpotlight();
    else if (cmd == L"launchpad")
        toggleLaunchpad();
    else if (cmd == L"prefs")
        openPrefs(0);
    else if (util::startsWith(cmd, L"prefs:"))
        openPrefs(_wtoi(cmd.c_str() + 6));
    else if (cmd == L"cc" || cmd == L"calendar")
    {
        RECT a{};
        HMONITOR mon = cursorMonitor();
        if (cmd == L"cc" ? bar::controlCenterAnchor(mon, a) : bar::clockAnchor(mon, a)) cmd == L"cc" ? toggleControlCenter(a) : toggleCalendar(a);
    }
    else if (!g_options.dev)
        return; // o resto são comandos de teste
    else if (util::startsWith(cmd, L"alt:"))
        shell::testKey(VK_LMENU, cmd == L"alt:1");
    else if (util::startsWith(cmd, L"who:"))
    {
        auto* a = apps::findByExe(cmd.substr(4));
        std::wstring item = a ? apps::itemId(*a) : L"exe:" + cmd.substr(4);
        util::log(L"quem: %s = %s", item.c_str(), apps::name(item).c_str());
    }
    else if (cmd == L"report")
        util::log(L"relato: %s", report::create(util::dataDir()).c_str());
    else if (cmd == L"report:ask")
        report::ask();
    else if (cmd == L"old:remove")
        shell::removeOldDiguin([](const std::wstring& e) { util::log(L"antigo: [%s] sobrou=%d", e.c_str(), shell::oldDiguinPresent() ? 1 : 0); });
    else if (cmd == L"update:check")
        update::check(false);
    else if (cmd == L"update:install")
        update::install();
    else if (cmd == L"update:ask")
        update::ask();
    else if (cmd == L"selftest:previous")
    {
        // instala por cima de outra versão deixada na pasta de teste
        shell::useTestIdentity();
        std::wstring error;
        bool ok = shell::install(error);
        util::log(L"autoteste anterior: ok=%d guardada=[%s]", ok ? 1 : 0, shell::previousVersion().c_str());
        util::log(L"autoteste anterior: limpo=%d", shell::removeTestInstall() ? 1 : 0);
    }
    else if (cmd == L"selftest:install")
    {
        // testes: instala (no ambiente isolado de quem roda o teste) e relata
        // (com um nome de teste, e apaga tudo em seguida)
        shell::useTestIdentity();
        std::wstring error;
        bool ok = shell::install(error);
        std::wstring lnk = util::knownFolder(FOLDERID_Programs) + L"\\Diguin Desktop 2 (teste).lnk";
        auto reg = util::regString(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\DiguinDesktop2Teste", L"UninstallString");
        util::log(L"autoteste instalar: ok=%d erro=[%s] exe=%s existe=%d atalho=%d registro=[%s]", ok ? 1 : 0, error.c_str(), shell::installedExe().c_str(), util::fileExists(shell::installedExe()) ? 1 : 0,
                  util::fileExists(lnk) ? 1 : 0, reg ? reg->c_str() : L"(nada)");
        // segunda instalação por cima (atualização)
        bool again = shell::install(error);
        bool removed = shell::removeTestInstall();
        util::log(L"autoteste instalar: de novo=%d removido=%d pasta ainda existe=%d atalho ainda existe=%d", again ? 1 : 0, removed ? 1 : 0, util::dirExists(shell::installDir()) ? 1 : 0, util::fileExists(lnk) ? 1 : 0);
    }
    else if (cmd == L"selftest:install-keep" || cmd == L"selftest:exists" || cmd == L"selftest:remove")
    {
        // instala num processo, confere em outro (aberto pelo Explorer) e remove
        shell::useTestIdentity();
        std::wstring lnk = util::knownFolder(FOLDERID_Programs) + L"\\Diguin Desktop 2 (teste).lnk";
        std::wstring error;
        if (cmd == L"selftest:install-keep")
        {
            bool ok = shell::install(error);
            util::log(L"autoteste instalar (mantido): ok=%d erro=[%s]", ok ? 1 : 0, error.c_str());
        }
        else if (cmd == L"selftest:remove")
            util::log(L"autoteste remover: %d", shell::removeTestInstall() ? 1 : 0);
        auto reg = util::regString(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\DiguinDesktop2Teste", L"UninstallString");
        util::log(L"autoteste estado: pacote=[%s] exe existe=%d atalho=%d registro=[%s]", shell::hostPackage().c_str(), util::fileExists(shell::installedExe()) ? 1 : 0, util::fileExists(lnk) ? 1 : 0,
                  reg ? reg->c_str() : L"(nada)");
    }
    else if (util::startsWith(cmd, L"selftest:cursors:"))
    {
        // selftest:cursors:<pasta> — só gera os arquivos, sem aplicar
        double t = util::now();
        bool ok = cursors::writeSet(cmd.substr(17), accentPalette()[cfg().accent].rgb);
        util::log(L"autoteste cursores: ok=%d em %.0f ms", ok ? 1 : 0, (util::now() - t) * 1000);
    }
    else if (util::startsWith(cmd, L"selftest:launch:"))
    {
        bool ok = shell::launchDetached(util::exePath(), cmd.substr(16));
        util::log(L"autoteste abrir: ok=%d", ok ? 1 : 0);
    }
    else if (cmd == L"welcome")
        prefs::showWelcome([](const prefs::WelcomeChoice* c) {
            if (c) prefs::welcomeStatus(L"(teste) nada foi instalado", true);
        });
    else if (util::startsWith(cmd, L"hover:"))
    {
        // hover:<x>[,<distância da base>]  ·  hover:off
        if (cmd == L"hover:off")
            dock::debugHover(0, -1);
        else
        {
            auto parts = util::split(cmd.substr(6), L',');
            dock::debugHover(_wtoi(parts[0].c_str()), parts.size() > 1 ? _wtoi(parts[1].c_str()) : 40);
        }
    }
    else if (util::startsWith(cmd, L"point:"))
    {
        auto xy = util::split(cmd.substr(6), L',');
        if (g_options.dev && xy.size() == 2) winanim::debugPointer(_wtoi(xy[0].c_str()), _wtoi(xy[1].c_str()));
    }
    else if (util::startsWith(cmd, L"win:"))
    {
        // win:<activate|minimize|close|open>:<começo do título>
        auto parts = util::split(cmd, L':');
        if (parts.size() < 3) return;
        for (auto& w : wins::list())
        {
            if (!util::startsWith(w.title, parts[2])) continue;
            HWND h = w.hwnd;
            if (parts[1] == L"activate") wins::activate(h);
            if (parts[1] == L"minimize") wins::minimize(h);
            if (parts[1] == L"close") wins::close(h);
            if (parts[1] == L"zoom") wins::toggleMaximize(h);
            if (parts[1] == L"open") winanim::opened(h);
            break;
        }
    }
    else if (cmd == L"box")
    {
        // a caixa de apps abertos, ancorada no relógio (testes)
        RECT a{};
        if (bar::clockAnchor(cursorMonitor(), a)) background::togglePanel(a);
    }
    else if (util::startsWith(cmd, L"choose:") || util::startsWith(cmd, L"end:"))
    {
        // pelo começo do título de uma das janelas
        std::wstring title = cmd.substr(cmd.find(L':') + 1);
        for (auto& w : wins::list())
        {
            if (!util::startsWith(w.title, title)) continue;
            std::wstring item = w.appId;
            RECT a{};
            if (cmd[0] == L'e')
                background::quit(item);
            else if (dock::iconRect(item, a))
                chooser::toggle(item, a);
            break;
        }
    }
    else if (util::startsWith(cmd, L"bounce:"))
        dock::bounce(cmd.substr(7));
    else if (util::startsWith(cmd, L"move:"))
        fakeMouse(cmd.substr(5), 0);
    else if (util::startsWith(cmd, L"tap:"))
        fakeMouse(cmd.substr(4), 1);
    else if (util::startsWith(cmd, L"rtap:"))
        fakeMouse(cmd.substr(5), 2);
    else if (util::startsWith(cmd, L"wheel:"))
        fakeMouse(cmd.substr(6), 3);
    else if (util::startsWith(cmd, L"key:"))
    {
        if (HWND fg = GetForegroundWindow(); fg && wins::isOurs(fg)) PostMessageW(fg, WM_KEYDOWN, (WPARAM)wcstoul(cmd.c_str() + 4, nullptr, 0), 0);
    }
    else if (util::startsWith(cmd, L"type:"))
    {
        if (HWND fg = GetForegroundWindow(); fg && wins::isOurs(fg))
            for (wchar_t ch : cmd.substr(5)) PostMessageW(fg, WM_CHAR, ch, 0);
    }
    else if (util::startsWith(cmd, L"set:"))
    {
        // set:<chave>=<valor> — muda uma preferência nos testes
        auto kv = util::split(cmd.substr(4), L'=');
        if (kv.size() == 2)
        {
            int v = _wtoi(kv[1].c_str());
            auto& c = cfg();
            if (kv[0] == L"theme") c.theme = v;
            else if (kv[0] == L"windowMotion") c.windowMotion = v != 0;
            else if (kv[0] == L"accent") c.accent = v;
            else if (kv[0] == L"dockHide") c.dockHide = v;
            else if (kv[0] == L"dockIcon") c.dockIcon = v;
            else if (kv[0] == L"barHeight") c.barHeight = v;
            else if (kv[0] == L"reduceTransparency") c.reduceTransparency = v != 0;
            else if (kv[0] == L"seconds") c.barShowSeconds = v != 0;
            gfx::refreshTheme();
            notifyConfigChanged();
        }
    }
}

} // namespace app

// ================================================================ entrada

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int)
{
    g_instance = inst;
    parseArgs();

    // processos auxiliares: saem antes de carregar qualquer coisa pesada
    if (!g_launch.watchdog.empty()) return shell::runWatchdog(g_launch.watchdog.c_str());

    // Aberto por um terminal ou por outro programa, recomeça a partir do Explorer: assim
    // nada do ambiente de quem nos abriu vem junto (ver shell::restartFromExplorer).
    if (!g_options.dev && !g_launch.direct && !shell::startedByExplorer())
    {
        init_apartment(apartment_type::single_threaded);
        if (shell::restartFromExplorer()) return 0;
        // sem Explorer para pedir: segue por aqui mesmo
    }

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (g_launch.uninstall || g_launch.update)
    {
        init_apartment(apartment_type::single_threaded);
        return g_launch.uninstall ? shell::uninstall() : runUpdate();
    }

    if (g_launch.handoff)
    {
        // a instância anterior está saindo para nos dar a vez
        if (HANDLE prev = OpenProcess(SYNCHRONIZE, FALSE, g_launch.handoff))
        {
            WaitForSingleObject(prev, 10000);
            CloseHandle(prev);
        }
        waitInstanceGone(3000);
    }

    HANDLE mutex = nullptr;
    if (!g_options.dev)
    {
        mutex = CreateMutexW(nullptr, TRUE, kMutex);
        if (GetLastError() == ERROR_ALREADY_EXISTS)
        {
            // já está aberto: repassa os comandos (ou abre as Preferências)
            if (g_launch.cmds.empty() && !g_launch.autostart && !g_launch.recovered) g_launch.cmds.push_back(L"prefs");
            sendToRunning(g_launch.cmds);
            if (mutex) CloseHandle(mutex);
            return 0;
        }
        // "--quit" sem ninguém aberto não deve abrir o app
        if (g_launch.cmds.size() == 1 && g_launch.cmds[0] == L"quit")
        {
            ReleaseMutex(mutex);
            CloseHandle(mutex);
            return 0;
        }
    }

    init_apartment(apartment_type::single_threaded);
    util::setLogEnabled(true);
    if (!g_options.dev)
    {
        // o registro não cresce para sempre
        std::wstring logPath = util::dataDir() + L"\\diguin.log";
        WIN32_FILE_ATTRIBUTE_DATA info{};
        if (GetFileAttributesExW(logPath.c_str(), GetFileExInfoStandard, &info) && info.nFileSizeLow > 512 * 1024) DeleteFileW(logPath.c_str());
        shell::installCrashHandler();
        SetCurrentProcessExplicitAppUserModelID(L"Diguin.Desktop.2");
    }

    DispatcherQueueOptions dqo{ sizeof(dqo), DQTYPE_THREAD_CURRENT, DQTAT_COM_STA };
    Windows::System::DispatcherQueueController dqc{ nullptr };
    if (FAILED(CreateDispatcherQueueController(dqo, reinterpret_cast<ABI::Windows::System::IDispatcherQueueController**>(put_abi(dqc))))) return 2;

    util::initDispatch();
    loadConfig();
    if (!gfx::init())
    {
        MessageBoxW(nullptr, L"Não foi possível iniciar o compositor gráfico do Windows.\nO Diguin Desktop precisa do Windows 10 (versão 1903) ou mais recente.", L"Diguin Desktop 2", MB_ICONERROR);
        return 3;
    }
    ui::initFrameClock();
    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    WTSRegisterSessionNotification(util::messageWindow(), NOTIFY_FOR_THIS_SESSION);

    util::addMessageHook([](UINT m, WPARAM w, LPARAM l, LRESULT& r) {
        switch (m)
        {
        case WM_COPYDATA:
        {
            auto* cds = reinterpret_cast<COPYDATASTRUCT*>(l);
            if (cds && cds->dwData == kCommandMagic && cds->lpData && cds->cbData >= sizeof(wchar_t))
            {
                std::wstring cmd(static_cast<const wchar_t*>(cds->lpData), cds->cbData / sizeof(wchar_t));
                while (!cmd.empty() && cmd.back() == L'\0') cmd.pop_back();
                util::post([cmd] { app::command(cmd); });
                r = 1;
                return true;
            }
            break;
        }
        case WM_SETTINGCHANGE:
            if (l && wcscmp(reinterpret_cast<const wchar_t*>(l), L"ImmersiveColorSet") == 0) util::post([] { gfx::refreshTheme(); });
            break;
        case WM_DISPLAYCHANGE:
        case WM_DPICHANGED:
            displaysChanged();
            break;
        case WM_QUERYENDSESSION:
            r = TRUE;
            return true;
        case WM_ENDSESSION:
            if (w)
            {
                // o Windows está saindo: grava e devolve a barra agora, não há depois
                saveConfigNow();
                shell::endSession();
            }
            break;
        case WM_POWERBROADCAST:
            if (w == PBT_APMRESUMEAUTOMATIC || w == PBT_APMRESUMESUSPEND)
                util::after(1500, [] {
                    gfx::checkDevice();
                    wins::rescanSoon();
                    bar::invalidate();
                });
            break;
        case WM_WTSSESSION_CHANGE:
            if (w == WTS_SESSION_UNLOCK || w == WTS_CONSOLE_CONNECT || w == WTS_REMOTE_CONNECT)
                util::after(600, [] {
                    gfx::checkDevice();
                    wins::rescanSoon();
                    bar::invalidate();
                });
            break;
        default:
            if (g_taskbarCreated && m == g_taskbarCreated) util::after(600, [] { explorerRestarted(); });
            break;
        }
        return false;
    });

    apps::init(); // o catálogo carrega em segundo plano
    apps::onChanged([] {
        if (g_seedPending) seedPins();
    });

    if (g_options.dev)
    {
        ui::setTestMode(true);
        if (!g_launch.backdrop.empty())
        {
            g_backdrop = std::make_unique<Backdrop>();
            g_backdrop->show(app::primaryMonitor(), g_launch.backdrop);
        }
        startShell();
    }
    else if (cfg().firstRun || g_launch.welcome)
        prefs::showWelcome(finishWelcome, g_launch.quiet);
    else
        startShell();

    {
        // comandos em sequência, com um intervalo, para os testes automatizados
        UINT delay = 0;
        for (auto& c : g_launch.cmds)
        {
            if (delay == 0)
                util::post([c] { app::command(c); });
            else
                util::after(delay, [c] { app::command(c); });
            delay += 700;
        }
    }
    if (g_options.exitAfterMs > 0) util::after((UINT)g_options.exitAfterMs, [] { app::quit(); });

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    saveConfigNow();
    app::closeTransientPanels();
    stopShell();
    WTSUnRegisterSessionNotification(util::messageWindow());
    prefs::shutdown();
    panels::shutdown();
    spotlight::shutdown();
    launchpad::shutdown();
    sys::shutdown();
    wins::shutdown();
    g_backdrop.reset();
    ui::shutdownUi();
    ui::shutdownFrameClock();
    util::stopWorkers();
    gfx::shutdown();
    util::shutdownDispatch();
    if (mutex)
    {
        ReleaseMutex(mutex);
        CloseHandle(mutex);
    }
    return 0;
}
