#include "pch.h"
#include "panels.h"
#include "app.h"
#include "apps.h"
#include "bar.h"
#include "config.h"
#include "gfx.h"
#include "sys.h"
#include "ui.h"
#include "util.h"

namespace panels {

using gfx::Color;
using ui::ID;
using ui::Rect;

namespace {

// ================================================================ Central de Controle

class ControlCenter : public ui::Panel
{
public:
    static constexpr float kW = 344;

    void toggle(const RECT& anchor)
    {
        if (isOpen())
        {
            close();
            return;
        }
        style.material = gfx::Material::Panel;
        style.radius = 20;
        style.shadow = 40;
        style.shadowAlpha = 0.46f;
        sys::refreshNetwork();
        openAnchored(anchor, 2, false, kW, height(), 8);
    }

    void systemChanged()
    {
        if (!isOpen()) return;
        resizeContent(kW, height());
        invalidate();
    }

protected:
    static constexpr float kPad = 12, kGap = 10, kTile = 62, kSlider = 66, kMedia = 76, kBattery = 46, kActions = 44;

    float height() const
    {
        float h = kPad + kTile * 2 + kGap; // quatro atalhos
        if (sys::audioAvailable()) h += kGap + kSlider;
        if (sys::brightnessAvailable()) h += kGap + kSlider;
        if (sys::media().has) h += kGap + kMedia;
        if (sys::battery().present) h += kGap + kBattery;
        h += kGap + kActions + kPad;
        return h;
    }

    bool shortcut(ui::Ui& ui, const Rect& r, uint32_t id, wchar_t glyph, const std::wstring& title, const std::wstring& sub, bool on, bool dim = false)
    {
        auto& th = ui.th;
        bool clicked = ui.click(r, id);
        ui.tile(r, 16);
        if (ui.p)
        {
            float t = ui.anim(id, on ? 1.f : 0.f, 20.f);
            float k = ui.px(34);
            Rect ic{ r.x + ui.px(11), r.cy() - k / 2, k, k };
            Color off = th.dark ? Color(1, 1, 1, hotId() == id ? 0.20f : 0.14f) : Color(0, 0, 0, hotId() == id ? 0.13f : 0.09f);
            ui.circle(ic.cx(), ic.cy(), k / 2, gfx::mix(off, th.accent, t));
            ui.icon(glyph, ic, 15, t > 0.5f ? th.onAccent : (dim ? th.text3 : th.text));
            float tx = ic.r() + ui.px(9), tw = r.r() - tx - ui.px(8);
            ui.text(title, Rect{ tx, r.cy() - ui.px(17), tw, ui.px(18) }, 13, dim ? th.text2 : th.text, gfx::Semibold);
            ui.text(sub, Rect{ tx, r.cy() + ui.px(1), tw, ui.px(16) }, 11.5f, th.text2);
        }
        return clicked;
    }

    void outputMenu(const Rect& anchor)
    {
        std::vector<ui::MenuItem> m;
        m.push_back(ui::MenuItem::title(L"Saída de som"));
        for (auto& d : sys::outputs())
        {
            ui::MenuItem x;
            x.label = d.name.size() > 46 ? d.name.substr(0, 44) + L"…" : d.name;
            x.checked = d.isDefault;
            std::wstring id = d.id;
            x.action = [id] { sys::setOutput(id); };
            m.push_back(x);
        }
        m.push_back(ui::MenuItem::sep());
        ui::MenuItem s;
        s.label = L"Configurações de som…";
        s.glyph = L'\uE713';
        s.action = [] { apps::openPath(L"ms-settings:sound"); };
        m.push_back(s);
        RECT pr = panelRect();
        RECT a{ pr.left + (LONG)anchor.x, pr.top + (LONG)anchor.y, pr.left + (LONG)anchor.r(), pr.top + (LONG)anchor.b() };
        ui::showMenu(std::move(m), a, 2, false, 240);
    }

