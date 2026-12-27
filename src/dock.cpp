#include "pch.h"
#include "dock.h"
#include "chooser.h"
#include "app.h"
#include "apps.h"
#include "config.h"
#include "gfx.h"
#include "shell.h"
#include "ui.h"
#include "util.h"
#include "wins.h"

namespace dock {

using namespace winrt;
namespace wuc = winrt::Windows::UI::Composition;
using gfx::Color;

namespace {

enum class Kind { App, Launchpad, Trash, Separator };

struct Item
{
    std::wstring id;
    Kind kind = Kind::App;
    bool pinned = false;
    bool running = false;
    bool active = false;
    bool removing = false;
    bool placed = false;
    float grow = 0;   // 0..1: aparecendo / sumindo
    float pos = 0;    // borda esquerda em repouso (px da janela)
    float target = 0;
    double bounceStart = 0;
    float drawLeft = 0, drawSize = 0;
    wuc::ContainerVisual node{ nullptr };
    wuc::SpriteVisual icon{ nullptr };
    wuc::SpriteVisual dot{ nullptr };
    gfx::Surface surface; // no tamanho máximo da ampliação
    gfx::Surface still;   // no tamanho exato de repouso: nítido, sem redução na hora de compor
    bool resting = false;
    bool dotShown = false;
    int dotKind = -1;
};

bool g_trashFull = false;
bool g_trashQuery = false;
class Dock;
const UINT WM_DOCK_APPBAR = WM_APP + 41;
std::vector<std::unique_ptr<Dock>> g_docks;
std::wstring g_signature;
bool g_started = false;
bool g_forced = false; // o Launchpad está aberto: o dock aparece mesmo no modo de ocultar
bool g_intro = false;  // primeiros segundos depois da instalação: idem

void queryTrash();

class DockInput : public ui::Window
{
public:
    Dock* owner = nullptr;

protected:
    LRESULT onMessage(UINT msg, WPARAM wp, LPARAM lp) override;
    bool tracking_ = false;
};

void drawLaunchpadIcon(gfx::Painter& p, float size)
{
    float m = size * 0.07f;
    D2D1_RECT_F r{ m, m, size - m, size - m };
    float rad = (size - 2 * m) * 0.235f;
    p.gradientV(r, rad, gfx::hex(0xF4F6FA), gfx::hex(0xB9C0CE));
    p.strokeRound(r, rad, Color(1, 1, 1, 0.55f), std::max(1.f, size / 64.f));
    static const uint32_t colors[9] = { 0xFF5A52, 0xFF9F0A, 0xFFD60A, 0x30D158, 0x40C8E0, 0x0A84FF, 0x5E5CE6, 0xBF5AF2, 0xFF375F };
    float inner = (size - 2 * m) * 0.64f;
    float cell = inner / 3;
    float ox = (size - inner) / 2, oy = (size - inner) / 2;
    float k = cell * 0.74f;
    for (int i = 0; i < 9; ++i)
    {
        float x = ox + (i % 3) * cell + (cell - k) / 2, y = oy + (i / 3) * cell + (cell - k) / 2;
        p.fillRound(D2D1_RECT_F{ x, y, x + k, y + k }, k * 0.30f, gfx::hex(colors[i]));
    }
}

class Dock
{
public:
    explicit Dock(HMONITOR mon) : mon_(mon), alive_(std::make_shared<bool>(true)) { build(); }

    ~Dock()
    {
        ui::removeFrameCallbacks(this);
        alive_.reset();
        if (reserved_ && input_.hwnd)
        {
            APPBARDATA abd{ sizeof(abd) };
            abd.hWnd = input_.hwnd;
            SHAppBarMessage(ABM_REMOVE, &abd);
        }
        for (auto& it : items_) destroyVisuals(*it);
        items_.clear();
        label_.destroy();
        glass_.destroy();
        input_.destroy();
        view_.destroy();
    }

    HMONITOR monitor() const { return mon_; }
    bool ok() const { return view_.hwnd != nullptr; }

    // ------------------------------------------------------------ itens

    Item* find(const std::wstring& id)
    {
        for (auto& it : items_)
            if (it->id == id && !it->removing) return it.get();
        return nullptr;
    }

    void sync()
    {
        if (dragging_) return;
        std::vector<std::pair<std::wstring, Kind>> want;
        auto& c = cfg();
        if (c.dockShowLaunchpad) want.emplace_back(L"diguin:launchpad", Kind::Launchpad);
        std::unordered_set<std::wstring> pinned;
        for (auto& pin : c.pins)
        {
            if (!util::startsWith(pin, L"app:") && !util::startsWith(pin, L"exe:")) continue;
            if (util::startsWith(pin, L"app:") && apps::ready() && !apps::find(pin.substr(4)) && !wins::running(pin)) continue; // desinstalado
            if (util::startsWith(pin, L"exe:") && !util::fileExists(pin.substr(4))) continue;
            if (!pinned.insert(pin).second) continue;
            want.emplace_back(pin, Kind::App);
        }
        if (c.dockShowRecents)
        {
            // apps abertos e não fixados, em ordem estável de chegada
            std::unordered_set<std::wstring> open;
            for (auto& w : wins::list())
                if (!w.appId.empty() && !pinned.count(w.appId)) open.insert(w.appId);
            runOrder_.erase(std::remove_if(runOrder_.begin(), runOrder_.end(), [&](const std::wstring& id) { return !open.count(id); }), runOrder_.end());
            for (auto it = wins::list().rbegin(); it != wins::list().rend(); ++it)
                if (open.count(it->appId) && std::find(runOrder_.begin(), runOrder_.end(), it->appId) == runOrder_.end()) runOrder_.push_back(it->appId);
            if (!runOrder_.empty() && !want.empty()) want.emplace_back(L"sep:run", Kind::Separator);
            for (auto& id : runOrder_) want.emplace_back(id, Kind::App);
        }
        if (c.dockShowTrash)
        {
            if (!want.empty()) want.emplace_back(L"sep:trash", Kind::Separator);
            want.emplace_back(L"diguin:trash", Kind::Trash);
        }

        std::vector<std::unique_ptr<Item>> old = std::move(items_);
        items_.clear();
        std::vector<std::wstring> oldIds;
        for (auto& o : old) oldIds.push_back(o->id);
        std::vector<std::unique_ptr<Item>> next;
        for (auto& [id, kind] : want)
        {
            std::unique_ptr<Item> found;
            for (auto& o : old)
                if (o && o->id == id && !o->removing)
                {
                    found = std::move(o);
                    break;
                }
            if (!found)
            {
                found = std::make_unique<Item>();
                found->id = id;
                found->kind = kind;
                createVisuals(*found);
            }
            found->pinned = kind == Kind::App && pinned.count(id) > 0;
            next.push_back(std::move(found));
        }
        // quem saiu continua na fila, encolhendo, logo depois do vizinho que tinha
        std::wstring anchorId;
        Item* lastRemoved = nullptr;
        for (size_t i = 0; i < old.size(); ++i)
        {
            if (!old[i])
            {
                anchorId = oldIds[i];
                lastRemoved = nullptr;
                continue;
            }
            old[i]->removing = true;
            size_t at = 0;
            for (size_t k = 0; k < next.size(); ++k)
            {
                bool isAnchor = lastRemoved ? next[k].get() == lastRemoved : (!anchorId.empty() && next[k]->id == anchorId && !next[k]->removing);
                if (isAnchor)
                {
                    at = k + 1;
                    break;
                }
            }
            lastRemoved = old[i].get();
            next.insert(next.begin() + at, std::move(old[i]));
        }
        items_ = std::move(next);
        updateRunning();
        if (!settled_)
            settle();
        else
            startTick();
    }

