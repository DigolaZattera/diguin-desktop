#include "pch.h"
#include "prefs.h"
#include "report.h"
#include "app.h"
#include "apps.h"
#include "config.h"
#include "gfx.h"
#include "shell.h"
#include "ui.h"
#include "update.h"
#include "util.h"
#include <psapi.h>

namespace prefs {

using gfx::Color;
using ui::ID;
using ui::Rect;

namespace {

// ================================================================ janela comum

// Painel de vidro que se comporta como janela: pode ser arrastado pelo topo,
// aparece no Alt+Tab e tem o botão vermelho de fechar.
class AppWindow : public ui::Panel
{
protected:
    float dragDip_ = 46; // faixa superior que arrasta a janela

    void setupWindow()
    {
        style.material = gfx::Material::Panel;
        style.radius = 14;
        style.shadow = 36;
        style.shadowAlpha = 0.52f;
        style.dismissOnDeactivate = false;
        style.appWindow = true;
        style.topmost = false;
    }

    // botões no canto (fechar em vermelho; os outros dois só compõem o visual)
    void lights(ui::Ui& ui)
    {
        float d = ui.px(12), x = ui.px(16), y = ui.px(17);
        Rect all{ x - ui.px(4), y - ui.px(4), d * 3 + ui.px(8) * 2 + ui.px(8), d + ui.px(8) };
        Rect closeR{ x, y, d, d };
        if (ui.click(Rect{ closeR.x - ui.px(3), closeR.y - ui.px(3), d + ui.px(6), d + ui.px(6) }, ID("win-close"))) close();
        if (!ui.p) return;
        bool hover = ui.over(all);
        ui.circle(closeR.cx(), closeR.cy(), d / 2, gfx::hex(0xFF5F57));
        if (hover) ui.icon(L'\uE711', closeR, 6.5f, Color(0, 0, 0, 0.62f));
        Color off = ui.th.dark ? Color(1, 1, 1, 0.16f) : Color(0, 0, 0, 0.13f);
        ui.circle(closeR.cx() + d + ui.px(8), closeR.cy(), d / 2, off);
        ui.circle(closeR.cx() + (d + ui.px(8)) * 2, closeR.cy(), d / 2, off);
    }

    LRESULT onMessage(UINT msg, WPARAM wp, LPARAM lp) override
    {
        switch (msg)
        {
        case WM_NCHITTEST:
        {
            POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            ScreenToClient(hwnd, &pt);
            float x = (float)pt.x - margin_, y = (float)pt.y - margin_;
            if (x < 0 || y < 0 || x >= panelW_ || y >= panelH_) return HTCLIENT;
            if (y < px(dragDip_) && x > px(76)) return HTCAPTION;
            return HTCLIENT;
        }
        case WM_NCLBUTTONDBLCLK:
            return 0; // sem maximizar
        case WM_SYSCOMMAND:
            if ((wp & 0xFFF0) == SC_MAXIMIZE || (wp & 0xFFF0) == SC_SIZE) return 0;
            break;
        case WM_WINDOWPOSCHANGED:
        {
            // a janela foi arrastada: mantém as coordenadas do painel em dia
            auto* pos = reinterpret_cast<WINDOWPOS*>(lp);
            if (pos && !(pos->flags & SWP_NOMOVE) && open_)
            {
                panelX_ = (float)pos->x + margin_;
                panelY_ = (float)pos->y + margin_;
            }
            break;
        }
        }
        return ui::Panel::onMessage(msg, wp, lp);
    }
};

// ================================================================ formulário

// Cartões com linhas, no estilo dos Ajustes do macOS.
struct Form
{
    ui::Ui& ui;
    Rect body;
    Rect card{};
    int left = 0;
    static constexpr float kRow = 46;

    const gfx::Theme& th() const { return ui.th; }

    void title(const wchar_t* text)
    {
        Rect r = body.cutTop(ui.px(26));
        ui.text(text, Rect{ r.x + ui.px(4), r.y, r.w, r.h - ui.px(4) }, 11.5f, th().text2, gfx::Semibold, 0, 2);
    }

    void begin(int rows)
    {
        card = body.cutTop(ui.px(kRow) * rows);
        ui.tile(card, 12);
        body.cutTop(ui.px(18));
        left = rows;
    }

    Rect next()
    {
        Rect r = card.cutTop(ui.px(kRow));
        if (--left > 0) ui.fill(Rect{ r.x + ui.px(14), r.b() - 1, r.w - ui.px(28), 1 }, th().sep);
        return Rect{ r.x + ui.px(14), r.y, r.w - ui.px(28), r.h };
    }

    void label(const Rect& r, const std::wstring& name, const std::wstring& sub, float reserveDip)
    {
        float w = r.w - ui.px(reserveDip);
        if (sub.empty())
            ui.text(name, Rect{ r.x, r.y, w, r.h }, 13, th().text);
        else
        {
            ui.text(name, Rect{ r.x, r.cy() - ui.px(17), w, ui.px(18) }, 13, th().text);
            ui.text(sub, Rect{ r.x, r.cy() + ui.px(1), w, ui.px(16) }, 11.5f, th().text2);
        }
    }

