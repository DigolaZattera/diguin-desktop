#include "pch.h"
#include "launchpad.h"
#include "app.h"
#include "apps.h"
#include "config.h"
#include "dock.h"
#include "gfx.h"
#include "ui.h"
#include "util.h"

namespace launchpad {

using gfx::Color;
using ui::ID;
using ui::Rect;

namespace {

void releaseSoon();

class Launchpad : public ui::Panel
{
public:
    void show()
    {
        style.material = gfx::Material::Scrim;
        style.radius = 0;
        style.shadow = 0;
        style.openScale = 1.07f;
        POINT pt;
        GetCursorPos(&pt);
        HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
        auto allowed = app::monitors();
        if (!allowed.empty() && std::find(allowed.begin(), allowed.end(), mon) == allowed.end()) mon = allowed.front();
        RECT rc = ui::monitorRect(mon, false);
        float sc = ui::scaleForMonitor(mon);
        field_.placeholder = L"Buscar";
        field_.clear();
        page_ = 0;
        shownPage_ = 0;
        apps::refresh();
        filter();
        openAt(mon, (float)rc.left, (float)rc.top, (float)(rc.right - rc.left), (float)(rc.bottom - rc.top), { 0.5f, 0.5f });
        (void)sc;
    }

    void catalogChanged()
    {
        if (!isOpen()) return;
        filter();
        invalidate();
    }

protected:
    void opened() override
    {
        field_.blinkStart = util::now();
        blink_ = util::every(530, [this] { repaint(); });
        dock::setForced(true); // como no macOS, o Dock fica por cima do Launchpad
    }
    void closed() override
    {
        util::cancel(blink_);
        items_.clear();
        dock::setForced(false);
        releaseSoon();
    }

    void filter()
    {
        std::wstring q = util::fold(util::trim(field_.text));
        items_.clear();
        for (auto& a : apps::all())
        {
            if (!q.empty() && a.key.find(q) == std::wstring::npos) continue;
            items_.push_back(&a);
        }
        if (!q.empty())
            // quem começa com o texto vem primeiro
            std::stable_sort(items_.begin(), items_.end(), [&](const apps::App* x, const apps::App* y) { return util::startsWith(x->key, q) > util::startsWith(y->key, q); });
        page_ = 0;
    }

    int pages() const { return perPage_ > 0 ? std::max(1, ((int)items_.size() + perPage_ - 1) / perPage_) : 1; }

    void turn(int delta)
    {
        int next = std::clamp(page_ + delta, 0, pages() - 1);
        if (next == page_) return;
        page_ = next;
        repaint();
    }

    void launch(const apps::App* a)
    {
        std::wstring item = apps::itemId(*a);
        closeNoRestore();
        util::post([item] {
            apps::launch(item);
            dock::bounce(item);
        });
    }

    bool onKey(UINT vk, bool ctrl, bool shift, bool alt) override
    {
        switch (vk)
        {
        case VK_RIGHT:
        case VK_NEXT:
            if (vk == VK_NEXT || field_.text.empty()) return turn(1), true;
            break;
        case VK_LEFT:
        case VK_PRIOR:
            if (vk == VK_PRIOR || field_.text.empty()) return turn(-1), true;
            break;
        case VK_RETURN:
            if (!items_.empty() && !field_.text.empty()) launch(items_.front());
            return true;
        case VK_ESCAPE:
            if (!field_.text.empty())
            {
                field_.clear();
                filter();
                repaint();
                return true;
            }
            return false;
        }
        if (alt) return false;
        field_.changed = false;
        if (field_.onKey(vk, ctrl, shift))
        {
            if (field_.changed) filter();
            repaint();
            return true;
        }
        return false;
    }

    bool onChar(wchar_t ch) override
    {
        if (field_.onChar(ch))
        {
            filter();
            repaint();
        }
        return true;
    }

