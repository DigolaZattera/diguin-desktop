#include "pch.h"
#include "ui.h"
#include "app.h"
#include "util.h"
#include "config.h"

namespace ui {

using namespace winrt;
namespace abi_comp = ABI::Windows::UI::Composition;

static const wchar_t* kClass = L"Diguin2.Window";
static std::unordered_set<Canvas*> g_canvases;
static bool g_testMode = false;

void setTestMode(bool on) { g_testMode = on; }

// ---------------------------------------------------------------- utilidades de monitor

float scaleForMonitor(HMONITOR mon)
{
    if (app::options().scale > 0) return app::options().scale; // testes
    UINT dx = 96, dy = 96;
    if (mon && SUCCEEDED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy)) && dx > 0) return dx / 96.0f;
    return 1.0f;
}

float scaleForPoint(POINT pt) { return scaleForMonitor(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST)); }

RECT monitorRect(HMONITOR mon, bool work)
{
    MONITORINFO mi{ sizeof(mi) };
    if (mon && GetMonitorInfoW(mon, &mi))
    {
        RECT r = work ? mi.rcWork : mi.rcMonitor;
        if (SIZE s = app::options().screen; s.cx > 0) // testes: finge uma tela menor
            r = { mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.left + s.cx, mi.rcMonitor.top + s.cy };
        return r;
    }
    return RECT{ 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
}

bool forceForeground(HWND hwnd)
{
    if (!hwnd) return false;
    SetForegroundWindow(hwnd);
    if (GetForegroundWindow() == hwnd) return true;
    HWND fg = GetForegroundWindow();
    DWORD fgThread = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    DWORD me = GetCurrentThreadId();
    if (fgThread && fgThread != me && AttachThreadInput(fgThread, me, TRUE))
    {
        BringWindowToTop(hwnd);
        SetForegroundWindow(hwnd);
        AttachThreadInput(fgThread, me, FALSE);
    }
    if (GetForegroundWindow() == hwnd) return true;
    SwitchToThisWindow(hwnd, TRUE);
    return GetForegroundWindow() == hwnd;
}

// ---------------------------------------------------------------- Window

Window::Window() : alive_(std::make_shared<bool>(true)) {}

Window::~Window() { destroy(); }

LRESULT CALLBACK Window::wndProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    Window* self = nullptr;
    if (m == WM_NCCREATE)
    {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(l);
        self = static_cast<Window*>(cs->lpCreateParams);
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        if (self) self->hwnd = h;
    }
    else
    {
        self = reinterpret_cast<Window*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    }
    if (self)
    {
        LRESULT r = self->onMessage(m, w, l);
        if (m == WM_NCDESTROY)
        {
            SetWindowLongPtrW(h, GWLP_USERDATA, 0);
            self->hwnd = nullptr;
        }
        return r;
    }
    return DefWindowProcW(h, m, w, l);
}

bool Window::create(DWORD exStyle, DWORD style, const wchar_t* title, const RECT& rc, HWND owner)
{
    static bool registered = false;
    HINSTANCE inst = GetModuleHandleW(nullptr);
    if (!registered)
    {
        WNDCLASSEXW wc{ sizeof(wc) };
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = &Window::wndProc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
        wc.hIconSm = wc.hIcon;
        wc.lpszClassName = kClass;
        RegisterClassExW(&wc);
        registered = true;
    }
    CreateWindowExW(exStyle | WS_EX_NOREDIRECTIONBITMAP, kClass, title, style, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, owner, nullptr, inst, this);
    if (!hwnd) return false;

    BOOL on = TRUE;
    if (FAILED(DwmSetWindowAttribute(hwnd, DWMWA_USE_HOSTBACKDROPBRUSH, &on, sizeof(on))))
    {
        // Windows 10: o host backdrop é habilitado pela política de acento (não documentada)
        struct AccentPolicy { int state; int flags; int color; int animation; };
        struct CompositionAttribute { int attribute; void* data; SIZE_T size; };
        using SetAttr = BOOL(WINAPI*)(HWND, CompositionAttribute*);
        if (auto fn = reinterpret_cast<SetAttr>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetWindowCompositionAttribute")))
        {
            AccentPolicy policy{ 5, 0, 0, 0 };
            CompositionAttribute data{ 19, &policy, sizeof(policy) };
            fn(hwnd, &data);
        }
    }
    int corner = 1; // DWMWCP_DONOTROUND
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
    DwmSetWindowAttribute(hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, &on, sizeof(on));
    COLORREF none = 0xFFFFFFFE; // DWMWA_COLOR_NONE
    DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &none, sizeof(none));

    try
    {
        auto interop = gfx::comp().as<abi_comp::Desktop::ICompositorDesktopInterop>();
        check_hresult(interop->CreateDesktopWindowTarget(hwnd, FALSE, reinterpret_cast<abi_comp::Desktop::IDesktopWindowTarget**>(put_abi(target_))));
        root = gfx::comp().CreateContainerVisual();
        root.RelativeSizeAdjustment({ 1, 1 });
        target_.Root(root);
    }
    catch (...)
    {
        DestroyWindow(hwnd);
        return false;
    }
    scale = scaleForMonitor(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST));
    return true;
}

