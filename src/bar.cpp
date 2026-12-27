#include "pch.h"
#include "bar.h"
#include "app.h"
#include "apps.h"
#include "config.h"
#include "dock.h"
#include "gfx.h"
#include "shell.h"
#include "sys.h"
#include "tray.h"
#include "background.h"
#include "ui.h"
#include "update.h"
#include "util.h"
#include "wins.h"

namespace bar {

using namespace winrt;
using gfx::Color;
using ui::ID;
using ui::Rect;

namespace {

const UINT WM_APPBAR = WM_APP + 40;

class Bar;
std::vector<std::unique_ptr<Bar>> g_bars;
std::wstring g_signature;
bool g_started = false;
std::wstring g_clock;
std::wstring g_stats;
std::wstring g_appId, g_appName, g_title;
UINT_PTR g_statsTimer = 0;
int g_clockGen = 0;

void invalidateAll();

// ---------------------------------------------------------------- textos

void updateClock()
{
    SYSTEMTIME st;
    GetLocalTime(&st);
    auto& c = cfg();
    const wchar_t* tf = c.clock24 ? (c.barShowSeconds ? L"HH:mm:ss" : L"HH:mm") : (c.barShowSeconds ? L"h:mm:ss tt" : L"h:mm tt");
    wchar_t t[64]{}, d[64]{};
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &st, tf, t, 64);
    std::wstring text = t;
    if (c.barShowDate)
    {
        GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &st, L"ddd d MMM", d, 64, nullptr);
        std::wstring ds = d;
        ds.erase(std::remove(ds.begin(), ds.end(), L'.'), ds.end());
        if (!ds.empty()) ds[0] = (wchar_t)towupper(ds[0]);
        text = ds + L"   " + text;
    }
    if (text != g_clock)
    {
        g_clock = text;
        invalidateAll();
    }
}

void scheduleClock()
{
    int gen = ++g_clockGen;
    SYSTEMTIME st;
    GetLocalTime(&st);
    UINT wait = cfg().barShowSeconds ? (1000 - st.wMilliseconds) + 5 : (60 - st.wSecond) * 1000 - st.wMilliseconds + 25;
    util::after(std::max<UINT>(wait, 20), [gen] {
        if (gen != g_clockGen || !g_started) return;
        updateClock();
        scheduleClock();
    });
}

void updateStats()
{
    sys::Stats s = sys::stats();
    std::wstring text = util::format(L"CPU %d%%   RAM %d%%", (int)std::lround(s.cpu * 100), (int)std::lround(s.mem * 100));
    if (text != g_stats)
    {
        g_stats = text;
        invalidateAll();
    }
}

// "Documento — Bloco de Notas" → "Documento" quando o nome do app já aparece ao lado
std::wstring cleanTitle(std::wstring title, const std::wstring& appName)
{
    if (appName.empty()) return title;
    for (const wchar_t* sep : { L" - ", L" — ", L" – ", L" | " })
    {
        std::wstring tail = sep + appName;
        if (title.size() > tail.size() && util::iequals(std::wstring_view(title).substr(title.size() - tail.size()), tail))
        {
            title.resize(title.size() - tail.size());
            break;
        }
    }
    if (util::iequals(title, appName)) return L"";
    return title;
}

void updateActive()
{
    std::wstring id, name, title;
    if (!wins::desktopActive() && !wins::activeApp().empty())
    {
        id = wins::activeApp();
        name = apps::name(id);
        if (const wins::Win* w = wins::get(wins::active())) title = cleanTitle(w->title, name);
    }
    else
        name = L"Área de Trabalho";
    if (id != g_appId || name != g_appName || title != g_title)
    {
        g_appId = id;
        g_appName = name;
        g_title = title;
        invalidateAll();
    }
}

// ---------------------------------------------------------------- menus