    void build(ui::Ui& ui) override
    {
        auto& th = ui.th;
        float W = (float)surface_.width();
        float pad = ui.px(kPad), gap = ui.px(kGap);
        Rect body{ pad, pad, W - 2 * pad, (float)surface_.height() - 2 * pad };
        float half = (body.w - gap) / 2;

        // ---- atalhos
        Rect row1 = body.cutTop(ui.px(kTile));
        body.cutTop(gap);
        Rect row2 = body.cutTop(ui.px(kTile));
        const sys::Network& net = sys::network();
        {
            Rect r{ row1.x, row1.y, half, row1.h };
            if (sys::wifiAvailable())
            {
                bool on = sys::wifiOn();
                std::wstring sub = !on ? L"Desativado" : (net.wifi && !net.name.empty() ? net.name : (net.connected ? L"Ativado" : L"Sem conexão"));
                if (shortcut(ui, r, ID("wifi"), L'\uE701', L"Wi‑Fi", sub, on)) sys::setWifi(!on);
                if (ui.rclick(r, ID("wifi"))) openSettings(L"ms-settings:network-wifi");
            }
            else
            {
                std::wstring sub = net.connected ? (net.internet ? L"Conectado" : L"Sem internet") : L"Desconectado";
                if (shortcut(ui, r, ID("net"), L'\uE839', net.name.empty() ? L"Rede" : net.name, sub, net.connected)) openSettings(L"ms-settings:network-status");
            }
        }
        {
            Rect r{ row1.x + half + gap, row1.y, half, row1.h };
            if (sys::bluetoothAvailable())
            {
                bool on = sys::bluetoothOn();
                if (shortcut(ui, r, ID("bt"), L'\uE702', L"Bluetooth", on ? L"Ativado" : L"Desativado", on)) sys::setBluetooth(!on);
                if (ui.rclick(r, ID("bt"))) openSettings(L"ms-settings:bluetooth");
            }
            else if (shortcut(ui, r, ID("bt"), L'\uE702', L"Bluetooth", L"Indisponível", false, true))
                openSettings(L"ms-settings:bluetooth");
        }
        {
            Rect r{ row2.x, row2.y, half, row2.h };
            bool dark = th.dark;
            if (shortcut(ui, r, ID("dark"), L'\uE708', L"Modo escuro", dark ? L"Ativado" : L"Desativado", dark))
            {
                if (cfg().theme == 0)
                    sys::setDarkMode(!dark);
                else
                {
                    cfg().theme = dark ? 2 : 1;
                    notifyConfigChanged();
                    gfx::refreshTheme();
                }
            }
        }
        {
            Rect r{ row2.x + half + gap, row2.y, half, row2.h };
            bool on = cfg().keepAwake;
            if (shortcut(ui, r, ID("awake"), L'\uEC32', L"Não dormir", on ? L"Tela sempre ligada" : L"Desativado", on))
            {
                cfg().keepAwake = !on;
                sys::applyKeepAwake(!on);
                saveConfigSoon();
                invalidate();
            }
        }

        // ---- som
        if (sys::audioAvailable())
        {
            body.cutTop(gap);
            Rect t = body.cutTop(ui.px(kSlider));
            ui.tile(t, 16);
            Rect in = t.inset(ui.px(12), ui.px(9));
            Rect head = in.cutTop(ui.px(18));
            ui.text(L"Som", head, 12, th.text2, gfx::Semibold);
            std::wstring out = sys::outputName();
            if (!out.empty())
            {
                float ow = std::min(ui.textW(out, 11.5f) + ui.px(22), head.w - ui.px(50));
                Rect o{ head.r() - ow, head.y - ui.px(2), ow, head.h + ui.px(4) };
                if (ui.click(o, ID("out"))) outputMenu(o);
                if (ui.p && hotId() == ID("out")) ui.round(o, ui.px(6), th.hover);
                ui.text(out, Rect{ o.x + ui.px(4), o.y, o.w - ui.px(20), o.h }, 11.5f, th.text2, gfx::Regular, 2);
                ui.icon(L'\uE70D', Rect{ o.r() - ui.px(16), o.y, ui.px(14), o.h }, 8, th.text3);
            }
            in.cutTop(ui.px(6));
            float v = sys::muted() ? 0.f : sys::volume();
            float vol = v;
            wchar_t g = (sys::muted() || vol < 0.005f) ? L'\uE74F' : (vol < 0.34f ? L'\uE993' : (vol < 0.67f ? L'\uE994' : L'\uE995'));
            if (ui.slider(Rect{ in.x, in.y, in.w, ui.px(24) }, ID("vol"), v, g)) sys::setVolume(v);
        }

        // ---- brilho
        if (sys::brightnessAvailable())
        {
            body.cutTop(gap);
            Rect t = body.cutTop(ui.px(kSlider));
            ui.tile(t, 16);
            Rect in = t.inset(ui.px(12), ui.px(9));
            ui.text(L"Tela", in.cutTop(ui.px(18)), 12, th.text2, gfx::Semibold);
            in.cutTop(ui.px(6));
            float b = sys::brightness();
            if (ui.slider(Rect{ in.x, in.y, in.w, ui.px(24) }, ID("bri"), b, L'\uE706')) sys::setBrightness(b);
        }

        // ---- mídia
        const sys::Media& media = sys::media();
        if (media.has)
        {
            body.cutTop(gap);
            Rect t = body.cutTop(ui.px(kMedia));
            ui.tile(t, 16);
            float k = ui.px(52);
            Rect art{ t.x + ui.px(12), t.cy() - k / 2, k, k };
            if (media.art)
                ui.imageRound(media.art.get(), art, ui.px(9));
            else
            {
                ui.round(art, ui.px(9), th.field);
                ui.icon(L'\uE8D6', art, 20, th.text3);
            }
            float bw = ui.px(30);
            float bx = t.r() - ui.px(10) - bw * 3 - ui.px(4);
            Rect text{ art.r() + ui.px(10), t.y, bx - art.r() - ui.px(16), t.h };
            ui.text(media.title, Rect{ text.x, t.cy() - ui.px(18), text.w, ui.px(19) }, 13, th.text, gfx::Semibold);
            ui.text(media.artist.empty() ? L"Em reprodução" : media.artist, Rect{ text.x, t.cy() + ui.px(1), text.w, ui.px(17) }, 12, th.text2);
            auto mediaButton = [&](int i, wchar_t g, uint32_t id, float size) {
                Rect b{ bx + i * (bw + ui.px(2)), t.cy() - bw / 2, bw, bw };
                bool clicked = ui.click(b, id);
                if (ui.p)
                {
                    if (hotId() == id) ui.circle(b.cx(), b.cy(), bw / 2, ui.held(id) ? th.press : th.hover);
                    ui.icon(g, b, size, th.text);
                }
                return clicked;
            };
            if (mediaButton(0, L'\uE892', ID("prev"), 12)) sys::mediaPrev();
            if (mediaButton(1, media.playing ? L'\uE769' : L'\uE768', ID("play"), 14)) sys::mediaPlayPause();
            if (mediaButton(2, L'\uE893', ID("next"), 12)) sys::mediaNext();
        }

        // ---- bateria
        sys::Battery bat = sys::battery();
        if (bat.present)
        {
            body.cutTop(gap);
            Rect t = body.cutTop(ui.px(kBattery));
            ui.tile(t, 16);
            if (ui.p) ui::drawBattery(*ui.p, Rect{ t.x + ui.px(14), t.cy() - ui.px(7), ui.px(28), ui.px(14) }, bat.percent / 100.f, bat.charging, th.text, bat.charging ? th.good : (bat.percent <= 20 ? th.danger : th.text));
            std::wstring label = util::format(L"Bateria  %d%%", bat.percent);
            std::wstring sub = bat.charging ? L"Carregando" : (bat.minutesLeft > 0 ? util::format(L"%dh %02dmin restantes", bat.minutesLeft / 60, bat.minutesLeft % 60) : (bat.saver ? L"Economia de energia" : L""));
            ui.text(label, Rect{ t.x + ui.px(52), t.y, t.w, t.h }, 13, th.text, gfx::Medium);
            if (!sub.empty()) ui.text(sub, Rect{ t.x, t.y, t.w - ui.px(14), t.h }, 12, th.text2, gfx::Regular, 2);
        }

        // ---- ações
        body.cutTop(gap);
        Rect actions = body.cutTop(ui.px(kActions));
        struct Action
        {
            wchar_t glyph;
            const wchar_t* label;
        };
        const Action list[4] = { { L'\uE722', L"Captura" }, { L'\uE713', L"Ajustes" }, { L'\uE72E', L"Bloquear" }, { L'\uE7E8', L"Energia" } };
        float aw = (actions.w - gap * 3) / 4;
        for (int i = 0; i < 4; ++i)
        {
            Rect r{ actions.x + i * (aw + gap), actions.y, aw, actions.h };
            uint32_t id = ID("act", i);
            bool clicked = ui.click(r, id);
            if (ui.p)
            {
                ui.round(r, ui.px(13), hotId() == id ? (ui.held(id) ? th.press : th.hover) : th.tile);
                ui.stroke(r, ui.px(13), th.tileStroke, 1);
                ui.icon(list[i].glyph, Rect{ r.x, r.y + ui.px(5), r.w, ui.px(20) }, 14, th.text);
                ui.text(list[i].label, Rect{ r.x, r.b() - ui.px(19), r.w, ui.px(15) }, 10.5f, th.text2, gfx::Regular, 1);
            }
            if (!clicked) continue;
            if (i == 0)
            {
                closeNoRestore();
                util::after(220, [] { apps::openPath(L"ms-screenclip:"); });
            }
            else if (i == 1)
                openSettings(L"ms-settings:");
            else if (i == 2)
            {
                closeNoRestore();
                sys::lock();
            }
            else
            {
                RECT pr = panelRect();
                RECT a{ pr.left + (LONG)r.x, pr.top + (LONG)r.y, pr.left + (LONG)r.r(), pr.top + (LONG)r.b() };
                bar::powerMenu(a, true);
            }
        }
    }