    bool toggle(uint32_t id, const std::wstring& name, const std::wstring& sub, bool value)
    {
        Rect r = next();
        label(r, name, sub, 56);
        return ui.toggle(Rect{ r.r() - ui.px(40), r.cy() - ui.px(11), ui.px(40), ui.px(22) }, id, value);
    }

    int choice(uint32_t id, const std::wstring& name, const std::vector<std::wstring>& labels, int current, float widthDip)
    {
        Rect r = next();
        label(r, name, L"", widthDip + 12);
        return ui.segmented(Rect{ r.r() - ui.px(widthDip), r.cy() - ui.px(14), ui.px(widthDip), ui.px(28) }, id, labels, current);
    }

    bool slide(uint32_t id, const std::wstring& name, float& value, const std::wstring& shown)
    {
        Rect r = next();
        label(r, name, L"", 300);
        ui.text(shown, Rect{ r.r() - ui.px(292), r.y, ui.px(70), r.h }, 12, th().text2, gfx::Regular, 2);
        return ui.slider(Rect{ r.r() - ui.px(210), r.cy() - ui.px(10), ui.px(210), ui.px(20) }, id, value);
    }

    void note(const std::wstring& text)
    {
        float h = ui.textH(text, 12, body.w - ui.px(8));
        Rect r = body.cutTop(h + ui.px(14));
        ui.text(text, Rect{ r.x + ui.px(4), r.y, r.w - ui.px(8), h + ui.px(2) }, 12, th().text2, gfx::Regular, 0, 0, gfx::Font::Text, true);
    }
};

// ================================================================ preferências

struct PageInfo
{
    wchar_t glyph;
    const wchar_t* name;
};
const PageInfo kPages[6] = {
    { L'\uE713', L"Geral" }, { L'\uE790', L"Aparência" }, { L'\uE700', L"Barra de menus" }, { L'\uE71D', L"Dock" }, { L'\uE721', L"Spotlight" }, { L'\uE946', L"Sobre" },
};

class Prefs : public AppWindow
{
public:
    static constexpr float kW = 800, kH = 580, kSide = 200;

    void show(int page)
    {
        page_ = std::clamp(page, 0, 5);
        if (!oldBusy_) old_ = shell::oldDiguinPresent();
        oldError_.clear();
        previous_ = shell::runningInstalled() ? shell::previousVersion() : L"";
        autostart_ = autostartEnabled();
        if (isOpen())
        {
            ui::forceForeground(hwnd);
            invalidate();
            return;
        }
        sampleUsage();
        setupWindow();
        openCentered(app::cursorMonitor(), kW, kH, 0.42f);
    }

protected:
    void opened() override
    {
        sampleUsage();
        timer_ = util::every(2000, [this] {
            sampleUsage();
            if (page_ != 5) return;
            invalidate();
        });
    }
    void closed() override
    {
        util::cancel(timer_);
        saveConfigSoon();
    }