    void updateRunning()
    {
        const std::wstring& activeApp = wins::activeApp();
        bool desk = wins::desktopActive();
        for (auto& it : items_)
        {
            if (it->kind != Kind::App) continue;
            it->running = wins::running(it->id);
            it->active = !desk && it->running && it->id == activeApp;
            if (!it->dot) continue;
            int kind = it->active ? 1 : 0;
            if (kind != it->dotKind)
            {
                it->dotKind = kind;
                it->dot.Brush(dotSurf_[kind].brush());
            }
            if (it->running != it->dotShown)
            {
                it->dotShown = it->running;
                gfx::animScalar(it->dot, L"Opacity", it->running ? 1.f : 0.f, 180);
            }
        }
    }

    // ------------------------------------------------------------ visibilidade

    bool shouldAutoHide() const
    {
        if (g_forced || g_intro) return false;
        int mode = cfg().dockHide;
        if (mode == 2) return true;
        if (mode == 1) return wins::overlaps(restScreenRect());
        return false;
    }

    void evaluate()
    {
        if (!ok()) return;
        bool fs = wins::fullscreen(mon_);
        if (fs != fullscreen_)
        {
            fullscreen_ = fs;
            ShowWindow(view_.hwnd, fs ? SW_HIDE : SW_SHOWNOACTIVATE);
            updateInputRect();
            if (!fs) positionReserve();
        }
        if (fs) return;
        bool want = shouldAutoHide() && !hovering_ && !dragging_;
        if (want && !hidden_)
            scheduleHide();
        else if (!want && hidden_ && !shouldAutoHide())
            setHidden(false);
    }

    // No modo "nunca ocultar" o dock reserva a faixa de baixo da tela, para que as
    // janelas maximizadas terminem acima dele (como no macOS).
    void applyReserve()
    {
        bool want = ok() && input_.hwnd && cfg().dockHide == 0 && !app::options().dev && !app::options().noAppBar;
        if (want && !reserved_)
        {
            APPBARDATA abd{ sizeof(abd) };
            abd.hWnd = input_.hwnd;
            abd.uCallbackMessage = WM_DOCK_APPBAR;
            if (!SHAppBarMessage(ABM_NEW, &abd)) return;
            reserved_ = true;
        }
        else if (!want && reserved_)
        {
            APPBARDATA abd{ sizeof(abd) };
            abd.hWnd = input_.hwnd;
            SHAppBarMessage(ABM_REMOVE, &abd);
            reserved_ = false;
        }
        positionReserve();
    }

    void positionReserve()
    {
        if (!reserved_ || wins::playing()) return;
        APPBARDATA abd{ sizeof(abd) };
        abd.hWnd = input_.hwnd;
        abd.uEdge = ABE_BOTTOM;
        LONG h = (LONG)(M_ + H_ + std::round(6 * s_));
        abd.rc = RECT{ monRect_.left, monRect_.bottom - h, monRect_.right, monRect_.bottom };
        SHAppBarMessage(ABM_QUERYPOS, &abd);
        abd.rc.top = abd.rc.bottom - h;
        SHAppBarMessage(ABM_SETPOS, &abd);
    }

    void themeChanged()
    {
        drawDots();
        for (auto& it : items_)
        {
            if (it->kind == Kind::Separator && it->icon) it->icon.Brush(sepBrush());
        }
        if (!labelText_.empty()) showLabel(labelText_);
    }

    void redrawIcons()
    {
        drawDots();
        for (auto& it : items_)
            if (it->kind != Kind::Separator) drawIcon(*it);
    }

    void trashChanged()
    {
        for (auto& it : items_)
            if (it->kind == Kind::Trash) drawIcon(*it);
    }

    void bounce(const std::wstring& id)
    {
        if (Item* it = find(id))
        {
            if (!gfx::motion()) return;
            it->bounceStart = util::now();
            startTick();
        }
    }

    bool iconRect(const std::wstring& id, RECT& out)
    {
        Item* it = find(id);
        if (!it || hidden_ || fullscreen_) return false;
        float top = dockTop_ + padTop_ + I_ - it->drawSize;
        out = RECT{ viewRect_.left + (LONG)it->drawLeft, viewRect_.top + (LONG)top, viewRect_.left + (LONG)(it->drawLeft + it->drawSize), viewRect_.top + (LONG)(top + it->drawSize) };
        return true;
    }

    // vale também com o dock recolhido: aí o ícone está logo abaixo da borda da tela
    bool landing(const std::wstring& id, RECT& out)
    {
        Item* it = find(id);
        if (!it) return false;
        out = itemAnchor(*it);
        MONITORINFO mi{ sizeof(mi) };
        if (hidden_ && GetMonitorInfoW(mon_, &mi)) OffsetRect(&out, 0, mi.rcMonitor.bottom - out.top);
        return true;
    }