    void openSettings(const wchar_t* uri)
    {
        closeNoRestore();
        apps::openPath(uri);
    }
};

// ================================================================ calendário

int daysIn(int y, int m)
{
    static const int d[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
    return d[m - 1];
}

// 0 = domingo
int weekdayOf(int y, int m, int d)
{
    static const int t[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if (m < 3) y -= 1;
    return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
}

std::wstring capitalized(std::wstring s)
{
    if (!s.empty()) s[0] = (wchar_t)towupper(s[0]);
    return s;
}

class Calendar : public ui::Panel
{
public:
    void toggle(const RECT& anchor)
    {
        if (isOpen())
        {
            close();
            return;
        }
        style.material = gfx::Material::Panel;
        style.radius = 20;
        style.shadow = 40;
        style.shadowAlpha = 0.46f;
        SYSTEMTIME st;
        GetLocalTime(&st);
        year_ = st.wYear;
        month_ = st.wMonth;
        loadLocale();
        openAnchored(anchor, 2, false, 304, 372, 8);
    }

protected:
    void opened() override
    {
        timer_ = util::every(1000, [this] { repaint(); });
    }
    void closed() override { util::cancel(timer_); }

    void loadLocale()
    {
        DWORD first = 6;
        GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_IFIRSTDAYOFWEEK | LOCALE_RETURN_NUMBER, reinterpret_cast<LPWSTR>(&first), sizeof(first) / sizeof(wchar_t));
        firstDay_ = (int)((first + 1) % 7); // 0 = domingo
        for (int i = 0; i < 7; ++i)
        {
            // LOCALE_SABBREVDAYNAME1 é segunda-feira
            wchar_t buf[32]{};
            int day = (firstDay_ + i) % 7; // 0 = domingo
            LCTYPE type = LOCALE_SABBREVDAYNAME1 + ((day + 6) % 7);
            GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, type, buf, 32);
            std::wstring s = buf;
            s.erase(std::remove(s.begin(), s.end(), L'.'), s.end());
            if (s.size() > 3) s.resize(3);
            days_[i] = capitalized(s);
        }
    }

    void step(int delta)
    {
        month_ += delta;
        while (month_ < 1)
        {
            month_ += 12;
            --year_;
        }
        while (month_ > 12)
        {
            month_ -= 12;
            ++year_;
        }
        repaint();
    }

    bool onKey(UINT vk, bool, bool, bool) override
    {
        if (vk == VK_LEFT || vk == VK_PRIOR) return step(-1), true;
        if (vk == VK_RIGHT || vk == VK_NEXT) return step(1), true;
        return false;
    }

    void build(ui::Ui& ui) override
    {
        auto& th = ui.th;
        SYSTEMTIME now;
        GetLocalTime(&now);
        Rect body = Rect{ 0, 0, (float)surface_.width(), (float)surface_.height() }.inset(ui.px(18), ui.px(16));

        wchar_t buf[128]{};
        GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &now, cfg().clock24 ? L"HH:mm:ss" : L"h:mm:ss tt", buf, 128);
        ui.text(buf, body.cutTop(ui.px(40)), 31, th.text, gfx::Semibold, 0, 1, gfx::Font::Display);
        GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_LONGDATE, &now, nullptr, buf, 128, nullptr);
        ui.text(capitalized(buf), body.cutTop(ui.px(20)), 12.5f, th.text2);
        body.cutTop(ui.px(12));
        ui.fill(Rect{ body.x, body.y, body.w, 1 }, th.sep);
        body.cutTop(ui.px(10));

