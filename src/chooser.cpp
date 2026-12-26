#include "pch.h"
#include "chooser.h"
#include "apps.h"
#include "gfx.h"
#include "ui.h"
#include "util.h"
#include "wins.h"

namespace chooser {

using gfx::Color;
using ui::ID;
using ui::Rect;

namespace {

class Chooser : public ui::Panel
{
public:
    static constexpr float kPad = 12, kGap = 10, kCard = 216, kThumb = 124, kTitle = 32;

    void toggle(const std::wstring& item, const RECT& anchor)
    {
        if (isOpen())
        {
            bool same = item == item_;
            close();
            if (same) return;
        }
        item_ = item;
        // ordem fixa (a de criação das janelas), para cada uma ficar sempre no mesmo lugar
        cards_.clear();
        for (auto* w : wins::ofApp(item)) cards_.push_back({ w->hwnd });
        std::sort(cards_.begin(), cards_.end(), [](const Card& a, const Card& b) { return a.hwnd < b.hwnd; });
        if (cards_.empty()) return;
        selected_ = -1;
        fade_ = 0;
        RECT wa = ui::monitorRect(MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST), true);
        float sc = ui::scaleForMonitor(MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST));
        most_ = std::clamp((int)(((wa.right - wa.left) / sc - 40) / (kCard + kGap)), 1, 5);
        style.material = gfx::Material::Panel;
        style.radius = 18;
        style.shadow = 36;
        style.openScale = 1; // as miniaturas são desenhadas pelo Windows e não acompanham a escala
        openAnchored(anchor, 1, true, width(), height(), 12);
    }

    void refresh()
    {
        if (!isOpen()) return;
        size_t before = cards_.size();
        std::erase_if(cards_, [](Card& c) {
            if (wins::get(c.hwnd)) return false;
            if (c.thumb) DwmUnregisterThumbnail(c.thumb);
            return true;
        });
        if (cards_.empty()) return close();
        if (before != cards_.size()) resizeContent(width(), height());
        place();
        invalidate();
    }

protected:
    struct Card
    {
        HWND hwnd = nullptr;
        HTHUMBNAIL thumb = nullptr;
    };

    int cols() const { return std::min((int)cards_.size(), most_); }
    int rows() const { return ((int)cards_.size() + cols() - 1) / cols(); }
    float width() const { return 2 * kPad + cols() * kCard + (cols() - 1) * kGap; }
    float height() const { return 2 * kPad + rows() * (kThumb + kTitle) + (rows() - 1) * kGap; }

    Rect cardRect(int i) const
    {
        auto px = [&](float v) { return std::round(v * scale); };
        return Rect{ px(kPad) + (i % cols()) * px(kCard + kGap), px(kPad) + (i / cols()) * px(kThumb + kTitle + kGap), px(kCard), px(kThumb + kTitle) };
    }

    void opened() override
    {
        for (auto& c : cards_)
            if (FAILED(DwmRegisterThumbnail(hwnd, c.hwnd, &c.thumb))) c.thumb = nullptr;
        place();
        ui::addFrameCallback(this, [this](float dt) {
            if (!isOpen()) return false;
            fade_ = std::min(1.f, fade_ + dt / 0.14f);
            place();
            return fade_ < 1;
        });
    }

    void closed() override { drop(); }

    void drop()
    {
        ui::removeFrameCallbacks(this);
        for (auto& c : cards_)
            if (c.thumb) DwmUnregisterThumbnail(c.thumb);
        cards_.clear();
    }