    void build(ui::Ui& ui) override
    {
        auto& th = ui.th;
        float W = (float)surface_.width(), H = (float)surface_.height();
        bool consumed = false;

        // busca
        float fw = ui.px(280), fh = ui.px(36);
        Rect search{ std::round((W - fw) / 2), ui.px(64), fw, fh };
        ui.round(search, fh / 2, th.dark ? Color(1, 1, 1, 0.13f) : Color(0, 0, 0, 0.09f));
        ui.stroke(search, fh / 2, th.dark ? Color(1, 1, 1, 0.14f) : Color(0, 0, 0, 0.10f), 1);
        ui.icon(L'\uE721', Rect{ search.x + ui.px(8), search.y, ui.px(26), fh }, 13, th.text2);
        field_.draw(ui, Rect{ search.x + ui.px(36), search.y, fw - ui.px(50), fh }, 14, gfx::Regular, true);
        if (ui.over(search)) consumed = true;

        // grade
        float icon = ui.px(72);
        float cellW = ui.px(152), cellH = ui.px(142);
        Rect area{ ui.px(90), search.b() + ui.px(46), W - ui.px(180), H - search.b() - ui.px(46) - ui.px(150) };
        int cols = std::clamp((int)(area.w / cellW), 3, 9);
        int rows = std::clamp((int)(area.h / cellH), 2, 6);
        perPage_ = cols * rows;
        float gridW = cols * cellW, gridH = rows * cellH;
        float ox = std::round(area.x + (area.w - gridW) / 2), oy = std::round(area.y + (area.h - gridH) / 2);
        int total = pages();
        page_ = std::clamp(page_, 0, total - 1);

        if (!ui.p && ui.in.wheel != 0)
        {
            wheelAcc_ += ui.in.wheel;
            if (std::fabs(wheelAcc_) >= 1)
            {
                turn(wheelAcc_ > 0 ? -1 : 1);
                wheelAcc_ = 0;
            }
        }

        float shown = ui.anim(ID("page"), (float)page_, 13.f);
        int iconPx = (int)icon;
        int first = (int)std::floor(shown), last = (int)std::ceil(shown);
        for (int pg = std::max(0, first); pg <= std::min(total - 1, last); ++pg)
        {
            float shift = (pg - shown) * W;
            float opacity = 1.f - std::min(1.f, std::fabs(pg - shown));
            for (int i = 0; i < perPage_; ++i)
            {
                int index = pg * perPage_ + i;
                if (index >= (int)items_.size()) break;
                const apps::App* a = items_[index];
                Rect cell{ ox + (i % cols) * cellW + shift, oy + (i / cols) * cellH, cellW, cellH };
                Rect hit = cell.inset(ui.px(10), ui.px(6));
                uint32_t id = ID("app", index);
                bool current = pg == page_;
                if (current)
                {
                    if (ui.over(hit)) consumed = true;
                    if (ui.click(hit, id)) launch(a);
                }
                if (!ui.p) continue;
                bool hot = current && hotId() == id;
                float t = ui.anim(id, hot ? 1.f : 0.f, 18.f);
                if (t > 0.01f) ui.round(hit, ui.px(16), (th.dark ? Color(1, 1, 1, 0.10f) : Color(0, 0, 0, 0.07f)).fade(t));
                float k = icon * (1 + 0.06f * t) * (ui.held(id) ? 0.94f : 1.f);
                Rect ic{ cell.cx() - k / 2, cell.y + ui.px(16) + (icon - k) / 2, k, k };
                auto bmp = apps::icon(apps::itemId(*a), iconPx, [this, weak = alive()] {
                    if (!weak.expired() && isOpen()) invalidate();
                });
                if (bmp)
                    ui.image(bmp.get(), ic, opacity);
                else
                    ui.round(ic.inset(ui.px(6)), ui.px(14), th.field.fade(opacity));
                ui.text(a->name, Rect{ cell.x + ui.px(8), cell.y + ui.px(16) + icon + ui.px(8), cell.w - ui.px(16), ui.px(34) }, 12.5f, th.text.fade(opacity), gfx::Medium, 1, 0, gfx::Font::Text, true);
            }
        }

        if (items_.empty())
            ui.text(apps::ready() ? L"Nenhum aplicativo encontrado" : L"Carregando aplicativos…", Rect{ 0, oy, W, ui.px(60) }, 16, th.text2, gfx::Regular, 1);

        // indicador de páginas
        if (total > 1)
        {
            float d = ui.px(8), gap = ui.px(10);
            float x = std::round((W - (total * d + (total - 1) * gap)) / 2), y = oy + gridH + ui.px(26);
            for (int i = 0; i < total; ++i)
            {
                Rect dot{ x + i * (d + gap) - gap / 2, y - gap / 2, d + gap, d + gap };
                if (ui.over(dot)) consumed = true;
                if (ui.click(dot, ID("dot", i)))
                {
                    page_ = i;
                    repaint();
                }
                float on = 1.f - std::min(1.f, std::fabs(shown - i));
                ui.circle(dot.cx(), dot.cy(), d / 2, th.text.fade(0.28f + 0.62f * on));
            }
        }

        // clique no vazio fecha
        if (!ui.p && ui.in.released && !consumed && activeId() == 0 && pressedEmpty_) close();
        if (!ui.p && ui.in.pressed) pressedEmpty_ = !consumed;
    }

    ui::TextField field_;
    std::vector<const apps::App*> items_;
    int page_ = 0, shownPage_ = 0, perPage_ = 35;
    float wheelAcc_ = 0;
    bool pressedEmpty_ = false;
    UINT_PTR blink_ = 0;
};

std::unique_ptr<Launchpad> g_pad;
int g_use = 0;

// Uma tela inteira de ícones grandes ocupa dezenas de MB: fechado há alguns segundos,
// o Launchpad devolve tudo (é refeito na próxima abertura).
void releaseSoon()
{
    int use = ++g_use;
    util::after(12000, [use] {
        if (use != g_use || !g_pad || g_pad->isOpen()) return;
        g_pad.reset();
        apps::dropIcons(true);
        gfx::trimMemory();
    });
}

} // namespace

void toggle()
{
    if (!g_pad)
    {
        g_pad = std::make_unique<Launchpad>();
        static bool listening = false;
        if (!listening)
            apps::onChanged([] {
                if (g_pad) g_pad->catalogChanged();
            });
        listening = true;
    }
    if (g_pad->isOpen())
        g_pad->close();
    else
    {
        app::closeTransientPanels();
        ++g_use;
        g_pad->show();
    }
}

void close()
{
    if (g_pad && g_pad->isOpen()) g_pad->closeNoRestore();
}

bool isOpen() { return g_pad && g_pad->isOpen(); }

void shutdown() { g_pad.reset(); }

} // namespace launchpad