        // navegação
        Rect nav = body.cutTop(ui.px(28));
        SYSTEMTIME shown{};
        shown.wYear = (WORD)year_;
        shown.wMonth = (WORD)month_;
        shown.wDay = 1;
        GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &shown, L"MMMM yyyy", buf, 128, nullptr);
        ui.text(capitalized(buf), nav, 14, th.text, gfx::Semibold);
        float k = ui.px(26);
        auto navButton = [&](int slot, wchar_t g, uint32_t id) {
            Rect b{ nav.r() - k * (3 - slot) - ui.px(2) * (2 - slot), nav.cy() - k / 2, k, k };
            bool clicked = ui.click(b, id);
            if (ui.p)
            {
                if (hotId() == id) ui.circle(b.cx(), b.cy(), k / 2, ui.held(id) ? th.press : th.hover);
                if (g == L'•')
                    ui.circle(b.cx(), b.cy(), ui.px(2.5f), th.text2);
                else
                    ui.icon(g, b, 10, th.text2);
            }
            return clicked;
        };
        if (navButton(0, L'\uE76B', ID("prev"))) step(-1);
        if (navButton(1, L'•', ID("today")))
        {
            year_ = now.wYear;
            month_ = now.wMonth;
            repaint();
        }
        if (navButton(2, L'\uE76C', ID("next"))) step(1);
        if (!ui.p && ui.in.wheel != 0) step(ui.in.wheel > 0 ? -1 : 1);
        body.cutTop(ui.px(6));

