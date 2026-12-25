// Toolkit de interface: janelas hospedadas no compositor, UI em modo imediato,
// painéis de vidro, campo de texto e menus.
#pragma once
#include "pch.h"
#include "gfx.h"

namespace ui {

using gfx::Color;
using gfx::Font;
namespace wuc = winrt::Windows::UI::Composition;
namespace wfn = winrt::Windows::Foundation::Numerics;

// ---------------------------------------------------------------- geometria

struct Rect
{
    float x = 0, y = 0, w = 0, h = 0;
    float r() const { return x + w; }
    float b() const { return y + h; }
    float cx() const { return x + w / 2; }
    float cy() const { return y + h / 2; }
    bool has(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
    D2D1_RECT_F d2d() const { return { x, y, x + w, y + h }; }
    Rect inset(float d) const { return { x + d, y + d, w - 2 * d, h - 2 * d }; }
    Rect inset(float dx, float dy) const { return { x + dx, y + dy, w - 2 * dx, h - 2 * dy }; }
    Rect moved(float dx, float dy) const { return { x + dx, y + dy, w, h }; }
    // fatiam o retângulo: devolvem a fatia e encolhem o restante
    Rect cutTop(float n)
    {
        Rect t{ x, y, w, n };
        y += n;
        h -= n;
        return t;
    }
    Rect cutBottom(float n)
    {
        Rect t{ x, y + h - n, w, n };
        h -= n;
        return t;
    }
    Rect cutLeft(float n)
    {
        Rect t{ x, y, n, h };
        x += n;
        w -= n;
        return t;
    }
    Rect cutRight(float n)
    {
        Rect t{ x + w - n, y, n, h };
        w -= n;
        return t;
    }
};

constexpr uint32_t ID(const char* s, uint32_t h = 2166136261u)
{
    while (*s) h = (h ^ (uint32_t)(unsigned char)*s++) * 16777619u;
    return h ? h : 1;
}
constexpr uint32_t ID(const char* s, int index) { return (ID(s) ^ (uint32_t)(index + 1) * 2654435761u) | 1u; }

// ---------------------------------------------------------------- janela base

class Window
{
public:
    Window();
    virtual ~Window();
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    HWND hwnd = nullptr;
    float scale = 1.0f;
    wuc::ContainerVisual root{ nullptr };

    bool create(DWORD exStyle, DWORD style, const wchar_t* title, const RECT& rc, HWND owner = nullptr);
    void destroy();
    float px(float dip) const { return std::round(dip * scale); }
    RECT bounds() const;
    std::weak_ptr<bool> alive() const { return alive_; }

protected:
    virtual LRESULT onMessage(UINT msg, WPARAM wp, LPARAM lp);
    wuc::Desktop::DesktopWindowTarget target_{ nullptr };

private:
    static LRESULT CALLBACK wndProc(HWND h, UINT m, WPARAM w, LPARAM l);
    std::shared_ptr<bool> alive_;
};

float scaleForMonitor(HMONITOR mon);
float scaleForPoint(POINT pt);
RECT monitorRect(HMONITOR mon, bool work);
bool forceForeground(HWND hwnd);

// ---------------------------------------------------------------- modo imediato

struct Input
{
    float mx = -1e6f, my = -1e6f;
    bool inside = false;
    bool down = false;     // botão esquerdo pressionado
    bool pressed = false;  // desceu neste evento
    bool released = false; // subiu neste evento
    bool rreleased = false;
    bool mreleased = false;
    bool dbl = false;
    float wheel = 0; // entalhes (+ para cima)
    bool shift = false, ctrl = false;
};

class Canvas;

struct Ui
{
    Canvas& c;
    gfx::Painter* p; // nulo na passada de lógica
    float s;
    const gfx::Theme& th;
    Input in;
    uint32_t newHot = 0;
    std::vector<Rect> clips;

    float px(float dip) const { return std::round(dip * s); }

    // interação
    bool over(const Rect& r) const;
    bool hot(const Rect& r, uint32_t id);
    bool held(uint32_t id) const;
    bool click(const Rect& r, uint32_t id);
    bool rclick(const Rect& r, uint32_t id);
    bool mclick(const Rect& r, uint32_t id);

