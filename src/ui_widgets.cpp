#include "pch.h"
#include "ui.h"
#include "util.h"

namespace ui {

using namespace winrt;

// ---------------------------------------------------------------- TextField

void TextField::set(std::wstring_view s)
{
    text = s;
    caret = anchor = (int)text.size();
    scrollX = 0;
    changed = true;
    blinkStart = util::now();
}

void TextField::eraseSelection()
{
    int a = std::min(caret, anchor), b = std::max(caret, anchor);
    if (b > a) text.erase(a, b - a);
    caret = anchor = a;
}

void TextField::insert(std::wstring_view s)
{
    eraseSelection();
    text.insert((size_t)caret, s);
    caret += (int)s.size();
    anchor = caret;
    changed = true;
}

int TextField::wordLeft(int pos) const
{
    while (pos > 0 && iswspace(text[pos - 1])) --pos;
    while (pos > 0 && !iswspace(text[pos - 1])) --pos;
    return pos;
}

int TextField::wordRight(int pos) const
{
    int n = (int)text.size();
    while (pos < n && !iswspace(text[pos])) ++pos;
    while (pos < n && iswspace(text[pos])) ++pos;
    return pos;
}

bool TextField::onChar(wchar_t ch)
{
    if (ch < 32 || ch == 127) return false;
    insert(std::wstring_view(&ch, 1));
    blinkStart = util::now();
    return true;
}

bool TextField::onKey(UINT vk, bool ctrl, bool shift)
{
    changed = false;
    blinkStart = util::now();
    int n = (int)text.size();
    auto isLow = [&](int i) { return i > 0 && i < n && text[i] >= 0xDC00 && text[i] <= 0xDFFF; };
    auto move = [&](int pos) {
        caret = std::clamp(pos, 0, n);
        if (!shift) anchor = caret;
    };
    switch (vk)
    {
    case VK_LEFT:
        if (!shift && !ctrl && hasSelection())
            move(std::min(caret, anchor));
        else
        {
            int pos = ctrl ? wordLeft(caret) : caret - 1;
            if (isLow(pos)) --pos;
            move(pos);
        }
        return true;
    case VK_RIGHT:
        if (!shift && !ctrl && hasSelection())
            move(std::max(caret, anchor));
        else
        {
            int pos = ctrl ? wordRight(caret) : caret + 1;
            if (isLow(pos)) ++pos;
            move(pos);
        }
        return true;
    case VK_HOME:
        move(0);
        return true;
    case VK_END:
        move(n);
        return true;
    case VK_BACK:
        if (hasSelection())
            eraseSelection();
        else if (caret > 0)
        {
            int from = ctrl ? wordLeft(caret) : caret - 1;
            if (isLow(from)) --from;
            text.erase(from, caret - from);
            caret = anchor = from;
        }
        changed = true;
        return true;
    case VK_DELETE:
        if (hasSelection())
            eraseSelection();
        else if (caret < n)
        {
            int to = ctrl ? wordRight(caret) : caret + 1;
            if (isLow(to)) ++to;
            text.erase(caret, to - caret);
        }
        changed = true;
        return true;
    case 'A':
        if (ctrl)
        {
            anchor = 0;
            caret = n;
            return true;
        }
        break;
    case 'C':
    case 'X':
        if (ctrl)
        {
            if (hasSelection() && OpenClipboard(nullptr))
            {
                int a = std::min(caret, anchor), b = std::max(caret, anchor);
                std::wstring sel = text.substr(a, b - a);
                EmptyClipboard();
                if (HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, (sel.size() + 1) * sizeof(wchar_t)))
                {
                    memcpy(GlobalLock(mem), sel.c_str(), (sel.size() + 1) * sizeof(wchar_t));
                    GlobalUnlock(mem);
                    if (!SetClipboardData(CF_UNICODETEXT, mem)) GlobalFree(mem);
                }
                CloseClipboard();
                if (vk == 'X')
                {
                    eraseSelection();
                    changed = true;
                }
            }
            return true;
        }
        break;
    case 'V':
        if (ctrl)
        {
            if (OpenClipboard(nullptr))
            {
                if (HANDLE data = GetClipboardData(CF_UNICODETEXT))
                {
                    if (auto* str = static_cast<const wchar_t*>(GlobalLock(data)))
                    {
                        std::wstring clean;
                        for (const wchar_t* q = str; *q && clean.size() < 2000; ++q)
                        {
                            if (*q == L'\r') continue;
                            clean.push_back((*q == L'\n' || *q == L'\t') ? L' ' : *q);
                        }
                        GlobalUnlock(data);
                        if (!clean.empty()) insert(clean);
                    }
                }
                CloseClipboard();
            }
            return true;
        }
        break;
    }
    return false;
}