        // grade
        float cw = body.w / 7;
        Rect head = body.cutTop(ui.px(22));
        for (int i = 0; i < 7; ++i) ui.text(days_[i], Rect{ head.x + cw * i, head.y, cw, head.h }, 11, th.text3, gfx::Semibold, 1);
        float ch = std::floor(body.h / 6);
        int first = weekdayOf(year_, month_, 1);
        int lead = (first - firstDay_ + 7) % 7;
        int count = daysIn(year_, month_);
        int prevM = month_ == 1 ? 12 : month_ - 1, prevY = month_ == 1 ? year_ - 1 : year_;
        int prevCount = daysIn(prevY, prevM);
        for (int cell = 0; cell < 42; ++cell)
        {
            int day = cell - lead + 1;
            bool inMonth = day >= 1 && day <= count;
            int shownDay = inMonth ? day : (day < 1 ? prevCount + day : day - count);
            Rect r{ body.x + cw * (cell % 7), body.y + ch * (cell / 7), cw, ch };
            bool today = inMonth && year_ == now.wYear && month_ == now.wMonth && day == now.wDay;
            if (today) ui.circle(r.cx(), r.cy(), std::min(cw, ch) / 2 - ui.px(3), th.accent);
            int dow = (firstDay_ + cell % 7) % 7;
            Color col = today ? th.onAccent : (!inMonth ? th.text3.fade(0.7f) : ((dow == 0 || dow == 6) ? th.text2 : th.text));
            ui.text(std::to_wstring(shownDay), r, 12.5f, col, today ? gfx::Semibold : gfx::Regular, 1);
        }
    }

    int year_ = 2026, month_ = 1, firstDay_ = 0;
    std::wstring days_[7];
    UINT_PTR timer_ = 0;
};

std::unique_ptr<ControlCenter> g_cc;
std::unique_ptr<Calendar> g_cal;
bool g_hooked = false;

} // namespace

void toggleControlCenter(const RECT& anchor)
{
    if (!g_cc)
    {
        g_cc = std::make_unique<ControlCenter>();
        g_cc->onClosed = [] { bar::invalidate(); };
    }
    if (!g_hooked)
    {
        g_hooked = true;
        sys::onChanged([](unsigned) {
            if (g_cc) g_cc->systemChanged();
        });
    }
    if (g_cal && g_cal->isOpen()) g_cal->closeNoRestore();
    g_cc->toggle(anchor);
}

bool controlCenterOpen() { return g_cc && g_cc->isOpen(); }

void toggleCalendar(const RECT& anchor)
{
    if (!g_cal)
    {
        g_cal = std::make_unique<Calendar>();
        g_cal->onClosed = [] { bar::invalidate(); };
    }
    if (g_cc && g_cc->isOpen()) g_cc->closeNoRestore();
    g_cal->toggle(anchor);
}

bool calendarOpen() { return g_cal && g_cal->isOpen(); }

void closeAll()
{
    if (g_cc && g_cc->isOpen()) g_cc->closeNoRestore();
    if (g_cal && g_cal->isOpen()) g_cal->closeNoRestore();
}

void shutdown()
{
    g_cc.reset();
    g_cal.reset();
}

} // namespace panels