    void sampleUsage()
    {
        PROCESS_MEMORY_COUNTERS_EX2 mem{};
        mem.cb = sizeof(mem);
        if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem), sizeof(mem)) && mem.PrivateWorkingSetSize)
            memMb_ = (float)mem.PrivateWorkingSetSize / (1024.f * 1024.f);
        else
        {
            PROCESS_MEMORY_COUNTERS basic{};
            basic.cb = sizeof(basic);
            if (GetProcessMemoryInfo(GetCurrentProcess(), &basic, sizeof(basic))) memMb_ = (float)basic.WorkingSetSize / (1024.f * 1024.f);
        }
        FILETIME create, exit, kernel, user;
        if (GetProcessTimes(GetCurrentProcess(), &create, &exit, &kernel, &user))
        {
            auto ticks = [](const FILETIME& f) { return ((unsigned long long)f.dwHighDateTime << 32) | f.dwLowDateTime; };
            unsigned long long cpu = ticks(kernel) + ticks(user);
            double now = util::now();
            if (lastSample_ > 0 && now > lastSample_)
            {
                SYSTEM_INFO si;
                GetSystemInfo(&si);
                cpuPct_ = (float)((double)(cpu - lastCpu_) / 1e7 / (now - lastSample_) / std::max<DWORD>(1, si.dwNumberOfProcessors) * 100.0);
            }
            lastCpu_ = cpu;
            lastSample_ = now;
        }
    }

    void changed(bool appearance = false)
    {
        if (appearance) gfx::refreshTheme();
        notifyConfigChanged();
        invalidate();
    }

    bool onKey(UINT vk, bool ctrl, bool, bool) override
    {
        if (vk == VK_DOWN || (vk == VK_TAB && !ctrl))
        {
            page_ = (page_ + 1) % 6;
            invalidate();
            return true;
        }
        if (vk == VK_UP)
        {
            page_ = (page_ + 5) % 6;
            invalidate();
            return true;
        }
        return false;
    }

    void build(ui::Ui& ui) override
    {
        auto& th = ui.th;
        float W = (float)surface_.width(), H = (float)surface_.height();

        // ---- barra lateral
        Rect side{ 0, 0, ui.px(kSide), H };
        ui.fill(side, th.dark ? Color(0, 0, 0, 0.18f) : Color(1, 1, 1, 0.30f));
        ui.fill(Rect{ side.r() - 1, 0, 1, H }, th.sep);
        lights(ui);
        float y = ui.px(58);
        for (int i = 0; i < 6; ++i)
        {
            Rect r{ ui.px(10), y, side.w - ui.px(20), ui.px(34) };
            y += ui.px(38);
            bool on = page_ == i;
            if (ui.row(r, ID("page", i), on, 8) && !on)
            {
                page_ = i;
                invalidate();
            }
            Color fg = on ? Color(1, 1, 1, 1) : th.text;
            ui.icon(kPages[i].glyph, Rect{ r.x + ui.px(8), r.y, ui.px(24), r.h }, 14, on ? fg : th.text2);
            ui.text(kPages[i].name, Rect{ r.x + ui.px(40), r.y, r.w - ui.px(46), r.h }, 13, fg, on ? gfx::Semibold : gfx::Regular);
        }
        ui.text(L"Diguin Desktop " + update::current(), Rect{ ui.px(18), H - ui.px(36), side.w - ui.px(30), ui.px(20) }, 11, th.text3);

        // ---- conteúdo
        Rect content{ side.r(), 0, W - side.w, H };
        Rect head = content.cutTop(ui.px(56));
        ui.text(kPages[page_].name, Rect{ head.x + ui.px(28), head.y + ui.px(6), head.w - ui.px(56), head.h - ui.px(6) }, 20, th.text, gfx::Semibold, 0, 1, gfx::Font::Display);
        Rect view{ content.x, content.y, content.w, content.h - ui.px(10) };
        float sy = ui.scroll(view, ID("scroll", page_), contentH_[page_], scroll_[page_]);
        ui.pushClip(view);
        Form f{ ui, Rect{ view.x + ui.px(28), view.y - sy + ui.px(2), view.w - ui.px(56), 100000.f } };
        float top = f.body.y;
        switch (page_)
        {
        case 0: general(f); break;
        case 1: appearance(f); break;
        case 2: barPage(f); break;
        case 3: dockPage(f); break;
        case 4: spotlightPage(f); break;
        default: about(f); break;
        }
        contentH_[page_] = (f.body.y - top) + ui.px(14);
        ui.popClip();
    }

    // ---------------------------------------------------------------- páginas

    void general(Form& f)
    {
        auto& c = cfg();
        f.title(L"Sistema");
        f.begin(3);
        if (f.toggle(ID("autostart"), L"Iniciar junto com o Windows", L"", autostart_))
        {
            setAutostart(!autostart_);
            autostart_ = autostartEnabled();
            invalidate();
        }
        if (f.toggle(ID("taskbar"), L"Ocultar a barra de tarefas do Windows", L"Ela volta sozinha quando o Diguin é encerrado.", c.hideTaskbar))
        {
            c.hideTaskbar = !c.hideTaskbar;
            changed();
        }
        if (f.toggle(ID("tray"), L"Ícones da bandeja na barra", L"Mostra os ícones de notificação dos apps ao lado do relógio.", c.trayHost))
        {
            c.trayHost = !c.trayHost;
            changed();
        }
        f.title(L"Atalhos");
        f.begin(3);
        if (f.toggle(ID("winkey"), L"Tecla Windows abre o Spotlight", shell::winKeyOk() ? L"Segure a tecla um instante para abrir o menu Iniciar." : L"Não foi possível observar a tecla neste momento.", c.winKeySpotlight))
        {
            c.winKeySpotlight = !c.winKeySpotlight;
            changed();
        }
        if (f.toggle(ID("altspace"), L"Alt + Espaço abre o Spotlight", shell::altSpaceOk() ? L"" : L"Outro programa está usando este atalho, então ele fica com o outro programa.", c.altSpaceSpotlight))
        {
            c.altSpaceSpotlight = !c.altSpaceSpotlight;
            changed();
        }
        if (f.toggle(ID("corner"), L"Canto ativo", L"Encostar o mouse no canto superior esquerdo abre a Visão de Tarefas.", c.hotCorner))
        {
            c.hotCorner = !c.hotCorner;
            changed();
        }
    }

    void appearance(Form& f)
    {
        auto& c = cfg();
        auto& ui = f.ui;
        f.title(L"Tema");
        f.begin(2);
        int theme = f.choice(ID("theme"), L"Aparência", { L"Automática", L"Escura", L"Clara" }, c.theme, 270);
        if (theme != c.theme)
        {
            c.theme = theme;
            changed(true);
        }
        {
            Rect r = f.next();
            f.label(r, L"Cor de destaque", L"", 280);
            auto& palette = accentPalette();
            float d = ui.px(22), gap = ui.px(8);
            float x = r.r() - (d + gap) * palette.size() + gap;
            for (int i = 0; i < (int)palette.size(); ++i)
            {
                Rect dot{ x + i * (d + gap), r.cy() - d / 2, d, d };
                if (ui.click(dot, ID("accent", i)) && c.accent != i)
                {
                    c.accent = i;
                    changed(true);
                }
                if (!ui.p) continue;
                Color col = gfx::hex(palette[i].rgb);
                ui.circle(dot.cx(), dot.cy(), d / 2, col);
                if (c.accent == i)
                {
                    ui.circle(dot.cx(), dot.cy(), d / 2 - ui.px(6), Color(1, 1, 1, 0.95f));
                    if (ui.p) ui.p->strokeCircle(dot.cx(), dot.cy(), d / 2 + ui.px(2.5f), col.alpha(0.55f), ui.px(1.5f));
                }
            }
        }
        f.title(L"Ponteiro do mouse");
        f.begin(1);
        if (f.toggle(ID("cursors"), L"Cursores do Diguin", L"Seguem a cor de destaque. Desligado, voltam os que você usava antes.", c.cursors))
        {
            c.cursors = !c.cursors;
            changed();
        }
        f.title(L"Vidro e movimento");
        f.begin(4);
        float t = (c.glass - 0.4f) / 1.2f;
        if (f.slide(ID("glass"), L"Opacidade do vidro", t, t < 0.3f ? L"Mais leve" : (t > 0.7f ? L"Mais denso" : L"Padrão")))
        {
            c.glass = 0.4f + std::clamp(t, 0.f, 1.f) * 1.2f;
            changed(true);
        }
        if (f.toggle(ID("notransp"), L"Reduzir transparência", L"Troca o vidro por um fundo sólido. Bom para computadores mais antigos.", c.reduceTransparency))
        {
            c.reduceTransparency = !c.reduceTransparency;
            changed(true);
        }
        if (f.toggle(ID("winmotion"), L"Animar as janelas dos apps", L"Abre saindo do ícone, minimiza para ele e fecha sumindo no meio.", c.windowMotion && !c.reduceMotion) && !c.reduceMotion)
        {
            c.windowMotion = !c.windowMotion;
            changed();
        }
        if (f.toggle(ID("nomotion"), L"Reduzir movimento", L"Desliga as animações de abertura, ampliação e deslize.", c.reduceMotion))
        {
            c.reduceMotion = !c.reduceMotion;
            changed(true);
        }
    }

    void barPage(Form& f)
    {
        auto& c = cfg();
        f.begin(3);
        if (f.toggle(ID("bar-on"), L"Mostrar a barra de menus", L"", c.barEnabled))
        {
            c.barEnabled = !c.barEnabled;
            changed();
        }
        if (f.toggle(ID("bar-all"), L"Em todos os monitores", L"", c.barAllMonitors))
        {
            c.barAllMonitors = !c.barAllMonitors;
            changed();
        }
        int current = c.barHeight <= 27 ? 0 : (c.barHeight <= 31 ? 1 : 2);
        int h = f.choice(ID("bar-h"), L"Altura", { L"Compacta", L"Normal", L"Alta" }, current, 270);
        if (h != current)
        {
            c.barHeight = h == 0 ? 26 : (h == 1 ? 30 : 34);
            changed();
        }
        f.title(L"Mostrar na barra");
        f.begin(6);
        auto flag = [&](uint32_t id, const wchar_t* name, const wchar_t* sub, bool Config::* field) {
            if (f.toggle(id, name, sub, c.*field))
            {
                c.*field = !(c.*field);
                changed();
            }
        };
        flag(ID("b-title"), L"Título da janela em foco", L"", &Config::barShowTitle);
        flag(ID("b-stats"), L"Uso de CPU e memória", L"Clique no indicador para abrir o Gerenciador de Tarefas.", &Config::barShowStats);
        flag(ID("b-media"), L"Mídia em reprodução", L"Clique pausa; botão direito pula a faixa.", &Config::barShowMedia);
        flag(ID("b-date"), L"Data ao lado do relógio", L"", &Config::barShowDate);
        flag(ID("b-sec"), L"Segundos no relógio", L"", &Config::barShowSeconds);
        flag(ID("b-24"), L"Relógio de 24 horas", L"", &Config::clock24);
    }

    void dockPage(Form& f)
    {
        auto& c = cfg();
        f.begin(4);
        if (f.toggle(ID("dock-on"), L"Mostrar o Dock", L"", c.dockEnabled))
        {
            c.dockEnabled = !c.dockEnabled;
            changed();
        }
        float size = (float)(c.dockIcon - 32) / 40.f;
        if (f.slide(ID("dock-size"), L"Tamanho dos ícones", size, util::format(L"%d px", c.dockIcon)))
        {
            int px = 32 + (int)std::round(std::clamp(size, 0.f, 1.f) * 20.f) * 2;
            if (px != c.dockIcon)
            {
                c.dockIcon = px;
                changed();
            }
        }
        float mag = c.dockMagnify - 1.0f;
        std::wstring magText = c.dockMagnify < 1.04f ? L"Desligada" : util::replaceAll(util::format(L"%.1f×", c.dockMagnify), L".", L",");
        if (f.slide(ID("dock-mag"), L"Ampliação ao passar o mouse", mag, magText))
        {
            float v = 1.0f + std::round(std::clamp(mag, 0.f, 1.f) * 10.f) / 10.f;
            if (std::fabs(v - c.dockMagnify) > 0.01f)
            {
                c.dockMagnify = v;
                changed();
            }
        }
        int hide = f.choice(ID("dock-hide"), L"Ocultar o Dock", { L"Nunca", L"Inteligente", L"Sempre" }, c.dockHide, 270);
        if (hide != c.dockHide)
        {
            c.dockHide = hide;
            changed();
        }
        f.title(L"Itens");
        f.begin(4);
        auto flag = [&](uint32_t id, const wchar_t* name, const wchar_t* sub, bool Config::* field) {
            if (f.toggle(id, name, sub, c.*field))
            {
                c.*field = !(c.*field);
                changed();
            }
        };
        flag(ID("d-pad"), L"Launchpad", L"", &Config::dockShowLaunchpad);
        flag(ID("d-open"), L"Apps abertos que não estão fixados", L"", &Config::dockShowRecents);
        flag(ID("d-trash"), L"Lixeira", L"", &Config::dockShowTrash);
        flag(ID("d-all"), L"Em todos os monitores", L"", &Config::dockAllMonitors);
        f.note(L"Arraste os ícones para reordenar. Clique com o botão direito em um app para fixar, soltar ou ver as janelas abertas. “Inteligente” esconde o Dock só quando uma janela precisa do espaço.");
    }

    void spotlightPage(Form& f)
    {
        auto& c = cfg();
        f.begin(2);
        if (f.toggle(ID("s-files"), L"Buscar arquivos e pastas", L"Usa o índice de pesquisa do próprio Windows, sem custo extra.", c.spotFiles))
        {
            c.spotFiles = !c.spotFiles;
            changed();
        }
        int engine = f.choice(ID("s-web"), L"Buscador da web", { L"Google", L"Bing", L"DuckDuckGo" }, c.webEngine, 300);
        if (engine != c.webEngine)
        {
            c.webEngine = engine;
            changed();
        }
        f.title(L"Dicas");
        f.note(L"•  Alt + Espaço (ou um toque na tecla Windows) abre o Spotlight de qualquer lugar.");
        f.note(L"•  Digite uma conta, como 128*4+10 ou raiz(81), e pressione Enter para copiar o resultado.");
        f.note(L"•  Ctrl + Enter mostra o item selecionado no Explorador de Arquivos.");
        f.note(L"•  Comandos como “bloquear”, “modo escuro”, “captura”, “reiniciar” e “lixeira” funcionam direto.");
        f.note(L"•  Um endereço como youtube.com abre no navegador; qualquer outro texto vira uma pesquisa na web.");
    }

    void about(Form& f)
    {
        auto& ui = f.ui;
        auto& th = ui.th;
        Rect hero = f.body.cutTop(ui.px(92));
        if (ui.p) ui::drawLogo(*ui.p, Rect{ hero.x + ui.px(4), hero.y + ui.px(6), ui.px(64), ui.px(64) }, th.text, th.accent);
        ui.text(L"Diguin Desktop 2", Rect{ hero.x + ui.px(84), hero.y + ui.px(8), hero.w - ui.px(90), ui.px(32) }, 22, th.text, gfx::Semibold, 0, 1, gfx::Font::Display);
        ui.text(L"Versão " + update::current() + L"  ·  barra, Dock, Spotlight e Launchpad em vidro", Rect{ hero.x + ui.px(84), hero.y + ui.px(40), hero.w - ui.px(90), ui.px(20) }, 12.5f, th.text2);

        f.title(L"Atualizações");
        f.begin(previous_.empty() ? 2 : 3);
        {
            using S = update::State;
            S s = update::state();
            std::wstring name, sub, action;
            switch (s)
            {
            case S::Checking: name = L"Procurando versões novas…"; break;
            case S::Current: name = L"O Diguin está atualizado"; action = L"Procurar de novo"; break;
            case S::Available:
                name = L"Versão " + update::latest() + L" disponível";
                sub = util::split(update::notes(), L'\n').empty() ? L"" : util::split(update::notes(), L'\n').front();
                action = L"Atualizar…";
                break;
            case S::Downloading: name = L"Baixando a versão " + update::latest() + L"…"; sub = util::format(L"%d%%", update::percent()); break;
            case S::Installing: name = L"Instalando a versão " + update::latest() + L"…"; sub = L"O Diguin fecha e reabre sozinho."; break;
            case S::Failed: name = L"Não deu para atualizar"; sub = update::error(); action = L"Tentar de novo"; break;
            default: name = L"Versão " + update::current(); action = L"Procurar agora"; break;
            }
            Rect r = f.next();
            f.label(r, name, sub, action.empty() ? 0.f : 150.f);
            if (!action.empty() && ui.button(Rect{ r.r() - ui.px(132), r.cy() - ui.px(14), ui.px(132), ui.px(28) }, ID("a-update"), action, s == S::Available ? 1 : 0))
            {
                if (s == S::Available)
                    update::ask();
                else
                    update::check(true);
            }
        }
        if (f.toggle(ID("a-autoupdate"), L"Procurar atualizações sozinho", L"Só avisa. Nada é instalado sem você clicar.", cfg().updateCheck))
        {
            cfg().updateCheck = !cfg().updateCheck;
            changed();
        }
        if (!previous_.empty())
        {
            Rect r = f.next();
            f.label(r, L"Voltar para a versão " + previous_, L"Se algo parou de funcionar depois de atualizar.", 150);
            if (ui.button(Rect{ r.r() - ui.px(132), r.cy() - ui.px(14), ui.px(132), ui.px(28) }, ID("a-back"), L"Voltar…", 0))
                ui::confirm(L"Voltar para a versão " + previous_ + L"?", L"O Diguin fecha e reabre em alguns segundos. Suas preferências continuam.", L"Voltar", false, [] {
                    cfg().updateSeen = update::current(); // não avisa de novo sobre a versão de que a pessoa saiu
                    saveConfigNow();
                    shell::goBack();
                });
        }

        f.title(L"Consumo agora");
        f.begin(1);
        {
            Rect r = f.next();
            std::wstring cpu = util::replaceAll(util::format(L"%.1f %%", std::max(0.f, cpuPct_)), L".", L",");
            f.label(r, util::format(L"Memória: %.0f MB", memMb_), L"Desenhado pela placa de vídeo. Parado, não usa processador.", 110);
            ui.text(L"CPU: " + cpu, Rect{ r.r() - ui.px(150), r.y, ui.px(150), r.h }, 13, th.text, gfx::Medium, 2);
        }

        Rect buttons = f.body.cutTop(ui.px(34));
        f.body.cutTop(ui.px(18));
        float bw = (buttons.w - ui.px(20)) / 3;
        if (ui.button(Rect{ buttons.x, buttons.y, bw, buttons.h }, ID("a-data"), L"Abrir pasta de dados", 0)) apps::openPath(util::dataDir());
        if (ui.button(Rect{ buttons.x + bw + ui.px(10), buttons.y, bw, buttons.h }, ID("a-restart"), L"Reiniciar o Diguin", 0)) shell::relaunch();
        if (ui.button(Rect{ buttons.x + 2 * (bw + ui.px(10)), buttons.y, bw, buttons.h }, ID("a-quit"), L"Encerrar o Diguin", 0))
            ui::confirm(L"Encerrar o Diguin Desktop?", L"A barra de tarefas do Windows volta ao normal.", L"Encerrar", false, [] { app::quit(); });

        auto side = [&](const Rect& r, uint32_t id, const wchar_t* text) { return ui.button(Rect{ r.r() - ui.px(132), r.cy() - ui.px(14), ui.px(132), ui.px(28) }, id, text, 0); };

        f.title(L"Ajuda");
        f.begin(1);
        {
            Rect r = f.next();
            f.label(r, L"Relatar um problema", L"Cria um arquivo com o que ajuda a descobrir o defeito.", 150);
            if (side(r, ID("a-report"), L"Criar arquivo…")) report::ask();
        }

        if (old_)
        {
            bool saved = shell::oldAutostartSaved();
            f.title(L"Diguin Desktop antigo");
            f.begin(saved ? 2 : 1);
            Rect r = f.next();
            f.label(r, L"Remover do computador", oldError_.empty() ? L"O programa vai para a Lixeira. Seu papel de parede fica." : oldError_, 150);
            if (side(r, ID("a-old-remove"), oldBusy_ ? L"Removendo…" : L"Remover…") && !oldBusy_)
                ui::confirm(L"Remover o Diguin Desktop antigo?", L"Ele fecha, para de abrir com o Windows e o programa vai para a Lixeira.\n\nEste Diguin e o seu papel de parede não mudam.", L"Remover", false, [this] {
                    oldBusy_ = true;
                    oldError_.clear();
                    invalidate();
                    shell::removeOldDiguin([this](const std::wstring& error) { // a janela vive até o app sair
                        oldBusy_ = false;
                        oldError_ = error;
                        old_ = shell::oldDiguinPresent();
                        invalidate();
                    });
                });
            if (saved)
            {
                Rect b = f.next();
                f.label(b, L"Voltar a abrir com o Windows", L"Ele está desativado na inicialização.", 150);
                if (side(b, ID("a-old"), L"Reativar"))
                {
                    shell::restoreOldAutostart();
                    invalidate();
                }
            }
        }

        f.title(L"Remover");
        f.begin(1);
        {
            Rect r = f.next();
            f.label(r, L"Desinstalar o Diguin Desktop 2", L"Devolve a barra do Windows e apaga os arquivos do app.", 150);
            if (ui.button(Rect{ r.r() - ui.px(132), r.cy() - ui.px(14), ui.px(132), ui.px(28) }, ID("a-remove"), L"Desinstalar…", 0))
            {
                if (shell::runningInstalled())
                    shell::launchDetached(util::exePath(), L"--uninstall");
                else
                    ui::confirm(L"Esta cópia não está instalada", L"O Diguin está rodando direto da pasta onde foi aberto. Para parar de usar, basta encerrar.", L"Entendi", false, [] {});
            }
        }
    }

    int page_ = 0;
    bool autostart_ = false;
    bool old_ = false, oldBusy_ = false; // Diguin antigo neste computador
    std::wstring oldError_;
    std::wstring previous_; // versão para a qual dá para voltar
    float scroll_[6]{};
    float contentH_[6]{};
    float memMb_ = 0, cpuPct_ = 0;
    unsigned long long lastCpu_ = 0;
    double lastSample_ = 0;
    UINT_PTR timer_ = 0;
};