void TextField::draw(Ui& ui, const Rect& r, float sizeDip, int weight, bool focused)
{
    if (!ui.p) return;
    float fpx = sizeDip * ui.s;
    if (text.empty() && !placeholder.empty()) ui.text(placeholder, r, sizeDip, ui.th.text3, weight);
    auto layout = gfx::textLayout(text, Font::Text, fpx, weight, 0, false);
    if (!layout) return;
    DWRITE_TEXT_METRICS m{};
    layout->GetMetrics(&m);
    float cx = 0, cy = 0;
    DWRITE_HIT_TEST_METRICS hm{};
    layout->HitTestTextPosition((UINT32)caret, FALSE, &cx, &cy, &hm);
    if (m.widthIncludingTrailingWhitespace <= r.w)
        scrollX = 0;
    else
    {
        if (cx - scrollX > r.w - 2) scrollX = cx - r.w + 2;
        if (cx - scrollX < 0) scrollX = cx;
        scrollX = std::clamp(scrollX, 0.f, std::max(0.f, m.widthIncludingTrailingWhitespace - r.w + 2));
    }
    float y = std::round(r.y + (r.h - m.height) / 2);
    float x0 = std::round(r.x - scrollX);
    ui.pushClip(r);
    if (hasSelection())
    {
        float ax = 0, ay = 0;
        layout->HitTestTextPosition((UINT32)anchor, FALSE, &ax, &ay, &hm);
        float a = std::min(ax, cx), b = std::max(ax, cx);
        ui.round(Rect{ x0 + a, y, b - a, m.height }, ui.px(3), ui.th.accent.alpha(0.45f));
    }
    ui.p->dc->DrawTextLayout({ x0, y }, layout.get(), ui.p->b(ui.th.text), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
    if (focused && std::fmod(util::now() - blinkStart, 1.06) < 0.53)
        ui.fill(Rect{ std::round(x0 + cx), y + ui.px(1), std::max(1.f, ui.px(1.5f)), m.height - ui.px(2) }, ui.th.accent);
    ui.popClip();
}

// ---------------------------------------------------------------- Menu

namespace {

class Menu : public Panel
{
public:
    std::vector<MenuItem> items;
    int sel = -1;

    void popup(std::vector<MenuItem> list, const RECT& anchor, int align, bool above, float minWidthDip)
    {
        items = std::move(list);
        sel = -1;
        style.material = gfx::Material::Menu;
        style.radius = 12;
        style.shadow = 30;
        style.shadowAlpha = 0.48f;
        POINT c{ (anchor.left + anchor.right) / 2, (anchor.top + anchor.bottom) / 2 };
        float sc = scaleForPoint(c);
        float w = minWidthDip, h = kPad * 2;
        for (auto& it : items)
        {
            h += itemH(it);
            if (it.separator) continue;
            float tw = gfx::measureText(it.label, Font::Text, 13 * sc, it.header ? gfx::Semibold : gfx::Regular).width / sc;
            float extra = 26 + 14; // margens laterais
            if (it.glyph || it.image || it.checked || hasIcons()) extra += 24;
            if (!it.hint.empty()) extra += 28 + gfx::measureText(it.hint, Font::Text, 12 * sc, gfx::Regular).width / sc;
            w = std::max(w, tw + extra);
        }
        w = std::min(w, 460.f);
        openAnchored(anchor, align, above, std::ceil(w), std::ceil(h), 6);
    }

protected:
    static constexpr float kPad = 5;

    bool hasIcons() const
    {
        for (auto& it : items)
            if (it.glyph || it.image || it.checked) return true;
        return false;
    }
    static float itemH(const MenuItem& it) { return it.separator ? 11.f : (it.header ? 24.f : 28.f); }

    void activate(int index)
    {
        if (index < 0 || index >= (int)items.size()) return;
        auto& it = items[index];
        if (it.separator || it.header || it.disabled) return;
        auto action = it.action;
        // menu aberto a partir de uma janela fixa (Preferências): o foco volta para ela
        if (ownerIsPersistent())
            close();
        else
            closeNoRestore();
        if (action) util::post(action);
    }

    void step(int dir)
    {
        int n = (int)items.size();
        if (n == 0) return;
        int i = sel;
        for (int k = 0; k < n; ++k)
        {
            i = (i + dir + n) % n;
            if (i < 0) i = n - 1;
            auto& it = items[i];
            if (!it.separator && !it.header && !it.disabled)
            {
                sel = i;
                break;
            }
        }
        repaint();
    }

    bool onKey(UINT vk, bool, bool, bool) override
    {
        switch (vk)
        {
        case VK_DOWN: step(1); return true;
        case VK_UP: step(sel < 0 ? 0 : -1); return true;
        case VK_RETURN:
        case VK_SPACE: activate(sel); return true;
        }
        return false;
    }

    void onMouseLeave() override
    {
        if (sel != -1)
        {
            sel = -1;
            repaint();
        }
    }

    void build(Ui& ui) override
    {
        bool icons = hasIcons();
        float y = ui.px(kPad);
        float w = (float)surface_.width();
        for (int i = 0; i < (int)items.size(); ++i)
        {
            auto& it = items[i];
            float h = ui.px(itemH(it));
            Rect row{ ui.px(kPad), y, w - ui.px(kPad) * 2, h };
            y += h;
            if (it.separator)
            {
                ui.fill(Rect{ row.x + ui.px(9), std::round(row.cy()), row.w - ui.px(18), 1 }, ui.th.sep);
                continue;
            }
            if (it.header)
            {
                ui.text(it.label, row.inset(ui.px(10), 0), 11.5f, ui.th.text3, gfx::Semibold);
                continue;
            }
            uint32_t id = ID("menu", i);
            if (!it.disabled)
            {
                if (!ui.p && ui.over(row) && sel != i && (ui.in.mx != lastMx_ || ui.in.my != lastMy_)) sel = i;
                if (ui.click(row, id)) activate(i);
            }
            bool on = sel == i && !it.disabled;
            if (on) ui.round(row, ui.px(7), it.danger ? ui.th.danger.alpha(0.92f) : ui.th.accent.alpha(0.94f));
            Color fg = it.disabled ? ui.th.text3 : (on ? Color(1, 1, 1, 1) : (it.danger ? ui.th.danger : ui.th.text));
            Rect inner = row.inset(ui.px(10), 0);
            if (icons)
            {
                Rect ic = inner.cutLeft(ui.px(24));
                Rect box{ ic.x, ic.cy() - ui.px(8), ui.px(16), ui.px(16) };
                if (it.checked)
                    ui.icon(L'\uE73E', box, 12, fg);
                else if (it.image)
                    ui.image(it.image.get(), box, it.disabled ? 0.5f : 1.f);
                else if (it.glyph)
                    ui.icon(it.glyph, box, 13.5f, fg);
            }
            if (!it.hint.empty())
            {
                float hw = ui.textW(it.hint, 12);
                Rect hr = inner.cutRight(hw + ui.px(12));
                ui.text(it.hint, hr, 12, on ? Color(1, 1, 1, 0.8f) : ui.th.text3, gfx::Regular, 2);
            }
            ui.text(it.label, inner, 13, fg);
        }
        if (!ui.p)
        {
            lastMx_ = ui.in.mx;
            lastMy_ = ui.in.my;
        }
    }

    void closed() override { items.clear(); }

    float lastMx_ = -1, lastMy_ = -1;
};

class ConfirmDialog : public Panel
{
public:
    std::wstring title, message, okLabel;
    bool danger = false;
    std::function<void()> onOk;

    void ask()
    {
        style.material = gfx::Material::Panel;
        style.radius = 18;
        style.shadow = 44;
        POINT pt;
        GetCursorPos(&pt);
        HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
        float sc = scaleForMonitor(mon);
        float w = 320;
        float mh = gfx::measureText(message, Font::Text, 13 * sc, gfx::Regular, (w - 48) * sc, true).height / sc;
        openCentered(mon, w, 24 + 26 + 8 + std::ceil(mh) + 22 + 34 + 20, 0.42f);
    }

protected:
    bool onKey(UINT vk, bool, bool, bool) override
    {
        if (vk == VK_RETURN)
        {
            accept();
            return true;
        }
        return false;
    }

    void accept()
    {
        auto fn = onOk;
        closeNoRestore();
        if (fn) util::post(fn);
    }

    void build(Ui& ui) override
    {
        Rect r{ 0, 0, (float)surface_.width(), (float)surface_.height() };
        Rect body = r.inset(ui.px(24), ui.px(22));
        ui.text(title, body.cutTop(ui.px(26)), 15.5f, ui.th.text, gfx::Semibold, 1, 1, Font::Display);
        body.cutTop(ui.px(8));
        Rect buttons = body.cutBottom(ui.px(34));
        ui.text(message, body, 13, ui.th.text2, gfx::Regular, 1, 0, Font::Text, true);
        float bw = (buttons.w - ui.px(10)) / 2;
        if (ui.button(Rect{ buttons.x, buttons.y, bw, buttons.h }, ID("cancel"), L"Cancelar", 0)) close();
        if (ui.button(Rect{ buttons.x + bw + ui.px(10), buttons.y, bw, buttons.h }, ID("ok"), okLabel, danger ? 2 : 1)) accept();
    }

    void closed() override { onOk = nullptr; }
};

class Hint : public Panel
{
public:
    std::wstring text;

    void show(const std::wstring& t, const RECT& anchor, bool above, float maxWidthDip)
    {
        text = t;
        style.material = gfx::Material::Menu;
        style.radius = 8;
        style.shadow = 14;
        style.shadowAlpha = 0.34f;
        style.activate = false;
        style.dismissOnDeactivate = false;
        style.clickThrough = true;
        POINT c{ (anchor.left + anchor.right) / 2, (anchor.top + anchor.bottom) / 2 };
        float sc = scaleForPoint(c);
        float w = std::min(maxWidthDip, std::ceil(gfx::measureText(text, Font::Text, 12.5f * sc, gfx::Medium).width / sc) + 22);
        openAnchored(anchor, 1, above, w, 27, 7);
    }

protected:
    void build(Ui& ui) override
    {
        Rect r{ 0, 0, (float)surface_.width(), (float)surface_.height() };
        ui.text(text, r.inset(ui.px(10), 0), 12.5f, ui.th.text, gfx::Medium, 1, 1);
    }
};

std::unique_ptr<Menu> g_menu;
std::unique_ptr<ConfirmDialog> g_confirm;
std::unique_ptr<Hint> g_hint;

} // namespace

void showHint(const std::wstring& text, const RECT& anchor, bool above, float maxWidthDip)
{
    if (text.empty())
    {
        hideHint();
        return;
    }
    if (!g_hint) g_hint = std::make_unique<Hint>();
    g_hint->show(text, anchor, above, maxWidthDip);
}

void hideHint()
{
    if (g_hint && g_hint->isOpen()) g_hint->close();
}

void showMenu(std::vector<MenuItem> items, const RECT& anchor, int align, bool above, float minWidthDip)
{
    if (!g_menu) g_menu = std::make_unique<Menu>();
    g_menu->popup(std::move(items), anchor, align, above, minWidthDip);
}

void closeMenu()
{
    if (g_menu) g_menu->close();
}

bool menuOpen() { return g_menu && g_menu->isOpen(); }

void confirm(const std::wstring& title, const std::wstring& message, const std::wstring& okLabel, bool danger, std::function<void()> onOk)
{
    if (!g_confirm) g_confirm = std::make_unique<ConfirmDialog>();
    g_confirm->title = title;
    g_confirm->message = message;
    g_confirm->okLabel = okLabel;
    g_confirm->danger = danger;
    g_confirm->onOk = std::move(onOk);
    g_confirm->ask();
}

void shutdownUi()
{
    g_menu.reset();
    g_confirm.reset();
    g_hint.reset();
}

// ---------------------------------------------------------------- ícones próprios

void drawLogo(gfx::Painter& p, const Rect& r, Color main, Color accent)
{
    float u = std::min(r.w, r.h) / 24.f;
    float ox = r.x + (r.w - 24 * u) / 2, oy = r.y + (r.h - 24 * u) / 2;
    auto P = [&](float x, float y) { return D2D1::Point2F(ox + x * u, oy + y * u); };
    auto* factory = gfx::d2dFactory();

    com_ptr<ID2D1PathGeometry> d;
    if (SUCCEEDED(factory->CreatePathGeometry(d.put())))
    {
        com_ptr<ID2D1GeometrySink> sink;
        d->Open(sink.put());
        sink->BeginFigure(P(6.6f, 5.3f), D2D1_FIGURE_BEGIN_HOLLOW);
        sink->AddLine(P(12.0f, 5.3f));
        sink->AddArc(D2D1::ArcSegment(P(12.0f, 18.7f), D2D1::SizeF(6.7f * u, 6.7f * u), 0, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
        sink->AddLine(P(6.6f, 18.7f));
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
        sink->Close();
        p.strokeGeometry(d.get(), main, 3.1f * u, false);
    }
    com_ptr<ID2D1PathGeometry> tri;
    if (SUCCEEDED(factory->CreatePathGeometry(tri.put())))
    {
        com_ptr<ID2D1GeometrySink> sink;
        tri->Open(sink.put());
        sink->BeginFigure(P(5.0f, 8.4f), D2D1_FIGURE_BEGIN_FILLED);
        sink->AddLine(P(10.6f, 12.0f));
        sink->AddLine(P(5.0f, 15.6f));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        sink->Close();
        p.geometry(tri.get(), accent);
    }
}

void drawControlIcon(gfx::Painter& p, const Rect& r, Color col)
{
    float u = std::min(r.w, r.h) / 24.f;
    float ox = r.x + (r.w - 24 * u) / 2, oy = r.y + (r.h - 24 * u) / 2;
    float sw = std::max(1.f, 1.5f * u);
    auto pill = [&](float y, bool right) {
        D2D1_RECT_F rc{ ox + 3.5f * u, oy + y * u, ox + 20.5f * u, oy + (y + 6.2f) * u };
        p.dc->DrawRoundedRectangle(D2D1::RoundedRect(rc, 3.1f * u, 3.1f * u), p.b(col), sw);
        float cx = right ? rc.right - 3.1f * u : rc.left + 3.1f * u;
        p.fillCircle(cx, (rc.top + rc.bottom) / 2, 1.75f * u, col);
    };
    pill(4.6f, false);
    pill(13.2f, true);
}

void drawBattery(gfx::Painter& p, const Rect& r, float level, bool charging, Color col, Color fillCol)
{
    float u = std::min(r.w / 26.f, r.h / 13.f);
    float ox = r.x + (r.w - 26 * u) / 2, oy = r.y + (r.h - 13 * u) / 2;
    D2D1_RECT_F body{ ox + 0.75f, oy + 0.75f, ox + 22.5f * u, oy + 12.25f * u };
    p.dc->DrawRoundedRectangle(D2D1::RoundedRect(body, 3.4f * u, 3.4f * u), p.b(col.fade(0.55f)), std::max(1.f, 1.1f * u));
    p.fillRound(D2D1_RECT_F{ ox + 23.6f * u, oy + 4.3f * u, ox + 25.4f * u, oy + 8.7f * u }, 0.9f * u, col.fade(0.55f));
    float inner = (body.right - body.left) - 3.6f * u;
    float w = std::max(1.5f * u, inner * std::clamp(level, 0.f, 1.f));
    p.fillRound(D2D1_RECT_F{ body.left + 1.8f * u, body.top + 1.8f * u, body.left + 1.8f * u + w, body.bottom - 1.8f * u }, 1.7f * u, fillCol);
    if (charging) p.glyph(L'\uE945', D2D1_RECT_F{ body.left, body.top, body.right, body.bottom }, 9.5f * u, col);
}

} // namespace ui
