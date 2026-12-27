#include "pch.h"
#include "winanim.h"
#include "apps.h"
#include "config.h"
#include "dock.h"
#include "gfx.h"
#include "ui.h"
#include "util.h"
#include <timeapi.h>
#pragma comment(lib, "winmm.lib")

#include <servprov.h>

namespace winanim {

using namespace winrt;
namespace wuc = Windows::UI::Composition;
namespace wfn = Windows::Foundation::Numerics;

namespace {

// ================================================================ esconder a janela real

// Enquanto a animação de abrir acontece, a janela de verdade precisa ficar fora da vista.
// O Explorer sabe esconder uma janela sem alterar nada nela (é como ele faz as áreas de
// trabalho virtuais); a interface não é documentada, então tudo aqui é opcional: se
// falhar, a animação acontece por cima da janela.
struct __declspec(uuid("372E1D3B-38D3-42E4-A15B-8AB2B178F513")) IApplicationView : ::IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE SetFocus() = 0;
    virtual HRESULT STDMETHODCALLTYPE SwitchTo() = 0;
    virtual HRESULT STDMETHODCALLTYPE TryInvokeBack(void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetThumbnailWindow(HWND*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMonitor(void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetVisibility(int*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetCloak(int type, int flags) = 0;
};
struct __declspec(uuid("1841C6D7-4F9D-42C0-AF41-8747538F10E5")) IApplicationViewCollection : ::IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetViews(void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetViewsByZOrder(void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetViewsByAppUserModelId(LPCWSTR, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetViewForHwnd(HWND, IApplicationView**) = 0;
};

const wchar_t* kHiddenProp = L"DiguinDesktop.Oculta";
com_ptr<IApplicationViewCollection> g_views;

HRESULT connectViews(com_ptr<IApplicationViewCollection>& views)
{
    static const CLSID kShell = { 0xC2F03A33, 0x21F5, 0x47FA, { 0xB4, 0xBB, 0x15, 0x63, 0x62, 0xA2, 0xF2, 0x39 } };
    com_ptr<::IServiceProvider> sp;
    HRESULT hr = CoCreateInstance(kShell, nullptr, CLSCTX_LOCAL_SERVER, __uuidof(::IServiceProvider), sp.put_void());
    return FAILED(hr) ? hr : sp->QueryService(__uuidof(IApplicationViewCollection), __uuidof(IApplicationViewCollection), views.put_void());
}

bool cloak(HWND h, bool on)
{
    for (int attempt = 0; attempt < 2; ++attempt)
    {
        if (!g_views && FAILED(connectViews(g_views))) return false;
        com_ptr<IApplicationView> view;
        HRESULT hr = g_views->GetViewForHwnd(h, view.put());
        if (SUCCEEDED(hr) && view) return SUCCEEDED(view->SetCloak(1, on ? 2 : 0));
        // o Explorer reiniciou: refaz a ligação uma vez
        if (hr != HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE) && hr != RPC_E_DISCONNECTED && hr != CO_E_OBJNOTCONNECTED) return false;
        g_views = nullptr;
    }
    return false;
}

std::unordered_set<HWND> g_hidden;

// Janelas de programas abertos como administrador (Gerenciador de Tarefas) não aceitam a
// marca nem deixam calar a animação do Windows; esconder, porém, funciona. A marca delas
// vai para um arquivo.
bool locked(HWND h)
{
    if (!SetPropW(h, L"DiguinDesktop.Alcance", reinterpret_cast<HANDLE>(1))) return true;
    RemovePropW(h, L"DiguinDesktop.Alcance");
    return false;
}

std::unordered_set<HWND> g_lockedHidden;

std::wstring lockedFile() { return util::dataDir() + L"\\ocultas.txt"; }

bool writeLocked()
{
    if (g_lockedHidden.empty())
    {
        DeleteFileW(lockedFile().c_str());
        return true;
    }
    std::string text;
    for (HWND h : g_lockedHidden) text += std::to_string(reinterpret_cast<uintptr_t>(h)) + "\n";
    HANDLE f = CreateFileW(lockedFile().c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD n = 0;
    bool ok = WriteFile(f, text.data(), (DWORD)text.size(), &n, nullptr) && n == text.size();
    CloseHandle(f);
    return ok;
}

void recoverLocked()
{
    HANDLE f = CreateFileW(lockedFile().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    char buf[1024]{};
    DWORD n = 0;
    ReadFile(f, buf, sizeof(buf) - 1, &n, nullptr);
    CloseHandle(f);
    for (char* p = buf; *p;)
    {
        char* end = nullptr;
        HWND h = reinterpret_cast<HWND>((uintptr_t)strtoull(p, &end, 10));
        if (end == p) break;
        if (h && IsWindow(h)) cloak(h, false);
        p = *end ? end + 1 : end;
    }
    DeleteFileW(lockedFile().c_str());
}

// Atenção: a conversa com o Explorer deixa outros avisos passarem no meio, e eles podem
// mudar a lista de janelas e de voos. Depois de chamar, pegue os ponteiros de novo.
// Só a marca de "escondida por nós"; quem esconde é o vigia.
bool claim(HWND h)
{
    if (g_hidden.count(h)) return false;
    if (!SetPropW(h, kHiddenProp, reinterpret_cast<HANDLE>(1)))
    {
        g_lockedHidden.insert(h);
        if (!writeLocked())
        {
            g_lockedHidden.erase(h);
            return false;
        }
    }
    g_hidden.insert(h);
    return true;
}

bool hide(HWND h)
{
    if (g_hidden.count(h)) return true;
    // a marca fica na janela: se cairmos agora, a próxima execução sabe o que devolver
    if (!SetPropW(h, kHiddenProp, reinterpret_cast<HANDLE>(1)))
    {
        g_lockedHidden.insert(h);
        if (!writeLocked() || !cloak(h, true))
        {
            g_lockedHidden.erase(h);
            writeLocked();
            return false;
        }
        g_hidden.insert(h);
        return true;
    }
    if (!cloak(h, true))
    {
        RemovePropW(h, kHiddenProp);
        return false;
    }
    g_hidden.insert(h);
    return true;
}

// Uma janela nova precisa ser escondida antes de ser vista, e isso é questão de milissegundos: o
// Explorador demora a cadastrá-la, às vezes a mostra de volta logo depois, e os navegadores a soltam
// quando querem. Um fio só para isso acompanha cada uma. Regra: se ela já foi vista, não se esconde
// mais, porque sumir e voltar é justamente a piscada.
class Catcher
{
public:
    enum Result { Caught, Seen, Stuck }; // segura; já à vista, não mexemos; escondida e o app não a soltou
    using Done = std::function<void(Result, int recloaks)>;

    void add(HWND h, double shownAt, Done done)
    {
        DWORD state = stateOf(h);
        std::lock_guard lock(m_);
        items_.push_back({ h, shownAt, (state & DWM_CLOAKED_APP) != 0, false, 0, 0, std::move(done), nullptr });
        wake_.notify_all();
    }
    void start()
    {
        if (!thread_.joinable()) thread_ = std::thread([this] { loop(); });
    }
    // depois disto o vigia não toca mais na janela
    void drop(HWND h)
    {
        std::lock_guard lock(m_);
        std::erase_if(items_, [h](const Item& i) { return i.h == h; });
    }
    void stop()
    {
        {
            std::lock_guard lock(m_);
            items_.clear();
            quit_ = true;
        }
        wake_.notify_all();
        if (thread_.joinable()) thread_.join();
        quit_ = false;
    }

private:
    struct Item
    {
        HWND h;
        double shownAt;
        bool born;   // o app a criou escondida
        bool cloaked;
        double since;
        int again;
        Done done;
        com_ptr<IApplicationView> view;
    };
    static DWORD stateOf(HWND h)
    {
        DWORD state = 0;
        DwmGetWindowAttribute(h, DWMWA_CLOAKED, &state, sizeof(state));
        return state;
    }
    void finish(Item& i, Result res)
    {
        if (!i.done) return;
        util::post([done = std::move(i.done), res, again = i.again] { done(res, again); });
        i.done = nullptr;
    }
    // falso: terminou com esta janela
    bool step(Item& i, com_ptr<IApplicationViewCollection>& views)
    {
        double now = util::now();
        if (!IsWindow(i.h) || !IsWindowVisible(i.h)) return finish(i, Seen), false;
        DWORD state = stateOf(i.h);
        if (!i.cloaked)
        {
            bool visible = !state;
            if (visible && (i.born || now - i.shownAt > kUnseen)) return finish(i, Seen), false;
            if (now - i.shownAt > 4) return finish(i, Seen), false;
            if (!i.born && now - i.shownAt < kSettled) return true;
            if (!i.view)
            {
                if (!views && FAILED(connectViews(views))) return true;
                HRESULT hr = views->GetViewForHwnd(i.h, i.view.put());
                if (hr == HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE) || hr == RPC_E_DISCONNECTED || hr == CO_E_OBJNOTCONNECTED) views = nullptr; // o Explorador reiniciou
                if (FAILED(hr) || !i.view) return true;
            }
            // pode ter aparecido enquanto o Explorador respondia
            if (i.born && !(stateOf(i.h) & DWM_CLOAKED_APP)) return finish(i, Seen), false;
            if (FAILED(i.view->SetCloak(1, 2)))
            {
                i.view = nullptr;
                return true;
            }
            i.cloaked = true;
            i.since = now;
            if (!i.born) finish(i, Caught);
            return true;
        }
        if (!(state & DWM_CLOAKED_SHELL))
        {
            ++i.again;
            i.view->SetCloak(1, 2);
        }
        if (i.born && !(state & DWM_CLOAKED_APP)) finish(i, Caught); // o app a soltou: pode animar
        if (i.done) return now - i.since < 4 || (finish(i, Stuck), false);
        return now - i.since < 0.06;
    }
    void loop()
    {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
        com_ptr<IApplicationViewCollection> views;
        connectViews(views); // já ligado quando a primeira janela abrir
        std::unique_lock lock(m_);
        bool fast = false;
        while (!quit_)
        {
            if (items_.empty())
            {
                if (std::exchange(fast, false)) timeEndPeriod(1);
                wake_.wait(lock, [this] { return quit_ || !items_.empty(); });
                continue;
            }
            if (!std::exchange(fast, true)) timeBeginPeriod(1);
            std::erase_if(items_, [&](Item& i) { return !step(i, views); });
            lock.unlock();
            Sleep(1);
            lock.lock();
        }
        if (fast) timeEndPeriod(1);
        views = nullptr;
        lock.unlock();
        CoUninitialize();
    }
    // Medido: o Windows cria a janela transparente e ela só começa a aparecer de 50 a 100 ms depois. Nos
    // primeiros instantes o Explorador ainda a cadastra e desfaria o nosso esconder, já opaca.
    static constexpr double kSettled = 0.025;
    static constexpr double kUnseen = 0.045;
    std::mutex m_;
    std::condition_variable wake_;
    std::vector<Item> items_;
    std::thread thread_;
    bool quit_ = false;
};
Catcher& g_catcher = *new Catcher; // nunca destruído: o fio pode estar vivo na saída

// Marcada, mas nunca escondida.
void unclaim(HWND h)
{
    if (!g_hidden.erase(h)) return;
    g_catcher.drop(h);
    RemovePropW(h, kHiddenProp);
    if (g_lockedHidden.erase(h)) writeLocked();
}

void unhide(HWND h)
{
    if (!g_hidden.erase(h)) return;
    g_catcher.drop(h);
    bool back = !IsWindow(h) || cloak(h, false);
    if (back) RemovePropW(h, kHiddenProp);
    if (back && g_lockedHidden.erase(h)) writeLocked();
}

// Ao fechar, a janela ainda existe por alguns milésimos depois de sumir, e é aí que o
// Windows começa a desbotá-la. Nas de administrador essa animação só some se a janela for
// escondida nesse intervalo, então a ligação com ela já fica pronta antes.
struct KnownView
{
    HWND hwnd = nullptr;
    com_ptr<IApplicationView> view;
};
KnownView g_known;

void know(HWND h)
{
    if (!h || g_known.hwnd == h || !IsWindow(h) || !locked(h)) return;
    com_ptr<IApplicationView> view;
    if (!g_views && !cloak(h, false)) return;
    if (!g_views || FAILED(g_views->GetViewForHwnd(h, view.put())) || !view) return;
    g_known = { h, view };
}

void hideClosing(HWND h)
{
    if (g_known.hwnd != h) return;
    KnownView k = std::move(g_known);
    g_known = {};
    if (!k.view || !IsWindow(h) || FAILED(k.view->SetCloak(1, 2))) return;
    if (!IsWindow(h)) return;
    // pode só ter ido para a bandeja: nesse caso volta a poder aparecer
    g_lockedHidden.insert(h);
    writeLocked();
    util::after(450, [h, k] {
        if (IsWindow(h)) k.view->SetCloak(1, 0);
        if (g_lockedHidden.erase(h)) writeLocked();
    });
}

// ---------------------------------------------------------------- animação do próprio Windows

// O Windows tem animações dele para estas janelas; calamos só enquanto a nossa acontece.
std::unordered_map<HWND, double> g_muted;

void setMute(HWND h, bool on)
{
    BOOL v = on;
    DwmSetWindowAttribute(h, DWMWA_TRANSITIONS_FORCEDISABLED, &v, sizeof(v));
}

void unmute(HWND h)
{
    if (g_muted.erase(h) && IsWindow(h)) setMute(h, false);
}

void mute(HWND h, int ms)
{
    double until = util::now() + ms / 1000.0;
    auto [it, fresh] = g_muted.emplace(h, until);
    if (!fresh) it->second = std::max(it->second, until);
    setMute(h, true);
    util::after(ms + 20, [h] {
        auto it = g_muted.find(h);
        if (it == g_muted.end() || util::now() < it->second) return;
        g_muted.erase(it);
        if (IsWindow(h)) setMute(h, false);
    });
}

// ================================================================ geometria e curvas

RECT monitorOf(const RECT& r)
{
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), &mi);
    return mi.rcMonitor;
}

// Janelas com moldura própria (League of Legends) o Windows não anima.
bool animatedByWindows(HWND h) { return (GetWindowLongPtrW(h, GWL_STYLE) & WS_CAPTION) == WS_CAPTION; }

bool rounded(HWND h) { return animatedByWindows(h) && !IsZoomed(h); }

RECT frameOf(HWND h)
{
    RECT r{};
    if (FAILED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r))) || IsRectEmpty(&r)) GetWindowRect(h, &r);
    return r;
}

bool worthIt(const RECT& r)
{
    if (r.right - r.left < 160 || r.bottom - r.top < 100) return false;
    HMONITOR mon = MonitorFromRect(&r, MONITOR_DEFAULTTONULL);
    return mon && !wins::gameOn(mon);
}

bool coversAll(HWND h, const RECT& r)
{
    if (animatedByWindows(h)) return false;
    RECT m = monitorOf(r);
    return r.left <= m.left && r.top <= m.top && r.right >= m.right && r.bottom >= m.bottom;
}

float smooth(float a, float b, float x)
{
    x = std::clamp((x - a) / (b - a), 0.f, 1.f);
    return x * x * (3 - 2 * x);
}

struct Curve
{
    float x1, y1, x2, y2;
    float at(float x) const
    {
        auto f = [](float a, float b, float t) { return ((1 - 3 * b + 3 * a) * t + (3 * b - 6 * a)) * t * t + 3 * a * t; };
        float lo = 0, hi = 1, t = x;
        for (int i = 0; i < 18; ++i)
        {
            (f(x1, x2, t) < x ? lo : hi) = t;
            t = (lo + hi) / 2;
        }
        return f(y1, y2, t);
    }
    wuc::CompositionEasingFunction wuc() const { return gfx::comp().CreateCubicBezierEasingFunction({ x1, y1 }, { x2, y2 }); }
};
// sair do ícone: dá para ver pequenina, cresce e pousa macio · ir para ele: ganha velocidade e entra
constexpr Curve kEmerge{ 0.34f, 0.14f, 0.16f, 1.0f };
constexpr Curve kDive{ 0.50f, 0.02f, 0.38f, 1.0f };
constexpr Curve kSink{ 0.42f, 0.0f, 0.70f, 0.75f };
constexpr Curve kZoom{ 0.30f, 0.12f, 0.14f, 1.0f };
constexpr int kZoomMs = 340;
constexpr int kEmergeMs = 440, kDiveMs = 340, kSinkMs = 300;
constexpr float kDepth = 0.10f; // tamanho final de quem "entra na tela"

// ================================================================ voo

class Flight : public ui::Window
{
public:
    HWND src = nullptr;
    RECT rect{};         // onde a janela está (ou estava)
    bool flying = false; // falso: retrato guardado, esperando atrás da janela
    bool dead = false;
    double born = util::now();
    std::wstring app;