// ================================================================ boas-vindas

// Monitor para uma janela que aparece sozinha: o do ponteiro, a não ser que ali haja
// um app em tela cheia (vídeo, jogo, apresentação) e exista outro monitor livre.
HMONITOR calmMonitor()
{
    auto busy = [](HMONITOR m) {
        MONITORINFO mi{ sizeof(mi) };
        if (!GetMonitorInfoW(m, &mi)) return false;
        if (mi.dwFlags & MONITORINFOF_PRIMARY)
        {
            QUERY_USER_NOTIFICATION_STATE state{};
            if (SUCCEEDED(SHQueryUserNotificationState(&state)) && (state == QUNS_BUSY || state == QUNS_RUNNING_D3D_FULL_SCREEN || state == QUNS_PRESENTATION_MODE)) return true;
        }
        HWND fg = GetForegroundWindow();
        if (!fg || MonitorFromWindow(fg, MONITOR_DEFAULTTONULL) != m) return false;
        wchar_t cls[64]{};
        GetClassNameW(fg, cls, 64);
        if (!wcscmp(cls, L"Progman") || !wcscmp(cls, L"WorkerW")) return false;
        RECT r;
        return GetWindowRect(fg, &r) && r.left <= mi.rcMonitor.left && r.top <= mi.rcMonitor.top && r.right >= mi.rcMonitor.right && r.bottom >= mi.rcMonitor.bottom;
    };
    HMONITOR mon = app::cursorMonitor();
    if (!busy(mon)) return mon;
    for (HMONITOR m : app::monitors())
        if (m != mon && !busy(m)) return m;
    return mon;
}