void addPowerItems(std::vector<ui::MenuItem>& m)
{
    ui::MenuItem lock;
    lock.label = L"Bloquear tela";
    lock.glyph = L'\uE72E';
    lock.hint = L"Win+L";
    lock.action = [] { sys::lock(); };
    m.push_back(lock);
    ui::MenuItem sleep;
    sleep.label = L"Suspender";
    sleep.glyph = L'\uE708';
    sleep.action = [] { sys::sleep(); };
    m.push_back(sleep);
    ui::MenuItem restart;
    restart.label = L"Reiniciar…";
    restart.glyph = L'\uE777';
    restart.action = [] { ui::confirm(L"Reiniciar o computador?", L"Os apps abertos serão fechados. Salve o que estiver fazendo antes de continuar.", L"Reiniciar", false, [] { sys::restart(); }); };
    m.push_back(restart);
    ui::MenuItem off;
    off.label = L"Desligar…";
    off.glyph = L'\uE7E8';
    off.action = [] { ui::confirm(L"Desligar o computador?", L"Os apps abertos serão fechados. Salve o que estiver fazendo antes de continuar.", L"Desligar", true, [] { sys::powerOff(); }); };
    m.push_back(off);
    ui::MenuItem out;
    out.label = L"Sair da conta…";
    out.glyph = L'\uE77B';
    out.action = [] { ui::confirm(L"Sair da sua conta?", L"Todos os apps serão fechados e a sessão será encerrada.", L"Sair", false, [] { sys::signOut(); }); };
    m.push_back(out);
}

void logoMenu(const RECT& anchor)
{
    std::vector<ui::MenuItem> m;
    ui::MenuItem about;
    about.label = L"Sobre o Diguin Desktop";
    about.action = [] { app::openPrefs(5); };
    m.push_back(about);
    if (update::pending() && update::state() != update::State::Installing)
    {
        ui::MenuItem up;
        up.label = L"Atualizar para o " + update::latest() + L"…";
        up.glyph = L'\uE896';
        up.action = [] { update::ask(); };
        m.push_back(up);
    }
    ui::MenuItem prefs;
    prefs.label = L"Preferências…";
    prefs.glyph = L'\uE713';
    prefs.action = [] { app::openPrefs(0); };
    m.push_back(prefs);
    m.push_back(ui::MenuItem::sep());
    ui::MenuItem lp;
    lp.label = L"Launchpad";
    lp.glyph = L'\uE71D';
    lp.action = [] { app::toggleLaunchpad(); };
    m.push_back(lp);
    ui::MenuItem sp;
    sp.label = L"Spotlight";
    sp.glyph = L'\uE721';
    sp.hint = cfg().altSpaceSpotlight ? L"Alt+Espaço" : L"";
    sp.action = [] { app::toggleSpotlight(); };
    m.push_back(sp);
    m.push_back(ui::MenuItem::sep());
    ui::MenuItem files;
    files.label = L"Explorador de Arquivos";
    files.glyph = L'\uE838';
    files.action = [] { apps::launch(L"app:Microsoft.Windows.Explorer"); };
    m.push_back(files);
    ui::MenuItem settings;
    settings.label = L"Configurações do Windows";
    settings.glyph = L'\uE115';
    settings.action = [] { apps::openPath(L"ms-settings:"); };
    m.push_back(settings);
    ui::MenuItem tm;
    tm.label = L"Gerenciador de Tarefas";
    tm.glyph = L'\uE9D9';
    tm.hint = L"Ctrl+Shift+Esc";
    tm.action = [] { apps::openPath(L"taskmgr.exe"); };
    m.push_back(tm);
    m.push_back(ui::MenuItem::sep());
    addPowerItems(m);
    m.push_back(ui::MenuItem::sep());
    ui::MenuItem quit;
    quit.label = L"Encerrar o Diguin Desktop";
    quit.glyph = L'\uE711';
    quit.action = [] { app::quit(); };
    m.push_back(quit);
    ui::showMenu(std::move(m), anchor, 0, false, 250);
}