    ~Flight() override
    {
        ui::removeFrameCallbacks(this);
        if (thumb_) DwmUnregisterThumbnail(thumb_);
    }

    bool begin(HWND window, const RECT& where, const std::wstring& appId, int corners)
    {
        src = window;
        rect = where;
        app = appId;
        mon_ = monitorOf(where);
        if (!create(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT, WS_POPUP, L"Diguin Motion", mon_)) return false;
        SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
        bool square = corners >= 0 ? !corners : !rounded(window);
        radius_ = square ? 0 : 8 * scale;
        // o conjunto tem o tamanho real da janela e é encolhido por escala: a imagem nunca deforma
        body_ = gfx::comp().CreateContainerVisual();
        shadow_ = gfx::comp().CreateSpriteVisual();
        pad_ = std::round(34 * scale);
        shadow_.Brush(gfx::shadowBrush(std::max(radius_, 2 * scale), pad_, 0.50f));
        body_.Children().InsertAtBottom(shadow_);
        root.Children().InsertAtTop(body_);
        layout();
        return true;
    }

    // retrato: serve para o que já não existe mais (fechar) ou está saindo (minimizar)
    bool useSnapshot(const gfx::Pixels& px)
    {
        auto bmp = gfx::bitmapFromPixels(px);
        if (!bmp) return false;
        surface_.ensure(px.w, px.h);
        if (!surface_.draw([&](gfx::Painter& p) { p.bitmap(bmp.get(), D2D1::RectF(0, 0, (float)px.w, (float)px.h)); })) return false;
        auto brush = surface_.brush();
        brush.Stretch(wuc::CompositionStretch::Fill);
        picture_ = gfx::comp().CreateSpriteVisual();
        picture_.Brush(brush);
        round_ = gfx::comp().CreateRoundedRectangleGeometry();
        round_.CornerRadius({ radius_, radius_ });
        picture_.Clip(gfx::comp().CreateGeometricClip(round_));
        body_.Children().InsertAtTop(picture_);
        layout();
        return true;
    }
    // imagem viva, mantida pelo próprio Windows (existe até com a janela minimizada ou escondida)
    bool useThumbnail()
    {
        if (FAILED(DwmRegisterThumbnail(hwnd, src, &thumb_))) thumb_ = nullptr;
        SIZE s{};
        if (thumb_ && (FAILED(DwmQueryThumbnailSourceSize(thumb_, &s)) || s.cx < 60 || s.cy < 60))
        {
            DwmUnregisterThumbnail(thumb_);
            thumb_ = nullptr;
        }
        return thumb_ != nullptr;
    }