class Welcome : public AppWindow
{
public:
    static constexpr float kW = 600;
    std::function<void(const WelcomeChoice*)> done;
    bool quiet = false; // não tomar o foco ao aparecer

    void bringToFront()
    {
        if (isOpen() && hwnd) ui::forceForeground(hwnd);
    }

    void show()
    {
        old_ = shell::oldDiguinRunning() || shell::oldAutostartPresent();
        busy_ = false;
        status_.clear();
        error_ = false;
        finished_ = false;
        setupWindow();
        style.radius = 18;
        // No modo quieto ela se comporta como uma janela comum: não toma o foco e vai para
        // trás quando a pessoa clica em outra coisa (não fica por cima de um jogo).
        style.topmost = !quiet;
        style.quietOpen = quiet;
        dragDip_ = 60;
        openCentered(calmMonitor(), kW, old_ ? 666.f : 620.f, 0.42f);
    }

    void status(const std::wstring& text, bool error)
    {
        status_ = text;
        error_ = error;
        busy_ = !error && !text.empty();
        if (error) finished_ = false;
        invalidate();
    }

protected:
    void closed() override
    {
        if (!finished_ && done)
        {
            auto fn = done;
            util::post([fn] { fn(nullptr); });
        }
    }

    void feature(ui::Ui& ui, Rect& body, wchar_t glyph, const wchar_t* name, const wchar_t* text)
    {
        auto& th = ui.th;
        Rect r = body.cutTop(ui.px(52));
        float k = ui.px(36);
        Rect ic{ r.x, r.y + ui.px(4), k, k };
        ui.round(ic, ui.px(10), th.accent.alpha(th.dark ? 0.22f : 0.16f));
        ui.icon(glyph, ic, 16, th.accent);
        ui.text(name, Rect{ ic.r() + ui.px(14), r.y + ui.px(3), r.w - k - ui.px(14), ui.px(19) }, 13.5f, th.text, gfx::Semibold);
        ui.text(text, Rect{ ic.r() + ui.px(14), r.y + ui.px(22), r.w - k - ui.px(14), ui.px(18) }, 12.5f, th.text2);
    }