void appMenu(const RECT& anchor)
{
    std::vector<ui::MenuItem> m;
    std::wstring id = g_appId;
    if (id.empty())
    {
        ui::MenuItem show;
        show.label = L"Mostrar todas as janelas";
        show.glyph = L'\uE7C4';
        show.action = [] {
            for (auto& w : wins::list())
                if (w.minimized) ShowWindowAsync(w.hwnd, SW_RESTORE);
        };
        m.push_back(show);
        ui::MenuItem lp;
        lp.label = L"Abrir Launchpad";
        lp.glyph = L'\uE71D';
        lp.action = [] { app::toggleLaunchpad(); };
        m.push_back(lp);
        ui::showMenu(std::move(m), anchor, 0, false, 220);
        return;
    }
    HWND active = wins::active();
    auto ws = wins::ofApp(id);
    if (ws.size() > 1)
    {
        m.push_back(ui::MenuItem::title(L"Janelas"));
        int count = 0;
        for (auto* w : ws)
        {
            if (++count > 9) break;
            ui::MenuItem x;
            x.label = w->title.size() > 54 ? w->title.substr(0, 52) + L"…" : w->title;
            x.checked = w->hwnd == active;
            HWND h = w->hwnd;
            x.action = [h] { wins::activate(h); };
            m.push_back(x);
        }
        m.push_back(ui::MenuItem::sep());
    }
    ui::MenuItem nw;
    nw.label = L"Nova janela";
    nw.glyph = L'\uE8A7';
    nw.action = [id] { apps::launch(id); };
    m.push_back(nw);
    if (active && wins::get(active))
    {
        ui::MenuItem mn;
        mn.label = L"Minimizar";
        mn.glyph = L'\uE921';
        mn.action = [active] { wins::minimize(active); };
        m.push_back(mn);
        ui::MenuItem mx;
        mx.label = IsZoomed(active) ? L"Restaurar tamanho" : L"Maximizar";
        mx.glyph = IsZoomed(active) ? L'\uE923' : L'\uE922';
        mx.action = [active] { wins::toggleMaximize(active); };
        m.push_back(mx);
    }
    bool pinned = dock::isPinned(id);
    ui::MenuItem pin;
    pin.label = pinned ? L"Remover do Dock" : L"Manter no Dock";
    pin.glyph = pinned ? L'\uE77A' : L'\uE718';
    pin.action = [id, pinned] { dock::setPinned(id, !pinned); };
    m.push_back(pin);
    if (active && wins::get(active))
    {
        m.push_back(ui::MenuItem::sep());
        ui::MenuItem cl;
        cl.label = L"Fechar janela";
        cl.glyph = L'\uE711';
        cl.hint = L"Alt+F4";
        cl.danger = true;
        cl.action = [active] { wins::close(active); };
        m.push_back(cl);
    }
    ui::showMenu(std::move(m), anchor, 0, false, 220);
}

void barMenu(const RECT& anchor)
{
    std::vector<ui::MenuItem> m;
    auto toggle = [&](const wchar_t* label, bool Config::* field) {
        ui::MenuItem x;
        x.label = label;
        x.checked = cfg().*field;
        x.action = [field] {
            cfg().*field = !(cfg().*field);
            notifyConfigChanged();
        };
        m.push_back(x);
    };
    m.push_back(ui::MenuItem::title(L"Mostrar na barra"));
    toggle(L"Título da janela", &Config::barShowTitle);
    toggle(L"Uso de CPU e memória", &Config::barShowStats);
    toggle(L"Mídia em reprodução", &Config::barShowMedia);
    toggle(L"Data", &Config::barShowDate);
    toggle(L"Segundos", &Config::barShowSeconds);
    m.push_back(ui::MenuItem::sep());
    ui::MenuItem prefs;
    prefs.label = L"Preferências da barra…";
    prefs.glyph = L'\uE713';
    prefs.action = [] { app::openPrefs(2); };
    m.push_back(prefs);
    ui::showMenu(std::move(m), anchor, 1, false, 230);
}

// ---------------------------------------------------------------- janela da barra