    // troca a imagem viva por uma foto dela mesma, já pousada: vira uma capa parada
    void freeze()
    {
        if (!thumb_) return;
        DwmUnregisterThumbnail(thumb_);
        thumb_ = nullptr;
    }

    void toIcon()
    {
        RECT t{};
        HMONITOR mon = MonitorFromRect(&rect, MONITOR_DEFAULTTONEAREST);
        exact_ = dock::landing(app, mon, t);
        end_ = { (t.left + t.right) / 2.f - mon_.left, (t.top + t.bottom) / 2.f - mon_.top };
        endScale_ = std::max(0.02f, (float)(t.right - t.left) / std::max(1.f, w_));
    }
    void toMiddle()
    {
        end_ = home_;
        endScale_ = kDepth;
    }
    bool exact() const { return exact_; }

    void waitBehind()
    {
        still(1);
        SetWindowPos(hwnd, src, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    void front()
    {
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        dock::raise(); // passa por trás do Dock
    }
    void still(float opacity) { place(0, opacity); }

    // retrato: quem anima é o compositor do Windows, no ritmo do monitor
    void leave(int ms, const Curve& c, float fadeFrom)
    {
        flying = true;
        front();
        auto& comp = gfx::comp();
        wfn::float3 from{ home_.x - w_ / 2, home_.y - h_ / 2, 0 }, to{ end_.x - w_ * endScale_ / 2, end_.y - h_ * endScale_ / 2, 0 };
        auto ease = c.wuc();
        auto span = std::chrono::milliseconds(ms);
        auto move = comp.CreateVector3KeyFrameAnimation();
        move.InsertKeyFrame(0, from);
        move.InsertKeyFrame(1, to, ease);
        move.Duration(span);
        auto size = comp.CreateVector3KeyFrameAnimation();
        size.InsertKeyFrame(0, { 1, 1, 1 });
        size.InsertKeyFrame(1, { endScale_, endScale_, 1 }, ease);
        size.Duration(span);
        auto fade = comp.CreateScalarKeyFrameAnimation();
        auto line = comp.CreateLinearEasingFunction();
        fade.InsertKeyFrame(0, 1.f);
        fade.InsertKeyFrame(fadeFrom, 1.f, line);
        fade.InsertKeyFrame(1, 0.f, line);
        fade.Duration(span);
        body_.StartAnimation(L"Offset", move);
        body_.StartAnimation(L"Scale", size);
        body_.StartAnimation(L"Opacity", fade);
        util::after(ms + 40, [this, w = alive()] {
            if (!w.expired()) finish();
        });
    }

    // imagem viva: o quadro é posicionado por nós a cada atualização da tela
    void run(bool emerging, int ms, const Curve& c, std::function<void()> arrived)
    {
        flying = true;
        arrived_ = std::move(arrived);
        start_ = 0;
        frames_ = 0;
        place(emerging ? 1.f : 0.f, emerging ? 0.f : 1.f);
        front();
        ui::addFrameCallback(this, [=, this](float) {
            double now = util::now();
            if (start_ == 0) start_ = now;
            ++frames_;
            float p = std::min(1.f, (float)((now - start_) * 1000 / ms));
            if (wins::playing()) p = 1; // um jogo tomou a tela: sai da frente já
            if (follow)
            {
                if (!IsWindow(src) || !IsWindowVisible(src))
                {
                    finish();
                    return false;
                }
                RECT r = frameOf(src); // o app pode se reposicionar enquanto abre
                if (!IsIconic(src) && !IsRectEmpty(&r) && !EqualRect(&r, &rect) && EqualRect2(monitorOf(r), mon_))
                {
                    float old = w_;
                    bool middle = end_.x == home_.x && end_.y == home_.y;
                    rect = r;
                    layout();
                    if (middle)
                        end_ = home_;
                    else
                        endScale_ *= old / std::max(1.f, w_);
                }
            }
            float e = c.at(p);
            if (emerging)
                place(1 - e, smooth(0.f, 0.14f, p));
            else
                place(e, 1 - smooth(0.70f, 1.f, p));
            if (p < 1) return true;
            util::log(L"animação: %d quadros em %d ms", frames_, (int)((now - start_) * 1000));
            if (arrived_)
            {
                auto fn = std::move(arrived_);
                arrived_ = nullptr;
                util::post(fn);
            }
            else
                finish();
            return false;
        });
    }

    // De um tamanho a outro. As proporções mudam, então a imagem é recortada em vez de
    // esticada: ela cresce por igual e o que falta vai sendo revelado.
    void morph(const RECT& from, const RECT& to, bool growing, int ms, const Curve& c, std::function<void()> arrived)
    {
        flying = true;
        rect = to;
        layout();
        arrived_ = std::move(arrived);
        start_ = 0;
        frames_ = 0;
        SIZE full{ to.right - to.left, to.bottom - to.top };
        DwmQueryThumbnailSourceSize(thumb_, &full);
        float soft = 8 * scale;
        if (picture_)
        {
            auto brush = surface_.brush();
            brush.Stretch(wuc::CompositionStretch::UniformToFill);
            brush.HorizontalAlignmentRatio(0);
            brush.VerticalAlignmentRatio(0);
        }
        auto step = [=, this](float p) {
            float e = c.at(p), in = picture_ ? smooth(0.f, 0.42f, p) : 1.f;
            auto mix = [e](LONG a, LONG b) { return a + (b - a) * e; };
            float l = mix(from.left, to.left) - mon_.left, t = mix(from.top, to.top) - mon_.top;
            float r = mix(from.right, to.right) - mon_.left, b = mix(from.bottom, to.bottom) - mon_.top;
            float w = r - l, h = b - t;
            body_.Offset({ l, t, 0 });
            body_.Scale({ 1, 1, 1 });
            body_.Opacity(1);
            body_.Size({ w, h });
            shadow_.Size({ w + pad_ * 2, h + pad_ * 2 });
            if (picture_)
            {
                picture_.Size({ w, h });
                picture_.Opacity(1 - smooth(0.42f, 0.60f, p));
                round_.Size({ w, h });
                float k = soft * (growing ? 1 - e : e);
                round_.CornerRadius({ k, k });
            }
            float s = std::max(w / std::max(1L, full.cx), h / std::max(1L, full.cy));
            DWM_THUMBNAIL_PROPERTIES tp{};
            tp.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_RECTSOURCE | DWM_TNP_OPACITY | DWM_TNP_VISIBLE | DWM_TNP_SOURCECLIENTAREAONLY;
            tp.rcDestination = { (LONG)std::lround(l), (LONG)std::lround(t), (LONG)std::lround(r), (LONG)std::lround(b) };
            tp.rcSource = { 0, 0, std::min(full.cx, (LONG)std::lround(w / s)), std::min(full.cy, (LONG)std::lround(h / s)) };
            tp.opacity = (BYTE)std::lround(in * 255);
            tp.fVisible = TRUE;
            DwmUpdateThumbnailProperties(thumb_, &tp);
        };
        step(0);
        front();
        ui::addFrameCallback(this, [=, this](float) {
            double now = util::now();
            if (start_ == 0) start_ = now;
            ++frames_;
            if (!IsWindow(src) || !IsWindowVisible(src) || IsIconic(src))
            {
                finish();
                return false;
            }
            float p = std::min(1.f, (float)((now - start_) * 1000 / ms));
            if (wins::playing()) p = 1; // um jogo tomou a tela: sai da frente já
            step(p);
            if (p < 1) return true;
            util::log(L"animação: %d quadros em %d ms", frames_, (int)((now - start_) * 1000));
            auto fn = std::move(arrived_);
            arrived_ = nullptr;
            util::post(fn);
            return false;
        });
    }

    void finish()
    {
        dead = true;
        util::post([] { sweep(); });
    }

    static void sweep();
    bool follow = false;

private:
    static bool EqualRect2(const RECT& a, const RECT& b) { return EqualRect(&a, &b) != FALSE; }

    void layout()
    {
        w_ = (float)(rect.right - rect.left);
        h_ = (float)(rect.bottom - rect.top);
        home_ = { (rect.left + rect.right) / 2.f - mon_.left, (rect.top + rect.bottom) / 2.f - mon_.top };
        body_.Size({ w_, h_ });
        shadow_.Offset({ -pad_, -pad_ + pad_ * 0.30f, 0 });
        shadow_.Size({ w_ + pad_ * 2, h_ + pad_ * 2 });
        if (picture_)
        {
            picture_.Size({ w_, h_ });
            round_.Size({ w_, h_ });
        }
    }

    // k: 0 = no lugar, 1 = no destino. Só muda de tamanho e de lugar, sem esticar.
    void place(float k, float opacity)
    {
        float s = 1 + (endScale_ - 1) * k;
        float cx = home_.x + (end_.x - home_.x) * k, cy = home_.y + (end_.y - home_.y) * k;
        float l = cx - w_ * s / 2, t = cy - h_ * s / 2;
        body_.Offset({ l, t, 0 });
        body_.Scale({ s, s, 1 });
        body_.Opacity(opacity);
        if (!thumb_) return;
        DWM_THUMBNAIL_PROPERTIES p{};
        p.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_OPACITY | DWM_TNP_VISIBLE | DWM_TNP_SOURCECLIENTAREAONLY;
        p.rcDestination = { (LONG)std::lround(l), (LONG)std::lround(t), (LONG)std::lround(l + w_ * s), (LONG)std::lround(t + h_ * s) };
        p.opacity = (BYTE)std::lround(opacity * 255);
        p.fVisible = TRUE;
        p.fSourceClientAreaOnly = FALSE;
        DwmUpdateThumbnailProperties(thumb_, &p);
    }

    RECT mon_{};
    float w_ = 1, h_ = 1, radius_ = 0, pad_ = 0, endScale_ = 1;
    wfn::float2 home_{}, end_{};
    bool exact_ = false;
    double start_ = 0;
    int frames_ = 0;
    gfx::Surface surface_;
    wuc::ContainerVisual body_{ nullptr };
    wuc::SpriteVisual shadow_{ nullptr }, picture_{ nullptr };
    wuc::CompositionRoundedRectangleGeometry round_{ nullptr };
    HTHUMBNAIL thumb_ = nullptr;
    std::function<void()> arrived_;
};

std::vector<std::unique_ptr<Flight>> g_flights;
std::unordered_map<HWND, double> g_pending; // janelas novas ainda invisíveis
std::unordered_map<HWND, double> g_recent;  // não anima a mesma janela duas vezes seguidas
std::unordered_map<HWND, double> g_shown;   // quando cada janela apareceu
unsigned g_shot = 0;
HWND g_shotFor = nullptr;

void Flight::sweep()
{
    g_flights.erase(std::remove_if(g_flights.begin(), g_flights.end(), [](auto& f) { return f->dead; }), g_flights.end());
}

Flight* flightOf(HWND h)
{
    for (auto& f : g_flights)
        if (f->src == h && !f->dead) return f.get();
    return nullptr;
}

// Uma janela nossa por cima derruba a tela cheia exclusiva, e o jogo se minimiza. Jogos também não
// são escondidos, calados nem fotografados.
bool untouchable(HWND h) { return wins::playing() || wins::isGame(h); }

// corners: 1 arredondados, 0 retos, -1 pergunta à janela
Flight* launch(HWND h, const RECT& r, const std::wstring& app, int corners = -1)
{
    if (untouchable(h)) return nullptr;
    int flying = 0;
    for (auto& f : g_flights) flying += f->flying && !f->dead;
    if (flying >= 4) return nullptr; // muitas ao mesmo tempo ("fechar todas"): as demais vão direto
    auto f = std::make_unique<Flight>();
    if (!f->begin(h, r, app, corners)) return nullptr;
    g_flights.push_back(std::move(f));
    return g_flights.back().get();
}

void dropWaiting(HWND h = nullptr)
{
    for (auto& f : g_flights)
        if (!f->flying && (!h || f->src == h)) f->dead = true;
    Flight::sweep();
}

bool seenLately(HWND h)
{
    double now = util::now();
    for (auto it = g_recent.begin(); it != g_recent.end();) it = now - it->second > 1.0 ? g_recent.erase(it) : std::next(it);
    return !g_recent.emplace(h, now).second;
}

// ---------------------------------------------------------------- retrato

struct Canvas32
{
    HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
    HBITMAP bmp = nullptr;
    HGDIOBJ old = nullptr;
    uint32_t* bits = nullptr;
    Canvas32(int w, int h)
    {
        BITMAPINFO bi{};
        bi.bmiHeader = { sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB };
        void* p = nullptr;
        bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &p, nullptr, 0);
        if (bmp) old = SelectObject(dc, bmp);
        bits = static_cast<uint32_t*>(p);
    }
    ~Canvas32()
    {
        if (old) SelectObject(dc, old);
        if (bmp) DeleteObject(bmp);
        DeleteDC(dc);
        ReleaseDC(nullptr, screen);
    }
};

// Pede ao Windows a imagem só desta janela, sem o que estiver por cima dela (o Dock, por
// exemplo). Se vier vazia, e a janela estiver na frente, copia da tela.
// o que está na tela neste lugar
gfx::Pixels grab(const RECT& r)
{
    gfx::Pixels px;
    int w = r.right - r.left, h = r.bottom - r.top;
    if (w < 1 || h < 1) return px;
    Canvas32 c(w, h);
    if (!c.bits || !BitBlt(c.dc, 0, 0, w, h, c.screen, r.left, r.top, SRCCOPY)) return px;
    GdiFlush();
    px.w = w;
    px.h = h;
    px.data.resize((size_t)w * h * 4);
    auto* out = reinterpret_cast<uint32_t*>(px.data.data());
    for (size_t i = 0, n = (size_t)w * h; i < n; ++i) out[i] = c.bits[i] | 0xFF000000u;
    return px;
}

// nenhuma outra janela por cima: o que a tela mostra ali é a própria janela
bool onTop(HWND h, const RECT& r)
{
    if (GetAncestor(GetForegroundWindow(), GA_ROOT) == h) return true;
    int steps = 0;
    for (HWND w = GetWindow(h, GW_HWNDPREV); w; w = GetWindow(w, GW_HWNDPREV))
    {
        if (++steps > 500) return false;
        RECT o{}, both{};
        DWORD cloaked = 0;
        if (!IsWindowVisible(w) || IsIconic(w) || (GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_TRANSPARENT)) continue;
        if (!GetWindowRect(w, &o) || !IntersectRect(&both, &o, &r)) continue;
        if (SUCCEEDED(DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) continue;
        return false;
    }
    return true;
}

gfx::Pixels photograph(HWND h, const RECT& frame, bool front)
{
    gfx::Pixels px;
    RECT wr{};
    if (!GetWindowRect(h, &wr)) return px;
    int W = wr.right - wr.left, H = wr.bottom - wr.top, w = frame.right - frame.left, hh = frame.bottom - frame.top;
    int dx = frame.left - wr.left, dy = frame.top - wr.top;
    if (w < 1 || hh < 1 || W < 1 || H < 1 || dx < 0 || dy < 0 || dx + w > W || dy + hh > H) return px;
    Canvas32 c(W, H);
    if (!c.bits) return px;
    bool ok = PrintWindow(h, c.dc, 2 /* PW_RENDERFULLCONTENT */) != FALSE;
    GdiFlush();
    if (ok)
    {
        // tudo da mesma cor preta: o app não se deixa copiar por aqui
        bool any = false;
        for (int y = dy + hh / 16; y < dy + hh && !any; y += std::max(1, hh / 24))
            for (int x = dx + w / 16; x < dx + w; x += std::max(1, w / 24))
                if (c.bits[(size_t)y * W + x] & 0x00FFFFFF)
                {
                    any = true;
                    break;
                }
        ok = any;
    }
    if (!ok)
    {
        if (!front || !BitBlt(c.dc, dx, dy, w, hh, c.screen, frame.left, frame.top, SRCCOPY)) return px;
        GdiFlush();
    }
    px.w = w;
    px.h = hh;
    px.data.resize((size_t)w * hh * 4);
    auto* out = reinterpret_cast<uint32_t*>(px.data.data());
    for (int y = 0; y < hh; ++y)
    {
        const uint32_t* in = c.bits + (size_t)(y + dy) * W + dx;
        for (int x = 0; x < w; ++x) *out++ = in[x] | 0xFF000000u;
    }
    return px;
}

// Tira o retrato fora da thread de interface e entrega o voo já montado (ou nulo).
void portrait(HWND h, std::function<void(Flight*)> done)
{
    const wins::Win* w = wins::get(h);
    RECT r = frameOf(h);
    std::wstring app = w->appId;
    bool front = onTop(h, r);
    unsigned shot = ++g_shot;
    g_shotFor = h;
    util::taskWorker().run([=] {
        double t0 = util::now();
        auto px = std::make_shared<gfx::Pixels>(photograph(h, r, front));
        int took = (int)((util::now() - t0) * 1000);
        util::post([=] {
            if (shot != g_shot) return done(nullptr);
            g_shotFor = nullptr;
            if (!enabled() || !px->ok()) return done(nullptr);
            dropWaiting();
            Flight* f = launch(h, r, app);
            if (f && !f->useSnapshot(*px))
            {
                f->finish();
                f = nullptr;
            }
            if (took > 40) util::log(L"animação: retrato levou %d ms", took);
            done(f);
        });
    });
}

HWND g_ready = nullptr; // o ponteiro está sobre os botões desta janela

void expire(HWND h, double born, int ms)
{
    util::after(ms, [=] {
        Flight* f = flightOf(h);
        if (!f || f->flying || f->born != born) return;
        if (g_ready == h)
            expire(h, born, ms);
        else
            dropWaiting(h);
    });
}

// Deixa o retrato pronto logo atrás da janela: quando ela sumir, ele já está ali, sem
// nenhum quadro vazio no meio.
void prepare(HWND h, int keepMs, bool quiet = true)
{
    const wins::Win* w = wins::get(h);
    if (!w || w->minimized || w->fullscreen || g_shotFor == h || untouchable(h)) return;
    if (Flight* f = flightOf(h); f && f->flying) return; // um retrato parado é só renovado
    RECT r = frameOf(h);
    if (!worthIt(r) || coversAll(h, r)) return;
    if (quiet) mute(h, keepMs);
    util::post([h] { know(h); });
    portrait(h, [h, r, keepMs](Flight* f) {
        if (!f) return;
        RECT now = frameOf(h);
        if (!IsWindow(h) || !IsWindowVisible(h) || IsIconic(h) || !EqualRect(&now, &r))
        {
            f->finish();
            return;
        }
        f->waitBehind();
        // não fechou nem minimizou (pediu confirmação, soltou fora do botão): descarta
        expire(h, f->born, keepMs);
    });
}

// ---------------------------------------------------------------- lembrança da janela em uso

// Uma janela pode fechar sem passar pelo "X" (Ctrl+W, menu Sair, por conta própria). Para
// esses casos fica guardada uma foto recente, em meia resolução, só da janela em uso e só
// na memória. É tirada nas pausas: depois de alguma ação da pessoa, nunca enquanto ela age.
struct Memory
{
    HWND hwnd = nullptr;
    RECT rect{};
    bool round = true;
    double at = 0;
    DWORD input = 0;
    gfx::Pixels px;
};
Memory g_memory;
bool g_remembering = false;

gfx::Pixels halve(gfx::Pixels&& in)
{
    if ((long long)in.w * in.h < 1'200'000) return std::move(in);
    gfx::Pixels out;
    out.w = in.w / 2;
    out.h = in.h / 2;
    out.data.resize((size_t)out.w * out.h * 4);
    for (int y = 0; y < out.h; ++y)
    {
        const uint8_t* a = in.data.data() + (size_t)y * 2 * in.w * 4;
        const uint8_t* b = a + (size_t)in.w * 4;
        uint8_t* o = out.data.data() + (size_t)y * out.w * 4;
        for (int x = 0; x < out.w; ++x, a += 8, b += 8, o += 4)
            for (int c = 0; c < 4; ++c) o[c] = (uint8_t)((a[c] + a[c + 4] + b[c] + b[c + 4] + 2) / 4);
    }
    return out;
}

void remember(double now)
{
    if (g_remembering) return;
    HWND h = wins::desktopActive() ? nullptr : wins::active();
    const wins::Win* w = h ? wins::get(h) : nullptr;
    if (!w || w->minimized || w->fullscreen || flightOf(h) || holding(h)) return;
    LASTINPUTINFO li{ sizeof(li) };
    if (!GetLastInputInfo(&li)) return;
    bool other = h != g_memory.hwnd;
    DWORD idle = GetTickCount() - li.dwTime;
    if (now - g_memory.at < (other ? 0.4 : 4.0) || (!other && li.dwTime == g_memory.input) || idle < 300) return;
    RECT r = frameOf(h);
    if (!worthIt(r) || coversAll(h, r)) return;
    g_remembering = true;
    bool round = rounded(h), front = GetAncestor(GetForegroundWindow(), GA_ROOT) == h;
    util::taskWorker().run([=, input = li.dwTime] {
        auto px = std::make_shared<gfx::Pixels>(halve(photograph(h, r, front)));
        util::post([=] {
            g_remembering = false;
            g_memory.at = util::now();
            g_memory.input = input;
            g_memory.hwnd = h; // mesmo sem foto: não insiste a cada instante
            g_memory.rect = r;
            g_memory.round = round;
            g_memory.px = std::move(*px);
            know(h);
        });
    });
}

// ---------------------------------------------------------------- ponteiro nos botões da janela

// O clique em "—" e "X" não serve de aviso: muitos apps (Brave, Chrome, Discord) tratam os
// botões por conta própria e o sistema não conta nada; quando a janela some já é tarde para
// o retrato. Então ele é tirado quando o ponteiro encosta nos botões, antes do clique.
POINT g_fakePointer{ LONG_MIN, 0 };
UINT_PTR g_watch = 0;
UINT g_pace = 0;

void watchPointer();
void pace(UINT ms)
{
    if (g_watch && g_pace == ms) return;
    util::cancel(g_watch);
    g_pace = ms;
    g_watch = util::every(ms, watchPointer);
}

POINT pointer()
{
    POINT pt{ -100000, -100000 };
    if (g_fakePointer.x != LONG_MIN) return g_fakePointer;
    GetCursorPos(&pt);
    return pt;
}

int g_hit = HTNOWHERE;
double g_movedAt = 0;
bool overButtons(HWND h, POINT pt)
{
    RECT r = frameOf(h);
    float s = ui::scaleForPoint(pt);
    if (pt.x < r.right - 190 * s || pt.x > r.right || pt.y < r.top || pt.y > r.top + 56 * s) return false;
    DWORD_PTR hit = HTNOWHERE;
    if (locked(h))
    {
        // não responde a perguntas: vale a medida padrão dos três botões
        int i = (int)((r.right - pt.x) / (46 * s));
        if (i > 2) return false;
        hit = i == 0 ? HTCLOSE : i == 1 ? HTMAXBUTTON : HTMINBUTTON;
    }
    else if (!SendMessageTimeoutW(h, WM_NCHITTEST, 0, MAKELPARAM(pt.x, pt.y), SMTO_ABORTIFHUNG, 30, &hit)) return false;
    // HTCLIENT: botões desenhados pelo app, sem dizer qual é qual
    g_hit = (int)hit;
    return hit == HTMINBUTTON || hit == HTCLOSE || hit == HTCLIENT || hit == HTMAXBUTTON;
}

void watchPointer()
{
    static POINT last{};
    static double shotAt = 0;
    static bool shotTop = false;
    double& movedAt = g_movedAt;
    static bool zoomed = false;
    double now = util::now();
    POINT pt = pointer();
    if (pt.x != last.x || pt.y != last.y)
    {
        last = pt;
        movedAt = now;
    }
    // ponteiro parado: quase dorme
    pace(now - movedAt < 1.5 ? 16 : 50);
    HWND h = enabled() ? GetAncestor(WindowFromPoint(pt), GA_ROOT) : nullptr;
    // jogos e vídeos em tela cheia nem são consultados
    const wins::Win* w = h ? wins::get(h) : nullptr;
    if (!w || w->fullscreen || !overButtons(h, pt)) h = nullptr;
    // ao expandir quem disfarça o primeiro instante é a animação do Windows: não a cala
    bool zoom = h && g_hit == HTMAXBUTTON;
    if (zoom) unmute(h);
    if (h && !zoom && zoomed) mute(h, 1700);
    zoomed = zoom;
    // o clique no botão de uma janela que estava atrás a traz para a frente: agora dá para ver
    bool top = h && GetAncestor(GetForegroundWindow(), GA_ROOT) == h;
    if (h && (h != g_ready || now - shotAt > 1.0 || (top && !shotTop && now - shotAt > 0.03)))
    {
        shotTop = top;
        bool fresh = h != g_ready || now - movedAt < 5;
        g_ready = h;
        shotAt = now;
        // ponteiro esquecido em cima do botão: mantém o último retrato em vez de tirar outros
        if (fresh)
            prepare(h, 1700, !zoom);
        else if (!zoom)
            mute(h, 1700);
    }
    else if (!h)
        g_ready = nullptr; // o retrato expira sozinho
    if (!enabled())
        g_memory = {};
    else if (!h)
        remember(now);
}

// A janela de verdade já existe e está escondida (ou por baixo): a imagem viva cresce até ela.
void emerge(HWND h, const RECT& r, const std::wstring& app, int tries = 0)
{
    if (!tries) util::after(kEmergeMs + 700, [h] { unhide(h); }); // aconteça o que acontecer, a janela volta
    mute(h, kEmergeMs + 500);
    Flight* f = launch(h, r, app);
    if (!f) return unhide(h);
    if (!f->useThumbnail())
    {
        // cedo demais: a janela ainda não tem imagem. Espera um pouco, com ela escondida
        f->finish();
        f->src = nullptr;
        if (tries >= 12) return unhide(h);
        util::after(10, [h, app, tries] {
            if (!IsWindow(h) || !IsWindowVisible(h) || !holding(h)) return unhide(h);
            emerge(h, frameOf(h), app, tries + 1);
        });
        return;
    }
    f->toIcon();
    if (!f->exact()) f->toMiddle();
    f->follow = true;
    f->run(true, kEmergeMs, kEmerge, [h] {
        unhide(h);
        util::after(45, [h] {
            if (Flight* f = flightOf(h)) f->finish();
        });
    });
    util::log(L"animação: abrir %s (%s)", app.c_str(), f->exact() ? L"do ícone" : L"do meio");
}

bool eligible(HWND h)
{
    LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
    return !IsIconic(h) && !wins::isOurs(h) && !wins::isShellWindow(h) && (!(ex & WS_EX_TOOLWINDOW) || (ex & WS_EX_APPWINDOW)) && !GetWindow(h, GW_OWNER);
}

} // namespace

bool enabled() { return cfg().windowMotion && gfx::motion(); }
void debugPointer(int x, int y) { g_fakePointer = { x, y }; }
bool holding(HWND h) { return g_hidden.count(h) != 0; }

void init()
{
    pace(50);
    g_catcher.start();
    recoverLocked();
    EnumWindows(
        [](HWND h, LPARAM) -> BOOL {
            if (GetPropW(h, kHiddenProp) && cloak(h, false)) RemovePropW(h, kHiddenProp);
            return TRUE;
        },
        0);
}

void shown(HWND h, DWORD tick)
{
    if (!enabled() || GetAncestor(h, GA_PARENT) != GetDesktopWindow() || (GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_NOACTIVATE) || !eligible(h)) return;
    double now = util::now();
    for (auto it = g_shown.begin(); it != g_shown.end();) it = now - it->second > 5 ? g_shown.erase(it) : std::next(it);
    g_shown[h] = now - (GetTickCount() - tick) / 1000.0;
    // À vista desde o começo: o Windows a faz surgir do transparente, e escondê-la antes de o Explorador
    // cadastrá-la só faz ele devolvê-la já opaca. O aviso dele (HSHELL_WINDOWCREATED) chega em seguida.
    DWORD state = 0;
    DwmGetWindowAttribute(h, DWMWA_CLOAKED, &state, sizeof(state));
    if (state & DWM_CLOAKED_APP) opened(h);
}

void opened(HWND h)
{
    if (!enabled() || !IsWindow(h) || holding(h)) return;
    DWORD state = 0;
    DwmGetWindowAttribute(h, DWMWA_CLOAKED, &state, sizeof(state));
    if ((state & ~DWM_CLOAKED_APP) || !IsWindowVisible(h))
    {
        double now = util::now();
        for (auto it = g_pending.begin(); it != g_pending.end();) it = now - it->second > 4 ? g_pending.erase(it) : std::next(it);
        g_pending[h] = now;
        return;
    }
    g_pending.erase(h);
    if (!eligible(h) || untouchable(h)) return;
    RECT r = frameOf(h);
    if (!worthIt(r) || coversAll(h, r)) return;
    if (!state && !animatedByWindows(h)) return; // sem moldura, o Windows a mostra de uma vez: já foi vista
    if (Flight* f = flightOf(h))
    {
        if (f->flying && f->follow) return;
        f->finish(); // reabriu enquanto ainda fechava
        f->src = nullptr;
    }
    else if (seenLately(h))
        return;
    if (!claim(h)) return;
    double shown = g_shown.emplace(h, util::now()).first->second; // sem aviso de "apareceu": conta a partir daqui
    g_catcher.add(h, shown, [h, shown](Catcher::Result res, int again) {
        if (!holding(h)) return;
        RECT r = frameOf(h);
        std::wstring app = wins::appOf(h);
        int ms = (int)((util::now() - shown) * 1000);
        if (res == Catcher::Seen)
        {
            util::log(L"animação: abrir %s ficou com a do Windows (%d ms)", app.c_str(), ms);
            return unclaim(h);
        }
        if (res == Catcher::Stuck || !IsWindow(h) || !IsWindowVisible(h) || !enabled() || !worthIt(r) || coversAll(h, r)) return unhide(h);
        util::log(L"animação: segurei em %d ms (%d de novo)", ms, again);
        emerge(h, r, app);
    });
}
void uncloaked(HWND h)
{
    // voltando por baixo da capa: o Explorer a mostrou antes da hora
    if (g_hidden.count(h) && g_lockedHidden.count(h)) cloak(h, true);
    auto it = g_pending.find(h);
    if (it == g_pending.end()) return;
    bool fresh = util::now() - it->second < 4;
    g_pending.erase(it);
    if (!fresh) return;
    g_shown[h] = util::now(); // só agora ficou à vista
    opened(h);
}

void closed(const wins::Win& w)
{
    if (enabled() && !untouchable(w.hwnd)) hideClosing(w.hwnd);
    g_pending.erase(w.hwnd);
    g_recent.erase(w.hwnd);
    g_shown.erase(w.hwnd);
    unhide(w.hwnd);
    if (g_shotFor == w.hwnd)
    {
        ++g_shot;
        g_shotFor = nullptr;
    }
    Flight* f = flightOf(w.hwnd);
    if (f && f->flying) return;
    const wchar_t* source = L"retrato";
    if (!f && enabled() && !w.minimized && !w.fullscreen && g_memory.hwnd == w.hwnd && g_memory.px.ok())
    {
        auto size = [](const RECT& r) { return std::pair(r.right - r.left, r.bottom - r.top); };
        RECT at = size(w.rect) == size(g_memory.rect) ? w.rect : g_memory.rect;
        f = launch(w.hwnd, at, w.appId, g_memory.round);
        if (f && !f->useSnapshot(g_memory.px))
        {
            f->finish();
            f = nullptr;
        }
        source = L"lembrança";
    }
    if (g_memory.hwnd == w.hwnd) g_memory = {};
    if (!f)
    {
        if (enabled() && !w.minimized && !w.fullscreen) util::log(L"animação: %s fechou sem retrato", w.appId.c_str());
        return;
    }
    if (!enabled() || w.minimized || w.fullscreen)
    {
        dropWaiting(w.hwnd);
        return;
    }
    f->toMiddle();
    f->leave(kSinkMs, kSink, 0.45f);
    util::log(L"animação: fechar %s (%s)", w.appId.c_str(), source);
}

void minimizing(HWND h)
{
    Flight* f = flightOf(h);
    if (f && f->flying) return;
    const wins::Win* w = wins::get(h);
    // O rastreador pode já ter visto a janela "fora da tela", que é para onde o Windows
    // leva as minimizadas: o que vale é o último lugar em que ela esteve de fato.
    RECT place = f ? f->rect : wins::lastRect(h);
    if (!enabled() || !w || (!w->minimized && w->fullscreen) || !worthIt(place) || untouchable(h))
    {
        dropWaiting(h);
        return;
    }
    bool photo = f != nullptr;
    std::wstring app = w->appId;
    // a animação do Windows não pode ser calada nestas: fica escondida enquanto acontece
    bool deaf = locked(h);
    if (deaf) util::after(kDiveMs + 160, [h] { unhide(h); });
    if (f)
    {
        if (deaf) hide(h);
        if (f = flightOf(h); !f) return;
        f->toIcon();
        f->leave(kDiveMs, kDive, 0.72f);
    }
    else
    {
        mute(h, kDiveMs + 300);
        f = launch(h, place, app);
        if (!f) return;
        if (!f->useThumbnail())
        {
            f->finish();
            return;
        }
        if (deaf) hide(h);
        if (f = flightOf(h); !f) return;
        f->toIcon();
        f->run(false, kDiveMs, kDive, nullptr);
    }
    util::log(L"animação: minimizar %s (botão, %s)", app.c_str(), photo ? L"retrato" : L"imagem viva");
}

void pressed()
{
    if (!enabled()) return;
    POINT pt = pointer();
    HWND h = GetAncestor(WindowFromPoint(pt), GA_ROOT);
    if (!h || !wins::get(h) || untouchable(h) || overButtons(h, pt)) return;
    // Apps de moldura própria costumam confirmar a saída num botão no meio da janela
    // (League of Legends): guarda um retrato, no máximo um a cada poucos segundos.
    static double last = 0;
    if (!animatedByWindows(h) && util::now() - last > 2.5)
    {
        last = util::now();
        prepare(h, 2400);
    }
}

void moved(HWND h)
{
    Flight* f = flightOf(h);
    if (!f || f->flying || IsIconic(h) || !IsWindowVisible(h)) return; // minimizar e fechar também contam como "mudar de lugar"
    RECT now = frameOf(h);
    if (now.left <= -30000) return;
    if (!EqualRect(&now, &f->rect)) dropWaiting(h);
}

void zoomed(HWND h, RECT from, RECT to)
{
    if (!enabled() || holding(h) || !worthIt(from) || !worthIt(to) || untouchable(h)) return;
    RECT a = monitorOf(from), b = monitorOf(to);
    if (!EqualRect(&a, &b)) return;
    // arrastando uma janela maximizada para soltá-la: ela segue o mouse, sem animação
    GUITHREADINFO gi{ sizeof(gi) };
    if (GetGUIThreadInfo(GetWindowThreadProcessId(h, nullptr), &gi) && (gi.flags & GUI_INMOVESIZE)) return;
    if ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) && util::now() - g_movedAt < 0.08) return;
    Flight* f = flightOf(h);
    if (f && f->flying) return;
    bool photo = f != nullptr;
    if (!f) f = launch(h, to, wins::appOf(h));
    if (!f) return;
    if (!f->useThumbnail())
    {
        f->finish();
        return;
    }
    bool growing = IsZoomed(h) != FALSE;
    bool hidden = hide(h);
    util::after(kZoomMs + 400, [h] { unhide(h); });
    f = flightOf(h);
    if (!f) return unhide(h);
    f->morph(from, to, growing, kZoomMs, kZoom, [h] {
        unhide(h);
        g_ready = nullptr; // o ponteiro continua no botão: tira outro retrato para a volta
        util::after(45, [h] {
            if (Flight* f = flightOf(h)) f->finish();
        });
    });
    util::log(L"animação: %s %s (%s%s)", growing ? L"expandir" : L"voltar ao tamanho", f->app.c_str(), photo ? L"com retrato" : L"imagem viva", hidden ? L"" : L", janela à vista");
}

bool prepareZoom(HWND h, std::function<void()> act)
{
    const wins::Win* w = wins::get(h);
    if (!enabled() || !w || w->minimized || w->fullscreen || !worthIt(w->rect) || flightOf(h) || g_shotFor == h) return false;
    portrait(h, [h, act](Flight* f) {
        if (f)
        {
            f->waitBehind();
            expire(h, f->born, 1200);
        }
        act();
    });
    return true;
}

void prepareClose(HWND h)
{
    if (enabled() && h) prepare(h, 1600);
}

bool minimize(HWND h, std::function<void()> act)
{
    const wins::Win* w = wins::get(h);
    if (!enabled() || !w || w->minimized || w->fullscreen || !worthIt(w->rect) || flightOf(h) || g_shotFor == h || locked(h) || untouchable(h)) return false;
    mute(h, kDiveMs + 500);
    portrait(h, [h, act](Flight* f) {
        if (!f)
        {
            act();
            return;
        }
        f->flying = true;
        f->still(1);
        f->front();
        // o retrato cobre a janela por um instante antes de ela sumir
        util::after(16, [h, act] {
            act();
            util::after(16, [h] {
                Flight* f = flightOf(h);
                if (!f) return;
                f->toIcon();
                f->leave(kDiveMs, kDive, 0.72f);
            });
        });
        util::log(L"animação: minimizar %s", f->app.c_str());
    });
    return true;
}

// tudo da mesma cor: ou o app ainda não desenhou nada, ou a janela é mesmo lisa
bool flat(const gfx::Pixels& px)
{
    auto* p = reinterpret_cast<const uint32_t*>(px.data.data());
    // o miolo: a borda e os cantos mostram o que está atrás
    int x0 = px.w / 16, y0 = px.h / 16, dx = std::max(1, px.w / 48), dy = std::max(1, px.h / 48);
    uint32_t first = p[(size_t)y0 * px.w + x0];
    for (int y = y0; y < px.h - y0; y += dy)
        for (int x = x0; x < px.w - x0; x += dx)
        {
            uint32_t c = p[(size_t)y * px.w + x];
            for (int i = 0; i < 24; i += 8)
                if (std::abs((int)(c >> i & 255) - (int)(first >> i & 255)) > 6) return false;
        }
    return true;
}

// Tira a foto da frente assim que a janela de verdade estiver no lugar e desenhada.
void uncover(HWND h, double born, RECT r, bool plain, double since)
{
    auto again = [=] { util::after(20, [=] { uncover(h, born, r, plain, since); }); };
    auto leave = [=] {
        util::after(45, [=] {
            if (Flight* f = flightOf(h); f && f->born == born) f->finish();
        });
    };
    Flight* f = flightOf(h);
    if (!f || f->born != born) return;
    double waited = util::now() - since;
    if (!IsWindow(h) || waited > 1.5) return leave();
    if (IsIconic(h)) return again();
    if (plain || waited > 0.7) return leave();
    util::taskWorker().run([=] {
        auto px = photograph(h, r, false); // vazia quando está toda preta
        bool drawn = px.ok() && !flat(px);
        util::post([=] { drawn ? leave() : again(); });
    });
}

bool restore(HWND h, std::function<void()> act)
{
    const wins::Win* w = wins::get(h);
    if (!enabled() || !w || !IsIconic(h) || untouchable(h)) return false;
    if (Flight* f = flightOf(h)) // ainda estava indo para o ícone
    {
        f->finish();
        f->src = nullptr;
    }
    RECT r = wins::lastRect(h);
    if (IsRectEmpty(&r) || !worthIt(r)) return false;
    Flight* f = launch(h, r, w->appId);
    if (!f) return false;
    if (!f->useThumbnail())
    {
        f->finish();
        return false;
    }
    mute(h, kEmergeMs + 700);
    f->toIcon();
    std::wstring app = w->appId;
    util::log(L"animação: restaurar %s", app.c_str());
    if (locked(h))
    {
        // A animação do Windows não pode ser calada, e o Explorer desfaz o esconder assim que
        // a janela volta. Então a imagem pousa, vira uma capa parada e só sai quando a janela
        // de verdade, por baixo, terminou de voltar e de se redesenhar.
        f->run(true, kEmergeMs, kEmerge, [h, act] {
            Flight* f = flightOf(h);
            if (!f) return act();
            RECT r = f->rect;
            double born = f->born;
            util::taskWorker().run([=] {
                auto px = std::make_shared<gfx::Pixels>(grab(r));
                util::post([=] {
                    Flight* f = flightOf(h);
                    bool mine = f && f->born == born;
                    bool covered = mine && px->ok() && f->useSnapshot(*px);
                    util::after(covered ? 34 : 0, [=] {
                        Flight* f = flightOf(h);
                        if (covered && f && f->born == born) f->freeze();
                        if (covered)
                        {
                            hide(h);
                            util::after(1400, [h] { unhide(h); }); // aconteça o que acontecer
                        }
                        act();
                        auto step = std::make_shared<std::function<void(int)>>();
                        *step = [h, born, step](int tries) {
                            if (IsWindow(h) && IsIconic(h) && tries < 30)
                            {
                                util::after(20, [step, tries] { (*step)(tries + 1); });
                                return;
                            }
                            util::after(330, [h, born, step] {
                                unhide(h);
                                util::after(45, [h, born] {
                                    if (Flight* f = flightOf(h); f && f->born == born) f->finish();
                                });
                                *step = nullptr;
                            });
                        };
                        (*step)(0);
                    });
                });
            });
        });
        return true;
    }
    // A imagem viva fica preta entre a janela voltar e o app desenhar o primeiro quadro (navegadores
    // demoram mais). Por isso ela vira uma foto parada antes, que só sai com a janela já desenhada.
    f->run(true, kEmergeMs, kEmerge, [h, act] {
        Flight* f = flightOf(h);
        if (!f) return act();
        RECT r = f->rect;
        double born = f->born;
        util::taskWorker().run([=] {
            DwmFlush(); // o último quadro do voo já está na tela
            auto px = std::make_shared<gfx::Pixels>(grab(r));
            bool plain = !px->ok() || flat(*px);
            util::post([=] {
                Flight* f = flightOf(h);
                bool covered = f && f->born == born && px->ok() && f->useSnapshot(*px);
                util::after(covered ? 34 : 0, [=] {
                    Flight* f = flightOf(h);
                    if (covered && f && f->born == born) f->freeze();
                    act();
                    uncover(h, born, r, plain || !covered, util::now());
                });
            });
        });
    });
    return true;
}

void shutdown()
{
    g_catcher.stop();
    ++g_shot;
    util::cancel(g_watch);
    g_watch = 0;
    g_ready = nullptr;
    for (HWND h : std::vector<HWND>(g_hidden.begin(), g_hidden.end())) unhide(h);
    for (auto& [h, until] : g_muted)
        if (IsWindow(h)) setMute(h, false);
    g_muted.clear();
    g_flights.clear();
    g_memory = {};
    g_known = {};
    g_pending.clear();
    g_shown.clear();
    g_views = nullptr;
}

} // namespace winanim