    // desenho (tamanhos de fonte em DIP)
    void fill(const Rect& r, Color col);
    void round(const Rect& r, float radius, Color col);
    void stroke(const Rect& r, float radius, Color col, float width = 1);
    void circle(float cx, float cy, float radius, Color col);
    void line(float x0, float y0, float x1, float y1, Color col, float width = 1);
    void text(std::wstring_view s, const Rect& r, float sizeDip, Color col, int weight = gfx::Regular, int ha = 0, int va = 1, Font f = Font::Text, bool wrap = false);
    void icon(wchar_t glyph, const Rect& r, float sizeDip, Color col);
    void image(ID2D1Bitmap* bmp, const Rect& r, float opacity = 1);
    void imageRound(ID2D1Bitmap* bmp, const Rect& r, float radius, float opacity = 1);
    float textW(std::wstring_view s, float sizeDip, int weight = gfx::Regular, Font f = Font::Text) const;
    float textH(std::wstring_view s, float sizeDip, float maxW, int weight = gfx::Regular) const;
    void pushClip(const Rect& r);
    void popClip();

    // animação suave de um valor associado ao id
    float anim(uint32_t id, float target, float speed = 18.f);

    // widgets
    bool button(const Rect& r, uint32_t id, std::wstring_view label, int style = 0); // 0 neutro, 1 destaque, 2 perigo, 3 fantasma
    bool iconButton(const Rect& r, uint32_t id, wchar_t glyph, float sizeDip, bool on = false);
    bool toggle(const Rect& r, uint32_t id, bool value);
    bool slider(const Rect& r, uint32_t id, float& value, wchar_t glyph = 0);
    bool row(const Rect& r, uint32_t id, bool selected = false, float radiusDip = 7);
    int segmented(const Rect& r, uint32_t id, const std::vector<std::wstring>& labels, int current);
    void tile(const Rect& r, float radiusDip = 14);
    // rolagem vertical: trata a roda, desenha a barra e devolve o deslocamento válido
    float scroll(const Rect& view, uint32_t id, float contentH, float& offset);
};

class Canvas : public Window
{
public:
    ~Canvas() override;
    void invalidate(); // lógica + pintura em breve (agrupado)
    void repaint();    // pinta já
    void requestFrame();
    uint32_t hotId() const { return hotId_; }
    uint32_t activeId() const { return activeId_; }
    bool visible() const { return hwnd && IsWindowVisible(hwnd); }

protected:
    virtual void build(Ui& ui) = 0;
    virtual void onMouseLeave() {}
    virtual bool onKey(UINT vk, bool ctrl, bool shift, bool alt) { return false; }
    virtual bool onChar(wchar_t ch) { return false; }
    LRESULT onMessage(UINT msg, WPARAM wp, LPARAM lp) override;

    // cria o visual de conteúdo dentro de `parent` (no topo)
    void attachContent(const wuc::ContainerVisual& parent);
    void setContentSize(int wPx, int hPx);
    void logic();
    void paint();

    wuc::SpriteVisual content_{ nullptr };
    gfx::Surface surface_;
    float originX_ = 0, originY_ = 0; // posição do conteúdo dentro da janela (px)
    Input input_;
    uint32_t hotId_ = 0, activeId_ = 0;
    std::unordered_map<uint32_t, float> anims_;
    float dt_ = 1.f / 120;
    double lastPaint_ = 0;
    bool invalidPosted_ = false;
    bool tracking_ = false;
    bool inFrame_ = false;

    friend struct Ui;
    friend void runFrames();
};

void setTestMode(bool on); // testes automatizados: o ponteiro real não interfere (ignora WM_MOUSELEAVE)
void initFrameClock();
void shutdownFrameClock();
void runFrames(); // chamado pela thread de UI a cada vsync enquanto há animações

// Animações próprias fora de um Canvas: `fn` roda a cada quadro (thread de UI)
// enquanto devolver true. Registrar de novo com o mesmo dono substitui a anterior.
using FrameFn = std::function<bool(float dt)>;
void addFrameCallback(void* owner, FrameFn fn);
void removeFrameCallbacks(void* owner);

// ---------------------------------------------------------------- painel de vidro

class Panel : public Canvas
{
public:
    struct Style
    {
        gfx::Material material = gfx::Material::Panel;
        float radius = 16;
        float shadow = 32;
        float shadowAlpha = 0.50f;
        bool activate = true;            // recebe foco ao abrir
        bool quietOpen = false;          // abre sem tomar o foco (janela que aparece sozinha); um clique a ativa
        bool dismissOnDeactivate = true; // fecha ao perder o foco
        bool appWindow = false;          // aparece no Alt+Tab
        bool topmost = true;
        bool clickThrough = false;       // o mouse atravessa (dicas)
        float openScale = 0.93f;         // escala inicial da animação de abertura
    };
    Style style;
    std::function<void()> onClosed;