class Bar : public ui::Canvas
{
public:
    explicit Bar(HMONITOR mon) : mon_(mon)
    {
        MONITORINFO mi{ sizeof(mi) };
        if (!GetMonitorInfoW(mon, &mi)) return;
        float sc = ui::scaleForMonitor(mon);
        int h = (int)std::round(std::clamp(cfg().barHeight, 24, 40) * sc);
        rect_ = RECT{ mi.rcMonitor.left, mi.rcMonitor.top + app::options().barDrop, mi.rcMonitor.right, mi.rcMonitor.top + app::options().barDrop + h };
        home_ = rect_;
        if (!create(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, WS_POPUP, L"Diguin Bar", rect_)) return;
        int w = rect_.right - rect_.left;
        glass_.create(gfx::Material::Bar, (float)w, (float)h, 0, 0);
        glass_.rim.IsVisible(false);
        root.Children().InsertAtTop(glass_.root);
        attachContent(glass_.body);
        setContentSize(w, h);
        if (!app::options().dev && !app::options().noAppBar) registerAppBar();
        logic();
        paint();
        fullscreen_ = wins::fullscreen(mon_);
        if (!fullscreen_)
        {
            ShowWindow(hwnd, SW_SHOWNOACTIVATE);
            if (gfx::motion())
            {
                glass_.root.Offset({ 0, -(float)h, 0 });
                gfx::animVec3(glass_.root, L"Offset", { 0, 0, 0 }, 460, gfx::Ease::OutStrong, 60);
            }
        }
    }

    ~Bar() override
    {
        if (appbar_ && hwnd)
        {
            APPBARDATA abd{ sizeof(abd) };
            abd.hWnd = hwnd;
            SHAppBarMessage(ABM_REMOVE, &abd);
        }
        glass_.destroy();
    }

    HMONITOR monitor() const { return mon_; }
    bool ok() const { return hwnd != nullptr; }

    void evaluate()
    {
        if (!hwnd) return;
        bool fs = wins::fullscreen(mon_);
        if (fs == fullscreen_) return;
        fullscreen_ = fs;
        ShowWindow(hwnd, fs ? SW_HIDE : SW_SHOWNOACTIVATE);
        if (fs) return;
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        positionAppBar();
    }

    RECT screenRect(const Rect& r) const
    {
        return RECT{ rect_.left + (LONG)r.x, rect_.top + (LONG)r.y, rect_.left + (LONG)r.r(), rect_.top + (LONG)r.b() };
    }
    RECT ccAnchor() const { return screenRect(ccR_); }
    RECT clockAnchor() const { return screenRect(clockR_); }

protected:
    void registerAppBar()
    {
        APPBARDATA abd{ sizeof(abd) };
        abd.hWnd = hwnd;
        abd.uCallbackMessage = WM_APPBAR;
        if (!SHAppBarMessage(ABM_NEW, &abd)) return;
        appbar_ = true;
        positionAppBar();
    }

    void positionAppBar()
    {
        if (!appbar_ || wins::playing()) return; // evaluate() refaz quando o jogo sair
        APPBARDATA abd{ sizeof(abd) };
        abd.hWnd = hwnd;
        abd.uEdge = ABE_TOP;
        abd.rc = home_; // sempre pede o topo do monitor; o Windows desce se houver outra barra ali
        int h = home_.bottom - home_.top;
        SHAppBarMessage(ABM_QUERYPOS, &abd);
        abd.rc.bottom = abd.rc.top + h;
        SHAppBarMessage(ABM_SETPOS, &abd);
        rect_ = abd.rc;
        SetWindowPos(hwnd, HWND_TOPMOST, rect_.left, rect_.top, rect_.right - rect_.left, h, SWP_NOACTIVATE);
    }

    LRESULT onMessage(UINT msg, WPARAM wp, LPARAM lp) override
    {
        switch (msg)
        {
        case WM_MOUSEMOVE:
            if (cfg().hotCorner)
            {
                int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
                bool corner = x <= 1 && y <= 1;
                if (corner && !cornerArmed_)
                {
                    cornerArmed_ = true;
                    util::after(160, [this, weak = alive()] {
                        if (weak.expired()) return;
                        POINT pt;
                        GetCursorPos(&pt);
                        bool still = pt.x >= rect_.left && pt.x <= rect_.left + 1 && pt.y >= rect_.top && pt.y <= rect_.top + 1;
                        if (still && GetAsyncKeyState(VK_LBUTTON) >= 0) shell::taskView();
                    });
                }
                else if (x > 8 || y > 8)
                    cornerArmed_ = false;
            }
            break;
        case WM_APPBAR:
            if (wp == ABN_POSCHANGED)
                positionAppBar();
            else if (wp == ABN_FULLSCREENAPP)
                wins::rescanSoon();
            return 0;
        case WM_WINDOWPOSCHANGED:
            if (appbar_)
            {
                APPBARDATA abd{ sizeof(abd) };
                abd.hWnd = hwnd;
                SHAppBarMessage(ABM_WINDOWPOSCHANGED, &abd);
            }
            break;
        case WM_ACTIVATE:
            if (appbar_)
            {
                APPBARDATA abd{ sizeof(abd) };
                abd.hWnd = hwnd;
                SHAppBarMessage(ABM_ACTIVATE, &abd);
            }
            break;
        }
        return ui::Canvas::onMessage(msg, wp, lp);
    }