    void raise()
    {
        if (!ok() || fullscreen_) return;
        SetWindowPos(view_.hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        SetWindowPos(input_.hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }

    // ------------------------------------------------------------ entrada

    void mouseMove(POINT screen, bool leftDown)
    {
        if (hidden_)
        {
            scheduleReveal();
            return;
        }
        mouseX_ = (float)(screen.x - viewRect_.left);
        mouseY_ = (float)(screen.y - viewRect_.top);
        if (dragging_)
        {
            dragMove();
            return;
        }
        if (leftDown && !pressedId_.empty())
        {
            Item* it = find(pressedId_);
            if (it && it->kind == Kind::App && it->pinned && std::abs(screen.x - pressPoint_.x) > (LONG)(6 * s_))
            {
                beginDrag(*it);
                return;
            }
        }
        if (!inZone(mouseX_, mouseY_) && !leftDown)
        {
            endHover();
            return;
        }
        if (!hovering_)
        {
            hovering_ = true;
            updateInputRect();
            startTick();
            queryTrash();
        }
        apply();
        setHover(itemAt(mouseX_));
    }

    void mouseLeave()
    {
        if (dragging_) return;
        endHover();
    }

    void mouseDown(POINT screen)
    {
        if (hidden_) return;
        mouseX_ = (float)(screen.x - viewRect_.left);
        mouseY_ = (float)(screen.y - viewRect_.top);
        pressPoint_ = screen;
        pressedId_.clear();
        int i = itemAt(mouseX_);
        if (i >= 0)
        {
            pressedId_ = items_[i]->id;
            if (items_[i]->icon) items_[i]->icon.Opacity(0.66f);
        }
    }

    void mouseUp(POINT screen)
    {
        std::wstring pressed = pressedId_;
        pressedId_.clear();
        if (Item* it = find(pressed))
            if (it->icon) gfx::animScalar(it->icon, L"Opacity", 1.f, 160);
        if (dragging_)
        {
            endDrag();
            return;
        }
        if (hidden_ || pressed.empty()) return;
        mouseX_ = (float)(screen.x - viewRect_.left);
        int i = itemAt(mouseX_);
        if (i >= 0 && items_[i]->id == pressed) click(*items_[i]);
    }

    void rightClick(POINT screen)
    {
        if (hidden_ || dragging_) return;
        mouseX_ = (float)(screen.x - viewRect_.left);
        int i = itemAt(mouseX_);
        hideLabel();
        if (i >= 0)
            showItemMenu(*items_[i]);
        else
            showDockMenu(screen);
    }

    void middleClick(POINT screen)
    {
        if (hidden_ || dragging_) return;
        mouseX_ = (float)(screen.x - viewRect_.left);
        int i = itemAt(mouseX_);
        if (i >= 0 && items_[i]->kind == Kind::App)
        {
            apps::launch(items_[i]->id);
            bounce(items_[i]->id);
        }
    }

private:
    // ------------------------------------------------------------ construção

    void build()
    {
        MONITORINFO mi{ sizeof(mi) };
        if (!GetMonitorInfoW(mon_, &mi)) return;
        monRect_ = mi.rcMonitor;
        s_ = ui::scaleForMonitor(mon_);
        auto& c = cfg();
        I_ = std::round(std::clamp(c.dockIcon, 28, 80) * s_);
        G_ = std::round(I_ * 0.10f);
        P_ = std::round(I_ * 0.18f);
        padTop_ = std::round(I_ * 0.16f);
        padBottom_ = std::round(I_ * 0.22f);
        H_ = padTop_ + I_ + padBottom_;
        M_ = std::round(8 * s_) + (float)app::options().dockLift;
        mag_ = std::clamp(c.dockMagnify, 1.0f, 2.2f);
        overflow_ = I_ * (mag_ - 1);
        labelH_ = std::round(27 * s_);
        sepW_ = std::round(I_ * 0.26f);
        dotD_ = std::max(3.f, std::round(4 * s_));
        iconPx_ = (int)std::ceil(I_ * mag_);

        // com a barra de tarefas do Windows visível, o dock fica logo acima dela
        floor_ = monRect_.bottom - (app::options().dev ? 0 : shell::taskbarInset(mon_));
        float top = (float)floor_ - (M_ + H_ + overflow_ + labelH_ + std::round(30 * s_));
        viewRect_ = RECT{ monRect_.left, (LONG)top, monRect_.right, floor_ };
        dockTop_ = (float)(floor_ - viewRect_.top) - M_ - H_;
        centerX_ = (float)(monRect_.right - monRect_.left) / 2;

        DWORD ex = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT;
        if (!view_.create(ex, WS_POPUP, L"Diguin Dock", viewRect_)) return;
        SetLayeredWindowAttributes(view_.hwnd, 0, 255, LWA_ALPHA);
        input_.owner = this;
        RECT ir{ viewRect_.left, viewRect_.bottom - 2, viewRect_.left + 2, viewRect_.bottom };
        input_.create(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST, WS_POPUP, L"Diguin Dock Input", ir);

        auto& comp = gfx::comp();
        dockRoot_ = comp.CreateContainerVisual();
        dockRoot_.RelativeSizeAdjustment({ 1, 1 });
        view_.root.Children().InsertAtTop(dockRoot_);
        glass_.create(gfx::Material::Dock, 10, H_, std::round(H_ * 0.31f), std::round(22 * s_), 0.40f);
        dockRoot_.Children().InsertAtBottom(glass_.root);
        itemsLayer_ = comp.CreateContainerVisual();
        itemsLayer_.RelativeSizeAdjustment({ 1, 1 });
        dockRoot_.Children().InsertAtTop(itemsLayer_);
        dotsLayer_ = comp.CreateContainerVisual();
        dotsLayer_.RelativeSizeAdjustment({ 1, 1 });
        dockRoot_.Children().InsertAtTop(dotsLayer_);
        drawDots();

        sync();
        hidden_ = false;
        fullscreen_ = wins::fullscreen(mon_);
        if (shouldAutoHide())
        {
            // nasce escondido quando há janela por cima, sem animar
            hidden_ = true;
            dockRoot_.Offset({ 0, hideDistance(), 0 });
        }
        updateInputRect();
        if (!fullscreen_)
        {
            ShowWindow(view_.hwnd, SW_SHOWNOACTIVATE);
            if (!hidden_ && gfx::motion())
            {
                dockRoot_.Offset({ 0, hideDistance(), 0 });
                gfx::animVec3(dockRoot_, L"Offset", { 0, 0, 0 }, 520, gfx::Ease::OutStrong, 120);
            }
        }
    }

    wuc::CompositionBrush sepBrush()
    {
        bool dark = gfx::theme().dark;
        return gfx::comp().CreateColorBrush(Color(dark ? 1.f : 0.f, dark ? 1.f : 0.f, dark ? 1.f : 0.f, dark ? 0.20f : 0.22f).ui());
    }

    void drawDots()
    {
        int d = (int)dotD_ * 3;
        for (int k = 0; k < 2; ++k)
        {
            dotSurf_[k].ensure(d, d);
            Color col = k == 1 ? gfx::theme().accent : (gfx::theme().dark ? Color(1, 1, 1, 0.86f) : Color(0, 0, 0, 0.60f));
            dotSurf_[k].draw([&](gfx::Painter& p) { p.fillCircle(d / 2.f, d / 2.f, d / 2.f - 0.5f, col); });
        }
    }

    void createVisuals(Item& it)
    {
        auto& comp = gfx::comp();
        it.node = comp.CreateContainerVisual();
        it.icon = comp.CreateSpriteVisual();
        it.node.Children().InsertAtTop(it.icon);
        itemsLayer_.Children().InsertAtTop(it.node);
        if (it.kind == Kind::Separator)
        {
            it.icon.Brush(sepBrush());
            return;
        }
        it.icon.Brush(it.surface.brush());
        it.resting = false;
        if (it.kind == Kind::App)
        {
            it.dot = comp.CreateSpriteVisual();
            it.dot.Size({ dotD_, dotD_ });
            it.dot.Opacity(0);
            dotsLayer_.Children().InsertAtTop(it.dot);
        }
        drawIcon(it);
    }

    void destroyVisuals(Item& it)
    {
        if (it.node && itemsLayer_) itemsLayer_.Children().Remove(it.node);
        if (it.dot && dotsLayer_) dotsLayer_.Children().Remove(it.dot);
        it.node = nullptr;
        it.icon = nullptr;
        it.dot = nullptr;
        it.surface.reset();
        it.still.reset();
    }

    void drawIcon(Item& it)
    {
        drawIcon(it, it.surface, iconPx_);
        drawIcon(it, it.still, (int)I_);
    }

    void drawIcon(Item& it, gfx::Surface& surface, int px)
    {
        surface.ensure(px, px);
        if (it.kind == Kind::Launchpad)
        {
            surface.draw([&](gfx::Painter& p) { drawLaunchpadIcon(p, (float)px); });
            return;
        }
        std::wstring src = it.kind == Kind::Trash ? (g_trashFull ? L"diguin:trash-full" : L"diguin:trash") : it.id;
        int inset = std::max(1, (int)std::lround(px * 0.04f));
        auto bmp = apps::icon(src, px - 2 * inset, [this, weak = std::weak_ptr<bool>(alive_), id = it.id] {
            if (weak.expired()) return;
            if (Item* x = find(id)) drawIcon(*x);
        });
        surface.draw([&](gfx::Painter& p) {
            if (bmp)
                p.bitmap(bmp.get(), D2D1::RectF((float)inset, (float)inset, (float)(px - inset), (float)(px - inset)));
            else
                p.fillRound(D2D1::RectF(px * 0.14f, px * 0.14f, px * 0.86f, px * 0.86f), px * 0.2f, Color(1, 1, 1, 0.10f));
        });
    }

    // ------------------------------------------------------------ geometria

    float baseW(const Item& it) const { return it.kind == Kind::Separator ? sepW_ : I_; }
    float hideDistance() const { return H_ + M_ + std::round(40 * s_); }

    void layoutTargets()
    {
        float content = 0;
        for (auto& it : items_) content += (baseW(*it) + G_) * it->grow;
        content = std::max(0.f, content - G_);
        float left = std::round(centerX_ - content / 2);
        restLeft_ = left - P_;
        restRight_ = left + content + P_;
        float x = left;
        for (auto& it : items_)
        {
            it->target = x;
            x += (baseW(*it) + G_) * it->grow;
        }
    }

    RECT restScreenRect() const
    {
        return RECT{ viewRect_.left + (LONG)restLeft_, viewRect_.top + (LONG)dockTop_, viewRect_.left + (LONG)restRight_, viewRect_.top + (LONG)(dockTop_ + H_) };
    }

    bool inZone(float mx, float my) const
    {
        return mx >= bgLeft_ - 2 && mx <= bgRight_ + 2 && my >= dockTop_ - overflow_ * amount_ - 6 * s_;
    }

    int itemAt(float mx) const
    {
        for (int i = 0; i < (int)items_.size(); ++i)
        {
            const Item& it = *items_[i];
            if (it.removing || it.kind == Kind::Separator) continue;
            if (mx >= it.drawLeft - G_ / 2 && mx < it.drawLeft + it.drawSize + G_ / 2) return i;
        }
        return -1;
    }

    float bounceOffset(Item& it, double now)
    {
        if (it.bounceStart <= 0) return 0;
        const double period = 0.66;
        double t = now - it.bounceStart;
        double phase = std::fmod(t, period) / period;
        if (t > 7.0 || (it.running && t > period && phase < 0.10))
        {
            it.bounceStart = 0;
            return 0;
        }
        return (float)(std::sin(3.14159265 * phase) * I_ * 0.44);
    }

    void apply()
    {
        size_t n = items_.size();
        if (n == 0 || !glass_.root) return;
        const float R = 2.5f * (I_ + G_);
        bool magOn = mag_ > 1.01f && amount_ > 0.001f && !dragging_;
        scale_.assign(n, 1.f);
        extra_.assign(n, 0.f);
        for (size_t i = 0; i < n; ++i)
        {
            Item& it = *items_[i];
            float w = baseW(it) * it.grow;
            if (magOn && it.kind != Kind::Separator)
            {
                float d = std::fabs(mouseX_ - (it.pos + w / 2));
                float x = std::min(1.f, d / R);
                float f = 0.5f * (1 + std::cos(3.14159265f * x));
                scale_[i] = 1 + (mag_ - 1) * f * amount_;
                extra_[i] = w * (scale_[i] - 1);
            }
        }
        auto cumulative = [&](float u) {
            float acc = 0;
            for (size_t j = 0; j < n; ++j)
            {
                if (extra_[j] == 0) continue;
                float w = baseW(*items_[j]) * items_[j]->grow;
                if (w < 0.01f) continue;
                acc += extra_[j] * std::clamp((u - items_[j]->pos) / w, 0.f, 1.f);
            }
            return acc;
        };
        float cm = magOn ? cumulative(mouseX_) : 0;
        float first = 1e9f, last = -1e9f;
        double now = util::now();
        for (size_t i = 0; i < n; ++i)
        {
            Item& it = *items_[i];
            float w = baseW(it) * it.grow;
            float left = it.pos + (magOn ? cumulative(it.pos) - cm : 0);
            float size = w * scale_[i];
            it.drawLeft = left;
            it.drawSize = size;
            first = std::min(first, left);
            last = std::max(last, left + size);
            if (!it.node) continue;
            if (it.kind == Kind::Separator)
            {
                float lineW = std::max(1.f, std::round(1.4f * s_));
                float lineH = I_ * 0.68f;
                it.node.Offset({ left, dockTop_ + padTop_ + (I_ - lineH) / 2, 0 });
                it.icon.Offset({ (size - lineW) / 2, 0, 0 });
                it.icon.Size({ lineW, lineH });
                it.node.Opacity(std::clamp(it.grow, 0.f, 1.f));
                continue;
            }
            float lift = bounceOffset(it, now);
            if (&it == dragItem_) lift += I_ * 0.16f;
            float top = dockTop_ + padTop_ + I_ - size - lift;
            bool resting = std::fabs(size - I_) < 0.01f;
            if (resting != it.resting)
            {
                it.resting = resting;
                it.icon.Brush(resting ? it.still.brush() : it.surface.brush());
            }
            if (resting && lift == 0)
                it.node.Offset({ std::round(left), std::round(top), 0 }); // pixel da imagem = pixel da tela
            else
                it.node.Offset({ left, top, 0 });
            it.icon.Size({ size, size });
            if (it.dot) it.dot.Offset({ left + size / 2 - dotD_ / 2, dockTop_ + H_ - std::round(padBottom_ * 0.30f) - dotD_, 0 });
        }
        if (first > last)
        {
            first = restLeft_ + P_;
            last = restRight_ - P_;
        }
        bgLeft_ = first - P_;
        bgRight_ = last + P_;
        glass_.root.Offset({ bgLeft_, dockTop_, 0 });
        glass_.resize(std::max(H_ * 0.6f, bgRight_ - bgLeft_), H_);
        positionLabel();
    }

    void settle()
    {
        for (auto it = items_.begin(); it != items_.end();)
        {
            if ((*it)->removing)
            {
                destroyVisuals(**it);
                it = items_.erase(it);
            }
            else
            {
                (*it)->grow = 1;
                ++it;
            }
        }
        layoutTargets();
        for (auto& it : items_)
        {
            it->pos = it->target;
            it->placed = true;
        }
        settled_ = true;
        apply();
        updateInputRect();
    }

    bool tick(float dt)
    {
        bool busy = false;
        float k = 1 - std::exp(-dt * 15.f);
        float amountTarget = (hovering_ && !dragging_) ? 1.f : 0.f;
        if (std::fabs(amountTarget - amount_) > 0.004f)
        {
            amount_ += (amountTarget - amount_) * (1 - std::exp(-dt * 22.f));
            busy = true;
        }
        else
            amount_ = amountTarget;

        bool motion = gfx::motion();
        for (auto it = items_.begin(); it != items_.end();)
        {
            Item& x = **it;
            float gt = x.removing ? 0.f : 1.f;
            if (!motion)
                x.grow = gt;
            else if (std::fabs(gt - x.grow) > 0.004f)
            {
                x.grow += (gt - x.grow) * k;
                busy = true;
            }
            else
                x.grow = gt;
            if (x.removing && x.grow <= 0.004f)
            {
                if (dragItem_ == &x) dragItem_ = nullptr;
                destroyVisuals(x);
                it = items_.erase(it);
            }
            else
                ++it;
        }
        float beforeL = restLeft_, beforeR = restRight_;
        layoutTargets();
        for (auto& it : items_)
        {
            if (it.get() == dragItem_) continue;
            if (!it->placed || !motion)
            {
                it->pos = it->target;
                it->placed = true;
            }
            else if (std::fabs(it->target - it->pos) > 0.4f)
            {
                it->pos += (it->target - it->pos) * k;
                busy = true;
            }
            else
                it->pos = it->target;
            if (it->bounceStart > 0) busy = true;
        }
        apply();
        if (beforeL != restLeft_ || beforeR != restRight_) updateInputRect();
        return busy;
    }

    void startTick()
    {
        ui::addFrameCallback(this, [this](float dt) { return tick(dt); });
    }

    // ------------------------------------------------------------ ocultar / revelar

    void setHidden(bool hidden)
    {
        if (hidden_ == hidden) return;
        hidden_ = hidden;
        if (!hidden) dockRoot_.IsVisible(true);
        gfx::animVec3(dockRoot_, L"Offset", { 0, hidden ? hideDistance() : 0.f, 0 }, hidden ? 240 : 320, hidden ? gfx::Ease::In : gfx::Ease::OutStrong);
        if (hidden)
        {
            hovering_ = false;
            amount_ = 0;
            hideLabel();
            int gen = ++hideGen_;
            util::after(320, [this, gen, weak = std::weak_ptr<bool>(alive_)] {
                if (weak.expired() || gen != hideGen_ || !hidden_) return;
                dockRoot_.IsVisible(false); // nada para o compositor desenhar enquanto escondido
            });
        }
        else
            ++hideGen_;
        updateInputRect();
    }

    void scheduleHide()
    {
        if (hidePending_) return;
        hidePending_ = true;
        util::after(380, [this, weak = std::weak_ptr<bool>(alive_)] {
            if (weak.expired()) return;
            hidePending_ = false;
            if (hidden_ || hovering_ || dragging_ || !shouldAutoHide()) return;
            if (ui::menuOpen() || chooser::isOpen())
            {
                scheduleHide(); // espera o menu do dock fechar
                return;
            }
            setHidden(true);
        });
    }

    void scheduleReveal()
    {
        if (revealPending_) return;
        revealPending_ = true;
        util::after(70, [this, weak = std::weak_ptr<bool>(alive_)] {
            if (weak.expired()) return;
            revealPending_ = false;
            if (!hidden_ || fullscreen_) return;
            POINT pt;
            GetCursorPos(&pt);
            RECT r;
            GetWindowRect(input_.hwnd, &r);
            if (!PtInRect(&r, pt)) return;
            setHidden(false);
        });
    }

    void updateInputRect()
    {
        if (!input_.hwnd) return;
        if (fullscreen_)
        {
            ShowWindow(input_.hwnd, SW_HIDE);
            return;
        }
        RECT r;
        LONG bottom = viewRect_.bottom;
        if (hidden_)
        {
            LONG pad = (LONG)(70 * s_);
            r = RECT{ viewRect_.left + (LONG)restLeft_ - pad, bottom - std::max<LONG>(2, (LONG)(2 * s_)), viewRect_.left + (LONG)restRight_ + pad, bottom };
        }
        else if (hovering_ || dragging_)
        {
            LONG side = (LONG)(overflow_ * 2.4f + 12 * s_);
            r = RECT{ viewRect_.left + (LONG)restLeft_ - side, viewRect_.top + (LONG)(dockTop_ - overflow_ - 12 * s_), viewRect_.left + (LONG)restRight_ + side, bottom };
        }
        else
            r = RECT{ viewRect_.left + (LONG)restLeft_, viewRect_.top + (LONG)dockTop_, viewRect_.left + (LONG)restRight_, bottom };
        r.left = std::max(r.left, monRect_.left);
        r.right = std::min(r.right, monRect_.right);
        SetWindowPos(input_.hwnd, HWND_TOPMOST, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }

    void endHover()
    {
        if (!hovering_)
        {
            evaluate();
            return;
        }
        hovering_ = false;
        setHover(-1);
        updateInputRect();
        startTick();
        evaluate();
    }

    // ------------------------------------------------------------ rótulo

    void setHover(int index)
    {
        std::wstring id = index >= 0 ? items_[index]->id : L"";
        if (id == hoverId_) return;
        hoverId_ = id;
        if (id.empty())
            hideLabel();
        else
            showLabel(apps::name(id));
    }

    void showLabel(const std::wstring& text)
    {
        labelText_ = text;
        float fontPx = 12.5f * s_;
        float tw = std::ceil(gfx::measureText(text, gfx::Font::Text, fontPx, gfx::Medium).width);
        labelW_ = std::min(tw + std::round(22 * s_), 420 * s_);
        labelSurf_.ensure((int)labelW_, (int)labelH_);
        labelSurf_.draw([&](gfx::Painter& p) { p.text(text, D2D1::RectF(std::round(10 * s_), 0, labelW_ - std::round(10 * s_), labelH_), gfx::Font::Text, fontPx, gfx::Medium, gfx::theme().text, 1, 1); });
        if (!label_.root)
        {
            label_.create(gfx::Material::Menu, labelW_, labelH_, std::round(8 * s_), std::round(12 * s_), 0.36f);
            labelSprite_ = gfx::comp().CreateSpriteVisual();
            labelSprite_.Brush(labelSurf_.brush());
            label_.body.Children().InsertAtTop(labelSprite_);
            label_.root.Opacity(0);
            dockRoot_.Children().InsertAtTop(label_.root);
        }
        label_.resize(labelW_, labelH_);
        labelSprite_.Brush(labelSurf_.brush());
        labelSprite_.Size({ labelW_, labelH_ });
        positionLabel();
        gfx::animScalar(label_.root, L"Opacity", 1.f, 90);
    }

    void hideLabel()
    {
        hoverId_.clear();
        labelText_.clear();
        if (label_.root) gfx::animScalar(label_.root, L"Opacity", 0.f, 90);
    }

    void positionLabel()
    {
        if (!label_.root || hoverId_.empty()) return;
        Item* it = find(hoverId_);
        if (!it) return;
        float x = it->drawLeft + it->drawSize / 2 - labelW_ / 2;
        float maxX = (float)(viewRect_.right - viewRect_.left) - labelW_ - 6 * s_;
        x = std::clamp(x, 6 * s_, std::max(6 * s_, maxX));
        float y = dockTop_ + padTop_ + I_ - it->drawSize - labelH_ - std::round(10 * s_);
        label_.root.Offset({ std::round(x), std::round(y), 0 });
    }

    // ------------------------------------------------------------ arrastar

    void beginDrag(Item& it)
    {
        dragging_ = true;
        dragItem_ = &it;
        dragGrab_ = mouseX_ - it.pos;
        hideLabel();
        itemsLayer_.Children().Remove(it.node);
        itemsLayer_.Children().InsertAtTop(it.node);
        updateInputRect();
        startTick();
    }

    void dragMove()
    {
        if (!dragItem_) return;
        float minX = restLeft_ + P_ - I_ * 0.3f, maxX = restRight_ - P_ - I_ * 0.7f;
        dragItem_->pos = std::clamp(mouseX_ - dragGrab_, minX, maxX);
        int i = -1;
        for (int k = 0; k < (int)items_.size(); ++k)
            if (items_[k].get() == dragItem_) i = k;
        if (i < 0) return;
        float center = dragItem_->pos + I_ / 2;
        auto movable = [&](int k) { return k >= 0 && k < (int)items_.size() && items_[k]->kind == Kind::App && items_[k]->pinned && !items_[k]->removing; };
        if (movable(i + 1) && center > items_[i + 1]->target + I_ / 2)
            std::swap(items_[i], items_[i + 1]);
        else if (movable(i - 1) && center < items_[i - 1]->target + I_ / 2)
            std::swap(items_[i], items_[i - 1]);
        startTick();
    }

    void endDrag()
    {
        dragging_ = false;
        dragItem_ = nullptr;
        std::vector<std::wstring> pins;
        for (auto& it : items_)
            if (it->kind == Kind::App && it->pinned && !it->removing) pins.push_back(it->id);
        // mantém fixados que não estão visíveis agora (apps desinstalados temporariamente etc.)
        for (auto& old : cfg().pins)
            if (std::find(pins.begin(), pins.end(), old) == pins.end()) pins.push_back(old);
        cfg().pins = std::move(pins);
        saveConfigSoon();
        updateInputRect();
        startTick();
        util::post([] { notifyConfigChanged(); });
    }

    // ------------------------------------------------------------ ações

    void click(Item& it)
    {
        switch (it.kind)
        {
        case Kind::Launchpad:
            hideLabel();
            app::toggleLaunchpad();
            break;
        case Kind::Trash:
            apps::openPath(L"shell:RecycleBinFolder");
            break;
        case Kind::App:
        {
            auto ws = wins::ofApp(it.id);
            if (ws.empty())
            {
                apps::launch(it.id);
                bounce(it.id);
                break;
            }
            if (ws.size() > 1)
            {
                hideLabel();
                chooser::toggle(it.id, itemAnchor(it)); // com várias janelas, quem escolhe é a pessoa
                break;
            }
            chooser::close();
            HWND active = wins::active();
            bool appActive = !wins::desktopActive() && wins::activeApp() == it.id && active && !IsIconic(active);
            if (appActive)
                wins::minimize(ws[0]->hwnd);
            else
                wins::activate(ws[0]->hwnd);
            break;
        }
        default: break;
        }
    }

    RECT itemAnchor(const Item& it) const
    {
        float top = dockTop_ + padTop_ + I_ - it.drawSize;
        return RECT{ viewRect_.left + (LONG)it.drawLeft, viewRect_.top + (LONG)top, viewRect_.left + (LONG)(it.drawLeft + it.drawSize), viewRect_.top + (LONG)(top + it.drawSize) };
    }

    void showItemMenu(Item& it)
    {
        std::vector<ui::MenuItem> m;
        std::wstring id = it.id;
        if (it.kind == Kind::Launchpad)
        {
            ui::MenuItem open;
            open.label = L"Abrir Launchpad";
            open.glyph = L'\uE71D';
            open.action = [] { app::toggleLaunchpad(); };
            m.push_back(open);
            ui::MenuItem rm;
            rm.label = L"Remover do Dock";
            rm.glyph = L'\uE77A';
            rm.action = [] {
                cfg().dockShowLaunchpad = false;
                saveConfigSoon();
                notifyConfigChanged();
            };
            m.push_back(rm);
        }
        else if (it.kind == Kind::Trash)
        {
            ui::MenuItem open;
            open.label = L"Abrir a Lixeira";
            open.glyph = L'\uE838';
            open.action = [] { apps::openPath(L"shell:RecycleBinFolder"); };
            m.push_back(open);
            m.push_back(ui::MenuItem::sep());
            ui::MenuItem empty;
            empty.label = L"Esvaziar Lixeira…";
            empty.glyph = L'\uE74D';
            empty.danger = true;
            empty.disabled = !g_trashFull;
            empty.action = [] {
                ui::confirm(L"Esvaziar a Lixeira?", L"Os itens serão apagados de forma permanente. Essa ação não pode ser desfeita.", L"Esvaziar", true, [] {
                    util::taskWorker().run([] {
                        SHEmptyRecycleBinW(nullptr, nullptr, SHERB_NOCONFIRMATION | SHERB_NOPROGRESSUI);
                        util::post([] {
                            g_trashQuery = false;
                            queryTrash();
                        });
                    });
                });
            };
            m.push_back(empty);
        }
        else
        {
            m.push_back(ui::MenuItem::title(apps::name(id)));
            auto ws = wins::ofApp(id);
            int count = 0;
            for (auto* w : ws)
            {
                if (++count > 9) break;
                ui::MenuItem x;
                x.label = w->title.size() > 54 ? w->title.substr(0, 52) + L"…" : w->title;
                x.glyph = w->minimized ? L'\uE921' : L'\uE7C4';
                x.checked = w->hwnd == wins::active() && !wins::desktopActive();
                HWND h = w->hwnd;
                x.action = [h] { wins::activate(h); };
                m.push_back(x);
            }
            if (!ws.empty()) m.push_back(ui::MenuItem::sep());
            ui::MenuItem nw;
            nw.label = ws.empty() ? L"Abrir" : L"Nova janela";
            nw.glyph = L'\uE8A7';
            nw.action = [id] {
                apps::launch(id);
                dock::bounce(id);
            };
            m.push_back(nw);
            ui::MenuItem pin;
            pin.label = it.pinned ? L"Remover do Dock" : L"Manter no Dock";
            pin.glyph = it.pinned ? L'\uE77A' : L'\uE718';
            bool pinned = it.pinned;
            pin.action = [id, pinned] { dock::setPinned(id, !pinned); };
            m.push_back(pin);
            if (!apps::pathOf(id).empty())
            {
                ui::MenuItem loc;
                loc.label = L"Mostrar no Explorador";
                loc.glyph = L'\uE838';
                loc.action = [id] { apps::openLocation(id); };
                m.push_back(loc);
                ui::MenuItem adm;
                adm.label = L"Abrir como administrador";
                adm.glyph = L'\uE7EF';
                adm.action = [id] { apps::launch(id, true); };
                m.push_back(adm);
            }
            if (!ws.empty())
            {
                m.push_back(ui::MenuItem::sep());
                ui::MenuItem cl;
                cl.label = ws.size() > 1 ? L"Fechar todas as janelas" : L"Fechar janela";
                cl.glyph = L'\uE711';
                cl.danger = true;
                std::vector<HWND> handles;
                for (auto* w : ws) handles.push_back(w->hwnd);
                cl.action = [handles] {
                    for (HWND h : handles) wins::close(h);
                };
                m.push_back(cl);
            }
        }
        ui::showMenu(std::move(m), itemAnchor(it), 1, true, 210);
    }

    void showDockMenu(POINT screen)
    {
        std::vector<ui::MenuItem> m;
        m.push_back(ui::MenuItem::title(L"Ocultar o Dock"));
        const wchar_t* names[3] = { L"Nunca", L"Quando uma janela encostar", L"Sempre" };
        for (int i = 0; i < 3; ++i)
        {
            ui::MenuItem x;
            x.label = names[i];
            x.checked = cfg().dockHide == i;
            x.action = [i] {
                cfg().dockHide = i;
                saveConfigSoon();
                notifyConfigChanged();
            };
            m.push_back(x);
        }
        m.push_back(ui::MenuItem::sep());
        ui::MenuItem mg;
        mg.label = L"Ampliar ao passar o mouse";
        mg.checked = cfg().dockMagnify > 1.01f;
        mg.action = [] {
            cfg().dockMagnify = cfg().dockMagnify > 1.01f ? 1.0f : 1.5f;
            saveConfigSoon();
            notifyConfigChanged();
        };
        m.push_back(mg);
        m.push_back(ui::MenuItem::sep());
        ui::MenuItem prefs;
        prefs.label = L"Preferências do Dock…";
        prefs.glyph = L'\uE713';
        prefs.action = [] { app::openPrefs(2); };
        m.push_back(prefs);
        RECT anchor{ screen.x - 1, viewRect_.top + (LONG)(dockTop_ - 6 * s_), screen.x + 1, viewRect_.top + (LONG)(dockTop_ + H_) };
        ui::showMenu(std::move(m), anchor, 1, true, 230);
    }

    // ------------------------------------------------------------ estado

    HMONITOR mon_;
    std::shared_ptr<bool> alive_;
    RECT monRect_{}, viewRect_{};
    LONG floor_ = 0;        // base do dock (borda de baixo do monitor ou topo da barra do Windows)
    bool reserved_ = false; // espaço reservado na tela (modo "nunca ocultar")
    float s_ = 1, I_ = 48, G_ = 5, P_ = 8, padTop_ = 8, padBottom_ = 10, H_ = 66, M_ = 8, mag_ = 1.5f, overflow_ = 24, labelH_ = 26, sepW_ = 12, dotD_ = 4;
    int iconPx_ = 72;
    float dockTop_ = 0, centerX_ = 0;
    float restLeft_ = 0, restRight_ = 0, bgLeft_ = 0, bgRight_ = 0;
    float mouseX_ = -1e6f, mouseY_ = -1e6f;
    float amount_ = 0;
    bool hovering_ = false, hidden_ = false, fullscreen_ = false, settled_ = false;
    bool hidePending_ = false, revealPending_ = false;
    int hideGen_ = 0;
    bool dragging_ = false;
    Item* dragItem_ = nullptr;
    float dragGrab_ = 0;
    std::wstring pressedId_, hoverId_, labelText_;
    POINT pressPoint_{};
    std::vector<std::unique_ptr<Item>> items_;
    std::vector<std::wstring> runOrder_;
    std::vector<float> scale_, extra_;

    ui::Window view_;
    DockInput input_;
    wuc::ContainerVisual dockRoot_{ nullptr }, itemsLayer_{ nullptr }, dotsLayer_{ nullptr };
    gfx::GlassNode glass_;
    gfx::Surface dotSurf_[2];
    gfx::GlassNode label_;
    gfx::Surface labelSurf_;
    wuc::SpriteVisual labelSprite_{ nullptr };
    float labelW_ = 0;
};

LRESULT DockInput::onMessage(UINT msg, WPARAM wp, LPARAM lp)
{
    auto screenPoint = [&] {
        POINT p{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ClientToScreen(hwnd, &p);
        return p;
    };
    switch (msg)
    {
    case WM_MOUSEMOVE:
        if (!tracking_)
        {
            TRACKMOUSEEVENT t{ sizeof(t), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&t);
            tracking_ = true;
        }
        if (owner) owner->mouseMove(screenPoint(), (wp & MK_LBUTTON) != 0);
        return 0;
    case WM_MOUSELEAVE:
        tracking_ = false;
        if (owner) owner->mouseLeave();
        return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
        SetCapture(hwnd);
        if (owner) owner->mouseDown(screenPoint());
        return 0;
    case WM_LBUTTONUP:
        if (GetCapture() == hwnd) ReleaseCapture();
        if (owner) owner->mouseUp(screenPoint());
        return 0;
    case WM_RBUTTONUP:
        if (owner) owner->rightClick(screenPoint());
        return 0;
    case WM_MBUTTONUP:
        if (owner) owner->middleClick(screenPoint());
        return 0;
    case WM_DOCK_APPBAR:
        if (wp == ABN_POSCHANGED && owner)
            owner->positionReserve();
        else if (wp == ABN_FULLSCREENAPP)
            wins::rescanSoon();
        return 0;
    }
    return ui::Window::onMessage(msg, wp, lp);
}

void queryTrash()
{
    if (g_trashQuery) return;
    g_trashQuery = true;
    util::taskWorker().run([] {
        SHQUERYRBINFO info{ sizeof(info) };
        bool full = SUCCEEDED(SHQueryRecycleBinW(nullptr, &info)) && info.i64NumItems > 0;
        util::post([full] {
            // no máximo uma consulta a cada poucos segundos
            util::after(4000, [] { g_trashQuery = false; });
            if (full == g_trashFull) return;
            g_trashFull = full;
            for (auto& d : g_docks) d->trashChanged();
        });
    });
}

std::wstring signature()
{
    auto& c = cfg();
    std::wstring sig = util::format(L"%d|%d|%.2f|%d|%d", c.dockEnabled ? 1 : 0, c.dockIcon, c.dockMagnify, c.dockAllMonitors ? 1 : 0, app::options().dockLift);
    for (HMONITOR m : app::monitors())
    {
        MONITORINFO mi{ sizeof(mi) };
        GetMonitorInfoW(m, &mi);
        sig += util::format(L"|%p:%d,%d,%d,%d:%.2f:%d", (void*)m, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right, mi.rcMonitor.bottom, ui::scaleForMonitor(m),
                            app::options().dev ? 0 : shell::taskbarInset(m));
    }
    return sig;
}

void rebuild()
{
    g_docks.clear();
    if (!cfg().dockEnabled) return;
    auto mons = app::monitors();
    if (mons.empty()) return;
    if (!cfg().dockAllMonitors) mons.resize(1);
    for (HMONITOR m : mons)
    {
        auto d = std::make_unique<Dock>(m);
        if (d->ok())
        {
            d->applyReserve();
            g_docks.push_back(std::move(d));
        }
    }
}

} // namespace

void refresh()
{
    if (!g_started) return;
    std::wstring sig = signature();
    if (sig != g_signature)
    {
        g_signature = sig;
        rebuild();
        return;
    }
    for (auto& d : g_docks)
    {
        d->applyReserve();
        d->sync();
        d->evaluate();
    }
}

void init()
{
    if (g_started) return;
    g_started = true;
    g_signature = signature();
    rebuild();
    wins::onChanged([] {
        for (auto& d : g_docks)
        {
            d->sync();
            d->evaluate();
        }
    });
    wins::onMoved([] {
        for (auto& d : g_docks) d->evaluate();
    });
    apps::onChanged([] {
        for (auto& d : g_docks) d->sync();
    });
    apps::onIconChanged([] {
        for (auto& d : g_docks) d->redrawIcons();
    });
    onConfigChanged([] { refresh(); });
    gfx::onThemeChanged([] {
        for (auto& d : g_docks) d->themeChanged();
    });
    gfx::onDeviceReset([] {
        for (auto& d : g_docks) d->redrawIcons();
    });
    queryTrash();
}

void shutdown()
{
    g_docks.clear();
    g_started = false;
}

void bounce(const std::wstring& item)
{
    for (auto& d : g_docks) d->bounce(item);
}

bool iconRect(const std::wstring& item, RECT& out)
{
    for (auto& d : g_docks)
        if (d->iconRect(item, out)) return true;
    return false;
}

bool landing(const std::wstring& item, HMONITOR mon, RECT& out)
{
    for (auto& d : g_docks)
        if (d->monitor() == mon && d->landing(item, out)) return true;
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(mon, &mi);
    LONG c = (mi.rcMonitor.left + mi.rcMonitor.right) / 2, k = (LONG)(cfg().dockIcon * ui::scaleForMonitor(mon)) / 2;
    out = RECT{ c - k, mi.rcMonitor.bottom, c + k, mi.rcMonitor.bottom + k * 2 };
    return false;
}

bool isPinned(const std::wstring& item)
{
    auto& pins = cfg().pins;
    return std::find(pins.begin(), pins.end(), item) != pins.end();
}

void setPinned(const std::wstring& item, bool pinned)
{
    auto& pins = cfg().pins;
    auto it = std::find(pins.begin(), pins.end(), item);
    if (pinned && it == pins.end())
        pins.push_back(item);
    else if (!pinned && it != pins.end())
        pins.erase(it);
    else
        return;
    saveConfigSoon();
    notifyConfigChanged();
}

void raise()
{
    for (auto& d : g_docks) d->raise();
}

// Logo depois da instalação o dock fica à mostra por alguns segundos, mesmo com uma
// janela por cima: a pessoa vê onde ele mora antes de ele se recolher sozinho.
void showIntro(unsigned ms)
{
    if (g_intro) return;
    g_intro = true;
    for (auto& d : g_docks) d->evaluate();
    util::after(ms, [] {
        g_intro = false;
        for (auto& d : g_docks) d->evaluate();
    });
}

void setForced(bool on)
{
    if (g_forced == on) return;
    g_forced = on;
    for (auto& d : g_docks)
    {
        d->evaluate();
        if (on) d->raise();
    }
}

void debugHover(int screenX, int offsetY)
{
    for (auto& d : g_docks)
    {
        if (offsetY < 0)
        {
            d->mouseLeave();
            continue;
        }
        MONITORINFO mi{ sizeof(mi) };
        GetMonitorInfoW(d->monitor(), &mi);
        d->mouseMove(POINT{ screenX, mi.rcMonitor.bottom - offsetY }, false);
    }
}

} // namespace dock