    void build(ui::Ui& ui) override
    {
        auto& th = ui.th;
        float W = (float)surface_.width(), H = (float)surface_.height();
        lights(ui);
        Rect body{ ui.px(44), ui.px(44), W - ui.px(88), H - ui.px(44) - ui.px(30) };

        Rect hero = body.cutTop(ui.px(118));
        float logo = ui.px(60);
        if (ui.p) ui::drawLogo(*ui.p, Rect{ hero.cx() - logo / 2, hero.y, logo, logo }, th.text, th.accent);
        ui.text(L"Diguin Desktop 2", Rect{ hero.x, hero.y + logo + ui.px(8), hero.w, ui.px(34) }, 25, th.text, gfx::Semibold, 1, 1, gfx::Font::Display);
        ui.text(L"Seu Windows mais simples, bonito e leve.", Rect{ hero.x, hero.y + logo + ui.px(40), hero.w, ui.px(20) }, 13.5f, th.text2, gfx::Regular, 1);
        body.cutTop(ui.px(14));

        feature(ui, body, L'\uE700', L"Barra de menus", L"Relógio, som, rede, mídia e os ícones da bandeja sempre à mão.");
        feature(ui, body, L'\uE71D', L"Dock e Launchpad", L"Apps fixados e abertos, com ampliação e ocultação inteligente.");
        feature(ui, body, L'\uE721', L"Spotlight", L"Alt + Espaço busca apps, arquivos, contas e comandos.");
        body.cutTop(ui.px(10));

        Form f{ ui, body };
        f.begin(old_ ? 4 : 3);
        if (f.toggle(ID("w-auto"), L"Iniciar junto com o Windows", L"", choice_.autostart) && !busy_)
        {
            choice_.autostart = !choice_.autostart;
            invalidate();
        }
        if (f.toggle(ID("w-bar"), L"Ocultar a barra de tarefas do Windows", L"Ela volta sozinha quando o Diguin é encerrado.", choice_.hideTaskbar) && !busy_)
        {
            choice_.hideTaskbar = !choice_.hideTaskbar;
            invalidate();
        }
        if (f.toggle(ID("w-cur"), L"Usar os cursores do Diguin", L"", choice_.cursors) && !busy_)
        {
            choice_.cursors = !choice_.cursors;
            invalidate();
        }
        if (old_ && f.toggle(ID("w-old"), L"Substituir o Diguin Desktop antigo", L"Fecha o antigo e tira ele da inicialização. Depois dá para remover.", choice_.replaceOld) && !busy_)
        {
            choice_.replaceOld = !choice_.replaceOld;
            invalidate();
        }
        body = f.body;

        Rect buttons{ body.x, H - ui.px(30) - ui.px(38), body.w, ui.px(38) };
        Rect note{ body.x, buttons.y - ui.px(34), body.w, ui.px(26) };
        if (!status_.empty())
            ui.text(status_, note, 12.5f, error_ ? th.danger : th.text2, gfx::Medium, 1, 1, gfx::Font::Text, true);
        else
            ui.text(L"Instala só para o seu usuário, sem serviços nem drivers. Para remover: Preferências › Sobre.", note, 11.5f, th.text3, gfx::Regular, 1);

        float bw = (buttons.w - ui.px(12)) / 2;
        if (ui.button(Rect{ buttons.x, buttons.y, bw, buttons.h }, ID("w-no"), L"Agora não", 0) && !busy_) close();
        if (ui.button(Rect{ buttons.x + bw + ui.px(12), buttons.y, bw, buttons.h }, ID("w-go"), busy_ ? L"Preparando…" : L"Começar", 1) && !busy_)
        {
            busy_ = true;
            finished_ = true;
            status_ = L"Preparando tudo…";
            error_ = false;
            invalidate();
            if (done)
            {
                auto fn = done;
                WelcomeChoice copy = choice_;
                if (!old_) copy.replaceOld = false;
                util::post([fn, copy] { fn(&copy); });
            }
        }
    }