    void onMouseLeave() override
    {
        cornerArmed_ = false;
        setTrayHover(0, Rect{});
    }

    void setTrayHover(int key, const Rect& r)
    {
        if (key == trayHover_) return;
        trayHover_ = key;
        ui::hideHint();
        if (!key) return;
        int gen = ++hintGen_;
        RECT anchor = screenRect(r);
        util::after(520, [this, gen, key, anchor, weak = alive()] {
            if (weak.expired() || gen != hintGen_ || trayHover_ != key || ui::menuOpen()) return;
            std::wstring tip;
            if (key == INT_MIN)
                tip = background::panelOpen() ? L"" : L"Apps abertos e em segundo plano";
            else if (key < 0)
            {
                auto& lost = background::lost();
                if (size_t i = (size_t)(-1 - key); i < lost.size()) tip = apps::name(lost[i].item);
            }
            else
                for (auto& icon : tray::icons())
                    if (icon.key == key) tip = icon.tip.empty() ? apps::name(background::itemOf(icon.pid)) : icon.tip;
            if (!tip.empty()) ui::showHint(tip, anchor, false);
        });
    }

    void build(ui::Ui& ui) override
    {
        auto& th = ui.th;
        auto& c = cfg();
        float W = (float)surface_.width(), H = (float)surface_.height();
        bool consumed = false;
        ui.fill(Rect{ 0, H - 1, W, 1 }, th.dark ? Color(1, 1, 1, 0.07f) : Color(0, 0, 0, 0.10f));

        auto highlight = [&](const Rect& r, uint32_t id, bool open) {
            if (!ui.p) return;
            Rect h = r.inset(ui.px(1), ui.px(3));
            if (open || ui.held(id))
                ui.round(h, ui.px(6), th.press);
            else if (hotId() == id)
                ui.round(h, ui.px(6), th.hover);
        };
        auto pressed = [&](const Rect& r, uint32_t id) {
            bool clicked = ui.click(r, id);
            if (ui.over(r)) consumed = true;
            return clicked;
        };

        // ---------------- lado direito (da borda para o centro)
        float rx = W - ui.px(6);
        auto take = [&](float w) {
            rx -= w;
            return Rect{ rx, 0, w, H };
        };

        Rect clock = take(ui.textW(g_clock, 13, gfx::Medium) + ui.px(18));
        clockR_ = clock;
        if (pressed(clock, ID("clock"))) app::toggleCalendar(screenRect(clock));
        highlight(clock, ID("clock"), app::calendarOpen());
        ui.text(g_clock, clock, 13, th.text, gfx::Medium, 1, 1);

        Rect cc = take(ui.px(30));
        ccR_ = cc;
        if (pressed(cc, ID("cc"))) app::toggleControlCenter(screenRect(cc));
        highlight(cc, ID("cc"), app::controlCenterOpen());
        if (ui.p) ui::drawControlIcon(*ui.p, Rect{ cc.cx() - ui.px(8), cc.cy() - ui.px(8), ui.px(16), ui.px(16) }, th.text);

        Rect spot = take(ui.px(30));
        if (pressed(spot, ID("spot"))) app::toggleSpotlight();
        highlight(spot, ID("spot"), false);
        ui.icon(L'\uE721', spot, 13.5f, th.text);

        sys::Battery bat = sys::battery();
        if (bat.present)
        {
            std::wstring pct = util::format(L"%d%%", bat.percent);
            Rect b = take(ui.textW(pct, 12.5f) + ui.px(44));
            if (pressed(b, ID("bat"))) app::toggleControlCenter(screenRect(cc));
            highlight(b, ID("bat"), false);
            ui.text(pct, Rect{ b.x + ui.px(8), b.y, b.w, b.h }, 12.5f, th.text, gfx::Regular, 0, 1);
            if (ui.p)
            {
                Color fill = bat.charging ? th.good : (bat.percent <= 20 ? th.danger : th.text);
                ui::drawBattery(*ui.p, Rect{ b.r() - ui.px(32), b.cy() - ui.px(6), ui.px(25), ui.px(12) }, bat.percent / 100.f, bat.charging, th.text, fill);
            }
        }

        if (sys::audioAvailable())
        {
            Rect v = take(ui.px(30));
            if (!ui.p && ui.in.wheel != 0 && ui.over(v)) sys::setVolume(sys::volume() + ui.in.wheel * 0.02f);
            if (ui.mclick(v, ID("vol"))) sys::setMuted(!sys::muted());
            if (pressed(v, ID("vol"))) app::toggleControlCenter(screenRect(cc));
            highlight(v, ID("vol"), false);
            float vol = sys::volume();
            wchar_t g = (sys::muted() || vol < 0.005f) ? L'\uE74F' : (vol < 0.34f ? L'\uE993' : (vol < 0.67f ? L'\uE994' : L'\uE995'));
            ui.icon(g, v, 14.5f, sys::muted() ? th.text3 : th.text);
        }

        {
            const sys::Network& net = sys::network();
            Rect n = take(ui.px(30));
            if (pressed(n, ID("net"))) app::toggleControlCenter(screenRect(cc));
            highlight(n, ID("net"), false);
            wchar_t g = L'\uE774';
            if (net.connected) g = net.wifi ? (net.signal < 25 ? L'\uE872' : (net.signal < 50 ? L'\uE873' : (net.signal < 75 ? L'\uE874' : L'\uE701'))) : L'\uE839';
            ui.icon(g, n, 14, net.connected ? th.text : th.text3);
        }

        if (c.barShowStats && !g_stats.empty())
        {
            Rect s = take(ui.textW(L"CPU 100%   RAM 100%", 12) + ui.px(14));
            if (pressed(s, ID("stats"))) apps::openPath(L"taskmgr.exe");
            highlight(s, ID("stats"), false);
            ui.text(g_stats, s, 12, th.text2, gfx::Regular, 1, 1);
        }

        const sys::Media& media = sys::media();
        if (c.barShowMedia && media.has)
        {
            std::wstring label = media.artist.empty() ? media.title : media.title + L" — " + media.artist;
            float tw = std::min(ui.textW(label, 12.5f), ui.px(210));
            Rect m = take(tw + ui.px(38));
            if (ui.rclick(m, ID("media")))
            {
                sys::mediaNext();
                consumed = true;
            }
            if (pressed(m, ID("media"))) sys::mediaPlayPause();
            highlight(m, ID("media"), false);
            ui.icon(media.playing ? L'\uE769' : L'\uE768', Rect{ m.x + ui.px(6), m.y, ui.px(20), m.h }, 11.5f, th.text);
            ui.text(label, Rect{ m.x + ui.px(28), m.y, tw + ui.px(4), m.h }, 12.5f, th.text2, gfx::Regular, 0, 1);
        }

        // ---------------- bandeja
        int hoverKey = 0;
        Rect hoverRect;
        if (c.trayHost)
        {
            float step = ui.px(26), k = ui.px(16);
            auto appIcon = [&](const std::wstring& item, const Rect& cell) {
                if (!ui.p) return;
                auto bmp = apps::icon(item, (int)k, [this, weak = alive()] {
                    if (!weak.expired()) invalidate();
                });
                if (bmp) ui.image(bmp.get(), Rect{ std::round(cell.cx() - k / 2), std::round(cell.cy() - k / 2), k, k });
            };
            auto& icons = tray::icons();
            auto& lost = background::lost();
            size_t n = std::min<size_t>(icons.size(), 14);
            rx -= ui.px(4);
            // apps com ícone que não chegou até nós: o clique abre, o botão direito mostra o menu
            for (size_t i = 0; i < std::min<size_t>(lost.size(), 6); ++i)
            {
                Rect cell = take(step);
                uint32_t id = ID("fundo", (int)std::hash<std::wstring>{}(lost[i].item));
                if (ui.over(cell))
                {
                    consumed = true;
                    hoverKey = -1 - (int)i;
                    hoverRect = cell;
                }
                background::App a = lost[i];
                highlight(cell, id, false);
                appIcon(a.item, cell);
                if (ui.click(cell, id))
                {
                    ui::hideHint();
                    background::open(a);
                    break;
                }
                if (ui.rclick(cell, id))
                {
                    ui::hideHint();
                    background::menu(a, screenRect(cell));
                    break;
                }
            }
            for (size_t i = 0; i < n; ++i)
            {
                const tray::Icon& icon = icons[n - 1 - i];
                Rect cell = take(step);
                uint32_t id = ID("tray", icon.key);
                POINT pt{ rect_.left + (LONG)cell.cx(), rect_.top + (LONG)cell.cy() };
                if (ui.over(cell))
                {
                    consumed = true;
                    hoverKey = icon.key;
                    hoverRect = cell;
                }
                if (!ui.p)
                {
                    tray::setRect(icon.key, screenRect(cell));
                    if (ui.in.pressed && ui.in.dbl && ui.over(cell))
                    {
                        tray::mouse(icon.key, WM_LBUTTONDBLCLK, pt);
                        trayDouble_ = true;
                    }
                }
                if (ui.click(cell, id))
                {
                    ui::hideHint();
                    if (!trayDouble_) tray::mouse(icon.key, WM_LBUTTONDOWN, pt);
                    tray::mouse(icon.key, WM_LBUTTONUP, pt);
                    trayDouble_ = false;
                }
                if (ui.rclick(cell, id))
                {
                    ui::hideHint();
                    tray::mouse(icon.key, WM_RBUTTONDOWN, pt);
                    tray::mouse(icon.key, WM_RBUTTONUP, pt);
                }
                if (ui.mclick(cell, id))
                {
                    tray::mouse(icon.key, WM_MBUTTONDOWN, pt);
                    tray::mouse(icon.key, WM_MBUTTONUP, pt);
                }
                highlight(cell, id, false);
                if (icon.bmp)
                    ui.image(icon.bmp.get(), Rect{ std::round(cell.cx() - k / 2), std::round(cell.cy() - k / 2), k, k });
                else
                    appIcon(background::itemOf(icon.pid), cell);
            }
            Rect more = take(ui.px(24));
            if (pressed(more, ID("fundo"))) background::togglePanel(screenRect(more));
            highlight(more, ID("fundo"), background::panelOpen());
            ui.icon(background::panelOpen() ? L'\uE70E' : L'\uE70D', more, 10, th.text);
            if (ui.over(more))
            {
                hoverKey = INT_MIN;
                hoverRect = more;
            }
        }
        if (!ui.p) setTrayHover(hoverKey, hoverRect);

        // ---------------- lado esquerdo
        float x = ui.px(6);
        Rect logo{ x, 0, ui.px(34), H };
        x += logo.w;
        if (pressed(logo, ID("logo"))) logoMenu(screenRect(logo));
        highlight(logo, ID("logo"), false);
        if (ui.p) ui::drawLogo(*ui.p, Rect{ logo.cx() - ui.px(8.5f), logo.cy() - ui.px(8.5f), ui.px(17), ui.px(17) }, th.text, th.accent);

        float room = rx - x - ui.px(14);
        float nameW = std::min(ui.textW(g_appName, 13, gfx::Semibold) + ui.px(18), std::max(0.f, room));
        if (nameW > ui.px(30))
        {
            Rect name{ x, 0, nameW, H };
            x += nameW;
            if (pressed(name, ID("app"))) appMenu(screenRect(name));
            highlight(name, ID("app"), false);
            ui.text(g_appName, name.inset(ui.px(9), 0), 13, th.text, gfx::Semibold, 0, 1);
        }
        room = rx - x - ui.px(18);
        if (c.barShowTitle && !g_title.empty() && room > ui.px(60))
        {
            Rect t{ x + ui.px(4), 0, std::min(room, ui.textW(g_title, 12.5f) + ui.px(6)), H };
            ui.text(g_title, t, 12.5f, th.text2, gfx::Regular, 0, 1);
        }

        // ---------------- área livre
        if (!ui.p && !consumed && ui.in.inside)
        {
            if (ui.in.rreleased)
            {
                RECT a{ rect_.left + (LONG)ui.in.mx - 1, rect_.top, rect_.left + (LONG)ui.in.mx + 1, rect_.bottom };
                barMenu(a);
            }
            else if (ui.in.pressed && ui.in.dbl && wins::active() && !wins::desktopActive())
                wins::toggleMaximize(wins::active());
        }
    }