    ~Panel() override;
    bool isOpen() const { return open_; }
    // align: 0 alinha à esquerda da âncora, 1 centraliza, 2 alinha à direita
    void openAnchored(const RECT& anchor, int align, bool above, float wDip, float hDip, float gapDip = 6);
    void openCentered(HMONITOR mon, float wDip, float hDip, float yFraction = 0.5f);
    void close(bool animate = true);
    // fecha sem devolver o foco à janela anterior (use antes de abrir outro app)
    void closeNoRestore(bool animate = true)
    {
        restoreFocus_ = false;
        close(animate);
    }
    void resizeContent(float wDip, float hDip);
    RECT panelRect() const; // retângulo do painel na tela (px)

protected:
    virtual void opened() {}
    virtual void closed() {}
    LRESULT onMessage(UINT msg, WPARAM wp, LPARAM lp) override;
    void openAt(HMONITOR mon, float x, float y, float w, float h, wfn::float2 originFrac);

    gfx::GlassNode glass_;
    bool open_ = false;
    bool closing_ = false;
    int generation_ = 0;
    float fitScale(HMONITOR mon, float wDip, float hDip); // escala que faz o painel caber na tela
    float wDip_ = 0, hDip_ = 0;
    float fit_ = 1;
    float panelX_ = 0, panelY_ = 0, panelW_ = 0, panelH_ = 0; // px, coordenadas de tela
    float margin_ = 0;
    bool anchoredAbove_ = false;
    bool restoreFocus_ = true;
    HMONITOR monitor_ = nullptr;
    HWND prevForeground_ = nullptr;
    // painel que estava em foco quando este abriu (menu aberto a partir de outro painel)
    Panel* ownerPanel_ = nullptr;
    std::weak_ptr<bool> ownerAlive_;
    bool ownerIsPersistent() const { return ownerPanel_ && !ownerAlive_.expired() && !ownerPanel_->style.dismissOnDeactivate; }
};

// ---------------------------------------------------------------- campo de texto

struct TextField
{
    std::wstring text;
    std::wstring placeholder;
    int caret = 0;
    int anchor = 0;
    float scrollX = 0;
    double blinkStart = 0;

    void set(std::wstring_view s);
    void clear() { set(L""); }
    bool hasSelection() const { return caret != anchor; }
    bool onKey(UINT vk, bool ctrl, bool shift); // true se tratou; `changed` indica edição
    bool onChar(wchar_t ch);                    // true se o texto mudou
    void draw(Ui& ui, const Rect& r, float sizeDip, int weight, bool focused);
    bool changed = false;

private:
    void insert(std::wstring_view s);
    void eraseSelection();
    int wordLeft(int pos) const;
    int wordRight(int pos) const;
};

// ---------------------------------------------------------------- menus

struct MenuItem
{
    std::wstring label;
    std::function<void()> action;
    wchar_t glyph = 0;
    std::wstring hint;
    bool separator = false;
    bool disabled = false;
    bool checked = false;
    bool header = false;
    bool danger = false;
    winrt::com_ptr<ID2D1Bitmap1> image;

    static MenuItem sep()
    {
        MenuItem m;
        m.separator = true;
        return m;
    }
    static MenuItem title(std::wstring text)
    {
        MenuItem m;
        m.label = std::move(text);
        m.header = true;
        return m;
    }
};

// Abre o menu de vidro junto à âncora (px de tela). align como em Panel::openAnchored.
void showMenu(std::vector<MenuItem> items, const RECT& anchor, int align = 0, bool above = false, float minWidthDip = 200);
void closeMenu();
bool menuOpen();

// Dica flutuante junto à âncora (px de tela); não recebe foco nem cliques.
void showHint(const std::wstring& text, const RECT& anchor, bool above = false, float maxWidthDip = 380.f);
void hideHint();

// Diálogo de confirmação em vidro.
void confirm(const std::wstring& title, const std::wstring& message, const std::wstring& okLabel, bool danger, std::function<void()> onOk);

// Ícones vetoriais próprios.
void drawLogo(gfx::Painter& p, const Rect& r, Color main, Color accent);
void drawControlIcon(gfx::Painter& p, const Rect& r, Color col);
void drawBattery(gfx::Painter& p, const Rect& r, float level, bool charging, Color col, Color fillCol);

void shutdownUi();

} // namespace ui