void Window::destroy()
{
    if (hwnd)
    {
        HWND h = hwnd;
        SetWindowLongPtrW(h, GWLP_USERDATA, 0);
        hwnd = nullptr;
        DestroyWindow(h);
    }
    target_ = nullptr;
    root = nullptr;
}

RECT Window::bounds() const
{
    RECT rc{};
    if (hwnd) GetWindowRect(hwnd, &rc);
    return rc;
}

LRESULT Window::onMessage(UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT:
    {
        // BeginPaint/EndPaint, e não ValidateRect: este último não faz nada em uma janela
        // oculta, e uma janela oculta com área pendente (acontece com as "layered")
        // receberia WM_PAINT sem parar, ocupando um núcleo inteiro do processador.
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEACTIVATE:
        if (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_NOACTIVATE) return MA_NOACTIVATE;
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------- relógio de quadros

static std::thread g_clock;
static HANDLE g_clockWake = nullptr;
static std::atomic<bool> g_clockRun{ false }, g_clockActive{ false }, g_framePending{ false };
static std::vector<Canvas*> g_frameRequests;
static const UINT WM_FRAME = WM_APP + 2;

struct FrameEntry
{
    void* owner;
    uint64_t serial;
    FrameFn fn;
};
static std::vector<FrameEntry> g_frameFns;
static uint64_t g_frameSerial = 0;
static double g_lastFrame = 0;

void initFrameClock()
{
    if (g_clockRun) return;
    g_clockWake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_clockRun = true;
    util::addMessageHook([](UINT m, WPARAM, LPARAM, LRESULT&) {
        if (m != WM_FRAME) return false;
        g_framePending = false;
        runFrames();
        return true;
    });
    g_clock = std::thread([] {
        SetThreadDescription(GetCurrentThread(), L"Diguin frame clock");
        int fast = 0;
        while (g_clockRun)
        {
            WaitForSingleObject(g_clockWake, INFINITE);
            while (g_clockRun && g_clockActive)
            {
                double t0 = util::now();
                HRESULT hr = DwmFlush();
                // se o DWM não estiver sincronizando, evita girar em falso
                fast = (FAILED(hr) || util::now() - t0 < 0.0004) ? fast + 1 : 0;
                if (fast > 3) Sleep(8);
                if (!g_framePending.exchange(true)) PostMessageW(util::messageWindow(), WM_FRAME, 0, 0);
            }
        }
    });
}

void shutdownFrameClock()
{
    if (!g_clockRun) return;
    g_clockRun = false;
    g_clockActive = false;
    SetEvent(g_clockWake);
    if (g_clock.joinable()) g_clock.join();
    CloseHandle(g_clockWake);
    g_clockWake = nullptr;
    g_frameRequests.clear();
    g_frameFns.clear();
}

void addFrameCallback(void* owner, FrameFn fn)
{
    if (!g_clockRun || !fn) return;
    bool replaced = false;
    for (auto& e : g_frameFns)
        if (e.owner == owner)
        {
            e.fn = std::move(fn);
            e.serial = ++g_frameSerial;
            replaced = true;
            break;
        }
    if (!replaced) g_frameFns.push_back({ owner, ++g_frameSerial, std::move(fn) });
    if (!g_clockActive.exchange(true)) SetEvent(g_clockWake);
}

void removeFrameCallbacks(void* owner)
{
    g_frameFns.erase(std::remove_if(g_frameFns.begin(), g_frameFns.end(), [owner](const FrameEntry& e) { return e.owner == owner; }), g_frameFns.end());
}

void runFrames()
{
    double now = util::now();
    double gap = now - g_lastFrame;
    float dt = (gap <= 0 || gap > 0.1) ? (1.f / 120) : (float)std::clamp(gap, 1.0 / 500, 1.0 / 30);
    g_lastFrame = now;

    std::vector<Canvas*> list;
    list.swap(g_frameRequests);
    for (Canvas* c : list)
    {
        if (!g_canvases.count(c) || !c->hwnd) continue;
        c->inFrame_ = true;
        c->logic();
        c->paint();
        c->inFrame_ = false;
    }

    if (!g_frameFns.empty())
    {
        std::vector<std::pair<void*, uint64_t>> order;
        order.reserve(g_frameFns.size());
        for (auto& e : g_frameFns) order.emplace_back(e.owner, e.serial);
        for (auto& [owner, serial] : order)
        {
            FrameFn fn;
            for (auto& e : g_frameFns)
                if (e.owner == owner && e.serial == serial)
                {
                    fn = e.fn;
                    break;
                }
            if (!fn) continue;
            bool keep = fn(dt);
            if (!keep)
                g_frameFns.erase(std::remove_if(g_frameFns.begin(), g_frameFns.end(), [&](const FrameEntry& e) { return e.owner == owner && e.serial == serial; }), g_frameFns.end());
        }
    }
    if (g_frameRequests.empty() && g_frameFns.empty()) g_clockActive = false;
}

// ---------------------------------------------------------------- Canvas

Canvas::~Canvas()
{
    g_canvases.erase(this);
    g_frameRequests.erase(std::remove(g_frameRequests.begin(), g_frameRequests.end(), this), g_frameRequests.end());
}

void Canvas::attachContent(const wuc::ContainerVisual& parent)
{
    g_canvases.insert(this);
    content_ = gfx::comp().CreateSpriteVisual();
    content_.Brush(surface_.brush());
    parent.Children().InsertAtTop(content_);
}

void Canvas::setContentSize(int wPx, int hPx)
{
    surface_.ensure(wPx, hPx);
    if (content_)
    {
        content_.Brush(surface_.brush());
        content_.Size({ (float)surface_.width(), (float)surface_.height() });
    }
}

void Canvas::requestFrame()
{
    if (!g_clockRun) return;
    if (std::find(g_frameRequests.begin(), g_frameRequests.end(), this) == g_frameRequests.end()) g_frameRequests.push_back(this);
    if (!g_clockActive.exchange(true)) SetEvent(g_clockWake);
}

void Canvas::invalidate()
{
    if (invalidPosted_ || !hwnd) return;
    invalidPosted_ = true;
    util::post([this, weak = alive()] {
        if (weak.expired()) return;
        invalidPosted_ = false;
        if (!hwnd) return;
        logic();
        paint();
    });
}

void Canvas::repaint() { paint(); }

void Canvas::logic()
{
    if (!surface_) return;
    Ui ui{ *this, nullptr, scale, gfx::theme(), input_ };
    build(ui);
    hotId_ = ui.newHot;
}

void Canvas::paint()
{
    if (!surface_ || !hwnd) return;
    double t = util::now();
    double d = t - lastPaint_;
    dt_ = (d > 0.1 || d <= 0) ? (1.f / 120) : (float)std::clamp(d, 1.0 / 500, 1.0 / 30);
    lastPaint_ = t;
    surface_.draw([&](gfx::Painter& p) {
        Input in = input_;
        in.pressed = in.released = in.rreleased = in.mreleased = in.dbl = false;
        in.wheel = 0;
        Ui ui{ *this, &p, scale, gfx::theme(), in };
        build(ui);
    });
}

LRESULT Canvas::onMessage(UINT msg, WPARAM wp, LPARAM lp)
{
    auto setPos = [&](LPARAM l) {
        input_.mx = (float)GET_X_LPARAM(l) - originX_;
        input_.my = (float)GET_Y_LPARAM(l) - originY_;
        input_.inside = true;
        input_.shift = GetKeyState(VK_SHIFT) < 0;
        input_.ctrl = GetKeyState(VK_CONTROL) < 0;
    };
    switch (msg)
    {
    case WM_MOUSEMOVE:
    {
        if (!tracking_)
        {
            TRACKMOUSEEVENT t{ sizeof(t), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&t);
            tracking_ = true;
        }
        float ox = input_.mx, oy = input_.my;
        setPos(lp);
        if (ox == input_.mx && oy == input_.my) return 0;
        uint32_t prevHot = hotId_;
        logic();
        if (hotId_ != prevHot || activeId_ != 0) paint();
        return 0;
    }
    case WM_MOUSELEAVE:
        tracking_ = false;
        if (!input_.down && !g_testMode)
        {
            input_.inside = false;
            input_.mx = input_.my = -1e6f;
            logic();
            paint();
            onMouseLeave();
        }
        return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
        setPos(lp);
        SetCapture(hwnd);
        logic(); // atualiza o item sob o ponteiro
        input_.down = true;
        input_.pressed = true;
        input_.dbl = msg == WM_LBUTTONDBLCLK;
        logic();
        input_.pressed = false;
        input_.dbl = false;
        paint();
        return 0;
    case WM_LBUTTONUP:
        setPos(lp);
        // primeiro marca o botão como solto: soltar a captura dispara WM_CAPTURECHANGED,
        // que cancelaria o clique se ainda parecesse pressionado
        input_.down = false;
        input_.released = true;
        if (GetCapture() == hwnd) ReleaseCapture();
        logic();
        input_.released = false;
        activeId_ = 0;
        if (hwnd)
        {
            logic();
            paint();
        }
        return 0;
    case WM_RBUTTONUP:
        setPos(lp);
        logic();
        input_.rreleased = true;
        logic();
        input_.rreleased = false;
        paint();
        return 0;
    case WM_MBUTTONUP:
        setPos(lp);
        logic();
        input_.mreleased = true;
        logic();
        input_.mreleased = false;
        paint();
        return 0;
    case WM_MOUSEWHEEL:
    {
        POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(hwnd, &pt);
        input_.mx = (float)pt.x - originX_;
        input_.my = (float)pt.y - originY_;
        input_.inside = true;
        input_.wheel = GET_WHEEL_DELTA_WPARAM(wp) / 120.0f;
        logic();
        input_.wheel = 0;
        logic();
        paint();
        return 0;
    }
    case WM_CAPTURECHANGED:
        if ((HWND)lp != hwnd && input_.down)
        {
            input_.down = false;
            activeId_ = 0;
            invalidate();
        }
        return 0;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    {
        bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0, alt = GetKeyState(VK_MENU) < 0;
        if (onKey((UINT)wp, ctrl, shift, alt)) return 0;
        break;
    }
    case WM_CHAR:
        if (onChar((wchar_t)wp)) return 0;
        break;
    }
    return Window::onMessage(msg, wp, lp);
}

// ---------------------------------------------------------------- Ui

bool Ui::over(const Rect& r) const
{
    if (!in.inside) return false;
    if (!r.has(in.mx, in.my)) return false;
    for (auto& cl : clips)
        if (!cl.has(in.mx, in.my)) return false;
    return true;
}

bool Ui::hot(const Rect& r, uint32_t id)
{
    if (over(r)) newHot = id;
    return c.hotId_ == id && (c.activeId_ == 0 || c.activeId_ == id);
}

bool Ui::held(uint32_t id) const { return c.activeId_ == id && in.down; }

bool Ui::click(const Rect& r, uint32_t id)
{
    hot(r, id);
    if (p) return false;
    if (in.pressed && c.hotId_ == id && over(r)) c.activeId_ = id;
    return in.released && c.activeId_ == id && over(r);
}

bool Ui::rclick(const Rect& r, uint32_t id)
{
    hot(r, id);
    return !p && in.rreleased && c.hotId_ == id && over(r);
}

bool Ui::mclick(const Rect& r, uint32_t id)
{
    hot(r, id);
    return !p && in.mreleased && c.hotId_ == id && over(r);
}

void Ui::fill(const Rect& r, Color col)
{
    if (p) p->fill(r.d2d(), col);
}
void Ui::round(const Rect& r, float radius, Color col)
{
    if (p) p->fillRound(r.d2d(), radius, col);
}
void Ui::stroke(const Rect& r, float radius, Color col, float width)
{
    if (p) p->strokeRound(r.d2d(), radius, col, width);
}
void Ui::circle(float cx, float cy, float radius, Color col)
{
    if (p) p->fillCircle(cx, cy, radius, col);
}
void Ui::line(float x0, float y0, float x1, float y1, Color col, float width)
{
    if (p) p->line(x0, y0, x1, y1, col, width);
}
void Ui::text(std::wstring_view str, const Rect& r, float sizeDip, Color col, int weight, int ha, int va, Font f, bool wrap)
{
    if (p) p->text(str, r.d2d(), f, sizeDip * s, weight, col, ha, va, wrap);
}
void Ui::icon(wchar_t glyph, const Rect& r, float sizeDip, Color col)
{
    if (p) p->glyph(glyph, r.d2d(), sizeDip * s, col);
}
void Ui::image(ID2D1Bitmap* bmp, const Rect& r, float opacity)
{
    if (p) p->bitmap(bmp, r.d2d(), opacity);
}
void Ui::imageRound(ID2D1Bitmap* bmp, const Rect& r, float radius, float opacity)
{
    if (p) p->bitmapRound(bmp, r.d2d(), radius, opacity);
}

float Ui::textW(std::wstring_view str, float sizeDip, int weight, Font f) const
{
    return std::ceil(gfx::measureText(str, f, sizeDip * s, weight).width);
}

float Ui::textH(std::wstring_view str, float sizeDip, float maxW, int weight) const
{
    return std::ceil(gfx::measureText(str, Font::Text, sizeDip * s, weight, maxW, true).height);
}

void Ui::pushClip(const Rect& r)
{
    clips.push_back(r);
    if (p) p->pushClip(r.d2d());
}

void Ui::popClip()
{
    if (clips.empty()) return;
    clips.pop_back();
    if (p) p->popClip();
}

float Ui::anim(uint32_t id, float target, float speed)
{
    auto it = c.anims_.find(id);
    if (it == c.anims_.end())
    {
        c.anims_[id] = target;
        return target;
    }
    float& v = it->second;
    if (!gfx::motion())
    {
        v = target;
        return v;
    }
    if (!p) return v;
    float d = target - v;
    if (std::fabs(d) > 0.002f)
    {
        v += d * (1.0f - std::exp(-speed * c.dt_));
        c.requestFrame();
    }
    else
    {
        v = target;
    }
    return v;
}

bool Ui::button(const Rect& r, uint32_t id, std::wstring_view label, int style)
{
    bool clicked = click(r, id);
    if (p)
    {
        bool h = c.hotId_ == id;
        bool hd = held(id);
        float t = anim(id, h ? 1.f : 0.f, 20.f);
        Color fg = th.text;
        Color bg = th.field;
        if (style == 1)
        {
            bg = gfx::mix(th.accent, Color(1, 1, 1, 1), 0.10f * t);
            fg = th.onAccent;
            if (hd) bg = gfx::mix(bg, Color(0, 0, 0, 1), 0.12f);
        }
        else if (style == 2)
        {
            bg = gfx::mix(th.danger, Color(1, 1, 1, 1), 0.10f * t);
            fg = Color(1, 1, 1, 1);
            if (hd) bg = gfx::mix(bg, Color(0, 0, 0, 1), 0.12f);
        }
        else
        {
            float base = style == 3 ? 0.0f : th.field.a;
            bg = th.field.alpha(base + 0.07f * t + (hd ? 0.06f : 0.f));
        }
        round(r, std::min(px(9), r.h / 2), bg);
        text(label, r, 13, fg, gfx::Medium, 1, 1);
    }
    return clicked;
}

bool Ui::iconButton(const Rect& r, uint32_t id, wchar_t glyph, float sizeDip, bool on)
{
    bool clicked = click(r, id);
    if (p)
    {
        bool h = c.hotId_ == id;
        float t = anim(id, h ? 1.f : 0.f, 20.f);
        float rad = std::min(r.w, r.h) / 2;
        if (on)
            circle(r.cx(), r.cy(), rad, gfx::mix(th.accent, Color(1, 1, 1, 1), 0.10f * t));
        else
            circle(r.cx(), r.cy(), rad, th.field.alpha(th.field.a + 0.08f * t + (held(id) ? 0.06f : 0.f)));
        icon(glyph, r, sizeDip, on ? th.onAccent : th.text);
    }
    return clicked;
}

bool Ui::toggle(const Rect& r, uint32_t id, bool value)
{
    bool clicked = click(r, id);
    if (p)
    {
        float t = anim(id, value ? 1.f : 0.f, 24.f);
        Color off = th.dark ? Color(1, 1, 1, 0.20f) : Color(0, 0, 0, 0.18f);
        round(r, r.h / 2, gfx::mix(off, th.accent, t));
        float k = r.h - px(4);
        float x = r.x + px(2) + (r.w - k - px(4)) * t;
        circle(x + k / 2, r.cy() + px(0.5f), k / 2, Color(0, 0, 0, 0.18f));
        circle(x + k / 2, r.cy(), k / 2, Color(1, 1, 1, 1));
    }
    return clicked;
}

bool Ui::slider(const Rect& r, uint32_t id, float& value, wchar_t glyph)
{
    hot(r, id);
    bool changed = false;
    float k = r.h;
    if (!p)
    {
        if (in.pressed && c.hotId_ == id && over(r)) c.activeId_ = id;
        if (c.activeId_ == id && (in.down || in.released))
        {
            float t = std::clamp((in.mx - (r.x + k / 2)) / std::max(1.f, r.w - k), 0.f, 1.f);
            if (std::fabs(t - value) > 0.0005f)
            {
                value = t;
                changed = true;
            }
        }
        if (in.wheel != 0 && over(r))
        {
            float t = std::clamp(value + in.wheel * 0.04f, 0.f, 1.f);
            if (t != value)
            {
                value = t;
                changed = true;
            }
        }
    }
    else
    {
        round(r, r.h / 2, th.dark ? Color(1, 1, 1, 0.16f) : Color(0, 0, 0, 0.13f));
        float fillW = k + (r.w - k) * std::clamp(value, 0.f, 1.f);
        Rect f{ r.x, r.y, fillW, r.h };
        round(f, r.h / 2, Color(1, 1, 1, th.dark ? 0.94f : 1.0f));
        float kx = r.x + fillW - k / 2;
        circle(kx, r.cy() + px(0.5f), k / 2 - px(0.5f), Color(0, 0, 0, 0.16f));
        circle(kx, r.cy(), k / 2 - px(1), Color(1, 1, 1, 1));
        if (glyph) icon(glyph, Rect{ r.x + px(3), r.y, k - px(2), r.h }, 13, Color(0, 0, 0, 0.58f));
    }
    return changed;
}

bool Ui::row(const Rect& r, uint32_t id, bool selected, float radiusDip)
{
    bool clicked = click(r, id);
    if (p)
    {
        if (selected)
            round(r, px(radiusDip), th.accent.alpha(0.92f));
        else if (held(id))
            round(r, px(radiusDip), th.press);
        else if (c.hotId_ == id)
            round(r, px(radiusDip), th.hover);
    }
    return clicked;
}

int Ui::segmented(const Rect& r, uint32_t id, const std::vector<std::wstring>& labels, int current)
{
    int n = (int)labels.size();
    if (n <= 0) return current;
    int result = current;
    float segW = (r.w - px(4)) / n;
    if (p)
    {
        round(r, px(8), th.field);
        float t = anim(id, (float)current, 22.f);
        Rect sel{ r.x + px(2) + segW * t, r.y + px(2), segW, r.h - px(4) };
        round(sel, px(6), th.dark ? Color(1, 1, 1, 0.22f) : Color(1, 1, 1, 0.95f));
    }
    for (int i = 0; i < n; ++i)
    {
        Rect seg{ r.x + px(2) + segW * i, r.y, segW, r.h };
        if (click(seg, id + 7919u * (uint32_t)(i + 1))) result = i;
        text(labels[i], seg, 12.5f, i == current ? th.text : th.text2, i == current ? gfx::Semibold : gfx::Regular, 1, 1);
    }
    return result;
}

void Ui::tile(const Rect& r, float radiusDip)
{
    if (!p) return;
    round(r, px(radiusDip), th.tile);
    stroke(r, px(radiusDip), th.tileStroke, 1);
}

float Ui::scroll(const Rect& view, uint32_t id, float contentH, float& offset)
{
    float maxOff = std::max(0.f, contentH - view.h);
    if (!p && in.wheel != 0 && over(view)) offset -= in.wheel * px(64);
    offset = std::clamp(offset, 0.f, maxOff);
    float shown = anim(id, offset, 24.f);
    shown = std::clamp(shown, 0.f, maxOff);
    if (p && maxOff > 0)
    {
        float th_ = std::max(px(28), view.h * view.h / contentH);
        float y = view.y + (view.h - th_) * (shown / maxOff);
        round(Rect{ view.r() - px(5), y, px(3), th_ }, px(1.5f), th.text3);
    }
    return std::round(shown);
}

// ---------------------------------------------------------------- Panel

static std::unordered_map<HWND, Panel*> g_panels;

static Panel* panelFromHwnd(HWND h)
{
    auto it = g_panels.find(h);
    return it == g_panels.end() ? nullptr : it->second;
}

Panel::~Panel()
{
    for (auto it = g_panels.begin(); it != g_panels.end();)
        it = it->second == this ? g_panels.erase(it) : std::next(it);
}

RECT Panel::panelRect() const
{
    return RECT{ (LONG)panelX_, (LONG)panelY_, (LONG)(panelX_ + panelW_), (LONG)(panelY_ + panelH_) };
}

void Panel::openAt(HMONITOR mon, float x, float y, float w, float h, wfn::float2 originFrac)
{
    generation_++;
    closing_ = false;
    monitor_ = mon;
    float sc = scaleForMonitor(mon) * fit_;
    x = std::round(x);
    y = std::round(y);
    w = std::round(w);
    h = std::round(h);
    margin_ = std::round(style.shadow * sc);
    RECT wr{ (LONG)(x - margin_), (LONG)(y - margin_), (LONG)(x + w + margin_), (LONG)(y + h + margin_ * 1.4f) };

    if (!hwnd)
    {
        DWORD ex = (style.appWindow ? WS_EX_APPWINDOW : WS_EX_TOOLWINDOW) | (style.topmost ? WS_EX_TOPMOST : 0) | (style.activate ? 0 : WS_EX_NOACTIVATE);
        if (style.clickThrough) ex |= WS_EX_LAYERED | WS_EX_TRANSPARENT;
        if (!create(ex, WS_POPUP, L"Diguin Desktop", wr)) return;
        if (style.clickThrough) SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
        g_panels[hwnd] = this;
    }
    else
    {
        SetWindowPos(hwnd, style.topmost ? HWND_TOPMOST : HWND_TOP, wr.left, wr.top, wr.right - wr.left, wr.bottom - wr.top, SWP_NOACTIVATE);
    }

    float radiusPx = std::round(style.radius * sc);
    bool rebuild = !glass_.root || scale != sc || glass_.material != style.material || glass_.radius != radiusPx || glass_.shadowSize != margin_;
    scale = sc;
    if (rebuild)
    {
        if (glass_.root) root.Children().Remove(glass_.root);
        glass_.create(style.material, w, h, radiusPx, margin_, style.shadowAlpha);
        root.Children().InsertAtTop(glass_.root);
        attachContent(glass_.body);
    }
    glass_.root.ImplicitAnimations(nullptr);
    glass_.root.Offset({ margin_, margin_, 0 });
    glass_.resize(w, h);
    originX_ = originY_ = margin_;
    panelX_ = x;
    panelY_ = y;
    panelW_ = w;
    panelH_ = h;
    setContentSize((int)w, (int)h);

    input_ = Input{};
    hotId_ = activeId_ = 0;
    open_ = true;
    logic();
    paint();

    glass_.root.CenterPoint({ w * originFrac.x, h * originFrac.y, 0 });
    float from = style.openScale;
    gfx::animVec3From(glass_.root, L"Scale", { from, from, 1 }, { 1, 1, 1 }, from > 1 ? 300 : 240, from > 1 ? gfx::Ease::OutStrong : gfx::Ease::Back);
    gfx::animScalarFrom(glass_.root, L"Opacity", 0.f, 1.f, from > 1 ? 200 : 140, gfx::Ease::Out);

    prevForeground_ = GetForegroundWindow();
    if (prevForeground_ == hwnd) prevForeground_ = nullptr;
    ownerPanel_ = nullptr;
    ownerAlive_.reset();
    if (Panel* owner = panelFromHwnd(prevForeground_); owner && owner != this && owner->isOpen())
    {
        ownerPanel_ = owner;
        ownerAlive_ = owner->alive();
    }
    bool takeFocus = style.activate && !style.quietOpen;
    ShowWindow(hwnd, takeFocus ? SW_SHOW : SW_SHOWNOACTIVATE);
    if (takeFocus)
    {
        bool got = forceForeground(hwnd);
        util::log(L"painel %p aberto em %d,%d %dx%d foco=%d", (void*)hwnd, (int)x, (int)y, (int)w, (int)h, got ? 1 : 0);
    }
    opened();
}

void Panel::openAnchored(const RECT& anchor, int align, bool above, float wDip, float hDip, float gapDip)
{
    POINT center{ (anchor.left + anchor.right) / 2, (anchor.top + anchor.bottom) / 2 };
    HMONITOR mon = MonitorFromPoint(center, MONITOR_DEFAULTTONEAREST);
    float sc = fitScale(mon, wDip, hDip);
    float w = std::round(wDip * sc), h = std::round(hDip * sc), gap = std::round(gapDip * sc);
    float x = align == 0 ? (float)anchor.left : (align == 1 ? (float)center.x - w / 2 : (float)anchor.right - w);
    float y = above ? (float)anchor.top - gap - h : (float)anchor.bottom + gap;
    RECT wa = monitorRect(mon, true);
    float pad = std::round(8 * sc);
    x = std::clamp(x, (float)wa.left + pad, std::max((float)wa.left + pad, (float)wa.right - pad - w));
    y = std::clamp(y, (float)wa.top + pad, std::max((float)wa.top + pad, (float)wa.bottom - pad - h));
    wDip_ = wDip;
    hDip_ = hDip;
    anchoredAbove_ = above;
    float fx = std::clamp(((float)center.x - x) / std::max(1.f, w), 0.f, 1.f);
    openAt(mon, x, y, w, h, { fx, above ? 1.f : 0.f });
}

// Telas pequenas com escala alta (1366x768 a 125%, por exemplo): o painel encolhe por igual
// em vez de deixar botões para fora.
float Panel::fitScale(HMONITOR mon, float wDip, float hDip)
{
    float sc = scaleForMonitor(mon);
    RECT wa = monitorRect(mon, true);
    float pad = 16 * sc;
    float room = std::min(((wa.right - wa.left) - pad) / std::max(1.f, wDip * sc), ((wa.bottom - wa.top) - pad) / std::max(1.f, hDip * sc));
    fit_ = std::clamp(room, 0.5f, 1.f);
    return sc * fit_;
}

void Panel::openCentered(HMONITOR mon, float wDip, float hDip, float yFraction)
{
    if (!mon)
    {
        POINT pt;
        GetCursorPos(&pt);
        mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    }
    float sc = fitScale(mon, wDip, hDip);
    float w = std::round(wDip * sc), h = std::round(hDip * sc);
    RECT wa = monitorRect(mon, true);
    float x = (float)wa.left + ((wa.right - wa.left) - w) / 2;
    float y = (float)wa.top + ((wa.bottom - wa.top) - h) * yFraction;
    wDip_ = wDip;
    hDip_ = hDip;
    anchoredAbove_ = false;
    openAt(mon, x, y, w, h, { 0.5f, 0.5f });
}

void Panel::resizeContent(float wDip, float hDip)
{
    if (!open_ || !hwnd) return;
    if (wDip == wDip_ && hDip == hDip_) return;
    float w = std::round(wDip * scale), h = std::round(hDip * scale);
    float x = panelX_, y = panelY_;
    if (anchoredAbove_) y = panelY_ + panelH_ - h;
    bool grow = w > panelW_ || h > panelH_;
    int gen = generation_;
    auto applyWindow = [this, x, y, w, h] {
        RECT wr{ (LONG)(x - margin_), (LONG)(y - margin_), (LONG)(x + w + margin_), (LONG)(y + h + margin_ * 1.4f) };
        SetWindowPos(hwnd, nullptr, wr.left, wr.top, wr.right - wr.left, wr.bottom - wr.top, SWP_NOACTIVATE | SWP_NOZORDER);
    };
    // janela cresce antes da animação e encolhe depois, para nunca recortar o vidro
    if (grow && !anchoredAbove_)
    {
        RECT wr{ (LONG)(x - margin_), (LONG)(y - margin_), (LONG)(x + std::max(w, panelW_) + margin_), (LONG)(y + std::max(h, panelH_) + margin_ * 1.4f) };
        SetWindowPos(hwnd, nullptr, wr.left, wr.top, wr.right - wr.left, wr.bottom - wr.top, SWP_NOACTIVATE | SWP_NOZORDER);
    }
    if (anchoredAbove_)
    {
        applyWindow();
        glass_.root.ImplicitAnimations(nullptr);
    }
    else
    {
        glass_.root.ImplicitAnimations(gfx::implicit({ { L"Size", '2' } }, 170, gfx::Ease::Out));
        util::after(200, [this, gen, applyWindow, weak = alive()] {
            if (weak.expired() || gen != generation_ || !open_) return;
            applyWindow();
        });
    }
    glass_.resize(w, h);
    panelX_ = x;
    panelY_ = y;
    panelW_ = w;
    panelH_ = h;
    wDip_ = wDip;
    hDip_ = hDip;
    setContentSize((int)w, (int)h);
    logic();
    paint();
}

void Panel::close(bool animate)
{
    if (!open_ || closing_) return;
    closing_ = true;
    int gen = generation_;
    bool wasForeground = GetForegroundWindow() == hwnd;
    auto finish = [this, gen, weak = alive()] {
        if (weak.expired() || gen != generation_) return;
        if (hwnd) ShowWindow(hwnd, SW_HIDE);
        open_ = false;
        closing_ = false;
        closed();
        if (onClosed) onClosed();
    };
    if (animate && gfx::motion() && glass_.root)
    {
        gfx::batch(
            [&] {
                gfx::animScalar(glass_.root, L"Opacity", 0.f, 110, gfx::Ease::Out);
                gfx::animVec3(glass_.root, L"Scale", { 0.975f, 0.975f, 1 }, 110, gfx::Ease::In);
            },
            finish);
    }
    else
    {
        finish();
    }
    bool restored = false;
    if (style.activate && wasForeground && restoreFocus_ && prevForeground_ && IsWindow(prevForeground_) && IsWindowVisible(prevForeground_))
        restored = SetForegroundWindow(prevForeground_) != FALSE;
    if (!restored && ownerPanel_ && !ownerAlive_.expired() && ownerPanel_->style.dismissOnDeactivate)
    {
        // este painel saiu sem devolver o foco: o painel de origem também se fecha,
        // a não ser que o clique tenha sido nele mesmo
        Panel* owner = ownerPanel_;
        util::post([owner, weak = ownerAlive_] {
            if (weak.expired() || !owner->isOpen()) return;
            if (GetForegroundWindow() != owner->hwnd) owner->closeNoRestore();
        });
    }
    ownerPanel_ = nullptr;
    ownerAlive_.reset();
    restoreFocus_ = true;
}

LRESULT Panel::onMessage(UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE && open_ && !closing_ && style.dismissOnDeactivate)
        {
            // um menu ou diálogo aberto a partir deste painel não o fecha
            Panel* other = panelFromHwnd((HWND)lp);
            if (other && other != this && other->ownerPanel_ == this) break;
            {
                wchar_t cls[64]{};
                if (lp) GetClassNameW((HWND)lp, cls, 64);
                util::log(L"painel %p perdeu o foco para %p (%s)", (void*)hwnd, (void*)lp, cls);
            }
            restoreFocus_ = false;
            close();
        }
        break;
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
    {
        // clique na margem de sombra (fora do vidro) fecha o painel
        float x = (float)GET_X_LPARAM(lp), y = (float)GET_Y_LPARAM(lp);
        if (open_ && style.dismissOnDeactivate && (x < margin_ || y < margin_ || x >= margin_ + panelW_ || y >= margin_ + panelH_))
        {
            close();
            return 0;
        }
        break;
    }
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE)
        {
            bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0, alt = GetKeyState(VK_MENU) < 0;
            if (!onKey(VK_ESCAPE, ctrl, shift, alt)) close();
            return 0;
        }
        break;
    case WM_CLOSE:
        close();
        return 0;
    }
    return Canvas::onMessage(msg, wp, lp);
}

} // namespace ui