    HMONITOR mon_;
    RECT rect_{};
    gfx::GlassNode glass_;
    bool appbar_ = false;
    RECT home_{}; // posição preferida (topo do monitor)
    bool fullscreen_ = false;
    Rect ccR_, clockR_;
    int trayHover_ = 0;
    int hintGen_ = 0;
    bool cornerArmed_ = false;
    bool trayDouble_ = false;
};

void invalidateAll()
{
    for (auto& b : g_bars) b->invalidate();
}

std::wstring signature()
{
    auto& c = cfg();
    std::wstring sig = util::format(L"%d|%d|%d|%d", c.barEnabled ? 1 : 0, c.barAllMonitors ? 1 : 0, c.barHeight, app::options().barDrop);
    for (HMONITOR m : app::monitors())
    {
        MONITORINFO mi{ sizeof(mi) };
        GetMonitorInfoW(m, &mi);
        sig += util::format(L"|%p:%d,%d,%d,%d:%.2f", (void*)m, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right, mi.rcMonitor.bottom, ui::scaleForMonitor(m));
    }
    return sig;
}

void rebuild()
{
    g_bars.clear();
    if (!cfg().barEnabled) return;
    auto mons = app::monitors();
    if (mons.empty()) return;
    if (!cfg().barAllMonitors) mons.resize(1);
    for (HMONITOR m : mons)
    {
        auto b = std::make_unique<Bar>(m);
        if (b->ok()) g_bars.push_back(std::move(b));
    }
}