    bool onKey(UINT vk, bool, bool, bool) override
    {
        if (vk == VK_ESCAPE) return busy_; // durante a preparação, Esc não fecha
        return false;
    }

    WelcomeChoice choice_;
    bool old_ = false;
    bool busy_ = false;
    bool finished_ = false;
    bool error_ = false;
    std::wstring status_;
};

std::unique_ptr<Prefs> g_prefs;
std::unique_ptr<Welcome> g_welcome;

} // namespace

void open(int page)
{
    if (!g_prefs)
    {
        g_prefs = std::make_unique<Prefs>();
        update::onChanged([] {
            if (isOpen()) g_prefs->invalidate();
        });
    }
    app::closeTransientPanels();
    g_prefs->show(page);
}

void close()
{
    if (g_prefs && g_prefs->isOpen()) g_prefs->close();
}

bool isOpen() { return g_prefs && g_prefs->isOpen(); }

void showWelcome(std::function<void(const WelcomeChoice*)> done, bool quiet)
{
    if (!g_welcome) g_welcome = std::make_unique<Welcome>();
    g_welcome->done = std::move(done);
    g_welcome->quiet = quiet;
    if (!g_welcome->isOpen()) g_welcome->show();
}

void focusWelcome()
{
    if (g_welcome) g_welcome->bringToFront();
}

void welcomeStatus(const std::wstring& text, bool error)
{
    if (g_welcome) g_welcome->status(text, error);
}

void closeWelcome()
{
    if (g_welcome && g_welcome->isOpen())
    {
        g_welcome->done = nullptr;
        g_welcome->close();
    }
}

bool welcomeOpen() { return g_welcome && g_welcome->isOpen(); }

void shutdown()
{
    g_prefs.reset();
    g_welcome.reset();
}

} // namespace prefs