    void place()
    {
        for (int i = 0; i < (int)cards_.size(); ++i)
        {
            auto& c = cards_[i];
            SIZE s{};
            if (!c.thumb || FAILED(DwmQueryThumbnailSourceSize(c.thumb, &s)) || s.cx < 1 || s.cy < 1) continue;
            Rect r = cardRect(i);
            r.h = std::round(kThumb * scale);
            r = r.inset(std::round(8 * scale), std::round(8 * scale));
            float k = std::min({ r.w / s.cx, r.h / s.cy, 1.f });
            float w = s.cx * k, h = s.cy * k, x = originX_ + r.cx() - w / 2, y = originY_ + r.cy() - h / 2;
            DWM_THUMBNAIL_PROPERTIES p{};
            p.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_OPACITY | DWM_TNP_VISIBLE;
            p.rcDestination = { std::lround(x), std::lround(y), std::lround(x + w), std::lround(y + h) };
            p.opacity = (BYTE)std::lround(fade_ * 255);
            p.fVisible = TRUE;
            DwmUpdateThumbnailProperties(c.thumb, &p);
        }
    }

    void pick(int i)
    {
        if (i < 0 || i >= (int)cards_.size()) return;
        HWND h = cards_[i].hwnd;
        closeNoRestore(false);
        wins::activate(h);
    }

    bool onKey(UINT vk, bool, bool, bool) override
    {
        int n = (int)cards_.size();
        if (vk == VK_RETURN) return pick(selected_), true;
        int step = vk == VK_RIGHT || vk == VK_TAB ? 1 : vk == VK_LEFT ? -1 : vk == VK_DOWN ? cols() : vk == VK_UP ? -cols() : 0;
        if (!step || !n) return false;
        selected_ = selected_ < 0 ? (step > 0 ? 0 : n - 1) : std::clamp(selected_ + step, 0, n - 1);
        repaint();
        return true;
    }

    void build(ui::Ui& ui) override
    {
        auto& th = ui.th;
        int chosen = -1;
        HWND shut = nullptr;
        for (int i = 0; i < (int)cards_.size(); ++i)
        {
            const wins::Win* w = wins::get(cards_[i].hwnd);
            if (!w) continue;
            Rect r = cardRect(i);
            uint32_t id = ID("janela", i), closeId = ID("fechar", i);
            Rect bar{ r.x, r.b() - ui.px(kTitle), r.w, ui.px(kTitle) };
            Rect x{ bar.r() - ui.px(30), bar.cy() - ui.px(12), ui.px(24), ui.px(24) };
            if (ui.iconButton(x, closeId, L'\uE711', 9)) shut = w->hwnd;
            bool onClose = ui.over(x);
            if (!onClose && ui.click(r, id)) chosen = i;
            if (!onClose && ui.mclick(r, id)) shut = w->hwnd;
            if (!ui.p) continue;
            bool hot = hotId() == id || hotId() == closeId || selected_ == i;
            ui.round(r, ui.px(12), hot ? th.press : th.tile);
            if (hot) ui.stroke(r, ui.px(12), th.accent, 1.5f);
            float k = ui.px(16);
            auto bmp = apps::icon(item_, (int)k, [this, weak = alive()] {
                if (!weak.expired()) invalidate();
            });
            if (bmp) ui.image(bmp.get(), Rect{ bar.x + ui.px(10), bar.cy() - k / 2, k, k });
            ui.text(w->title, Rect{ bar.x + ui.px(32), bar.y, x.x - bar.x - ui.px(36), bar.h }, 12, w->minimized ? th.text2 : th.text, gfx::Medium);
        }
        if (shut) return wins::close(shut);
        if (chosen >= 0) pick(chosen);
    }

    std::wstring item_;
    std::vector<Card> cards_;
    int selected_ = -1, most_ = 5;
    float fade_ = 0;
};

std::unique_ptr<Chooser> g_chooser;

} // namespace

void toggle(const std::wstring& item, const RECT& anchor)
{
    if (!g_chooser) g_chooser = std::make_unique<Chooser>();
    static bool hooked = false;
    if (!hooked)
    {
        hooked = true;
        wins::onChanged([] {
            if (g_chooser) g_chooser->refresh();
        });
    }
    g_chooser->toggle(item, anchor);
}

bool isOpen() { return g_chooser && g_chooser->isOpen(); }
void close()
{
    if (g_chooser) g_chooser->closeNoRestore();
}
void shutdown() { g_chooser.reset(); }

} // namespace chooser