void applyTimers()
{
    bool wantStats = cfg().barEnabled && cfg().barShowStats;
    if (wantStats && !g_statsTimer)
    {
        updateStats();
        g_statsTimer = util::every(2000, [] { updateStats(); });
    }
    else if (!wantStats && g_statsTimer)
        util::cancel(g_statsTimer);
    updateClock();
    scheduleClock();
}

Bar* barFor(HMONITOR mon)
{
    for (auto& b : g_bars)
        if (b->monitor() == mon) return b.get();
    return g_bars.empty() ? nullptr : g_bars.front().get();
}

} // namespace

void invalidate() { invalidateAll(); }

void refresh()
{
    if (!g_started) return;
    applyTimers();
    std::wstring sig = signature();
    if (sig != g_signature)
    {
        g_signature = sig;
        rebuild();
        return;
    }
    invalidateAll();
}


void reset()
{
    if (!g_started) return;
    g_signature = signature();
    rebuild();
}

bool controlCenterAnchor(HMONITOR mon, RECT& out)
{
    Bar* b = barFor(mon);
    if (!b) return false;
    out = b->ccAnchor();
    return true;
}

bool clockAnchor(HMONITOR mon, RECT& out)
{
    Bar* b = barFor(mon);
    if (!b) return false;
    out = b->clockAnchor();
    return true;
}

void powerMenu(const RECT& anchor, bool above)
{
    std::vector<ui::MenuItem> m;
    addPowerItems(m);
    ui::showMenu(std::move(m), anchor, 2, above, 210);
}

void init()
{
    if (g_started) return;
    g_started = true;
    updateActive();
    g_signature = signature();
    applyTimers();
    rebuild();
    wins::onChanged([] {
        updateActive();
        for (auto& b : g_bars) b->evaluate();
    });
    wins::onMoved([] {
        for (auto& b : g_bars) b->evaluate();
    });
    apps::onChanged([] { updateActive(); });
    sys::onChanged([](unsigned) { invalidateAll(); });
    tray::onChanged([] { invalidateAll(); });
    onConfigChanged([] { refresh(); });
    gfx::onThemeChanged([] { invalidateAll(); });
    gfx::onDeviceReset([] { invalidateAll(); });
}

void shutdown()
{
    g_started = false;
    util::cancel(g_statsTimer);
    ++g_clockGen;
    g_bars.clear();
}

} // namespace bar
