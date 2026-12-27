// Camada gráfica: dispositivos D3D/D2D, compositor, superfícies, texto, vidro e animações.
#pragma once
#include "pch.h"

namespace gfx {

namespace wuc = winrt::Windows::UI::Composition;
namespace wfn = winrt::Windows::Foundation::Numerics;

// ---------------------------------------------------------------- cor

struct Color
{
    float r = 0, g = 0, b = 0, a = 1;
    constexpr Color() = default;
    constexpr Color(float r_, float g_, float b_, float a_ = 1) : r(r_), g(g_), b(b_), a(a_) {}
    constexpr Color alpha(float na) const { return { r, g, b, na }; }
    constexpr Color fade(float k) const { return { r, g, b, a * k }; }
    D2D1_COLOR_F d2d() const { return { r, g, b, a }; }
    winrt::Windows::UI::Color ui() const;
};
constexpr Color hex(uint32_t rgb, float a = 1)
{
    return { ((rgb >> 16) & 255) / 255.f, ((rgb >> 8) & 255) / 255.f, (rgb & 255) / 255.f, a };
}
Color mix(Color a, Color b, float t);

// ---------------------------------------------------------------- tema

struct Theme
{
    bool dark = true;
    Color text, text2, text3;   // primário, secundário, terciário
    Color accent, onAccent;
    Color hover, press;         // realce de itens
    Color sep;                  // separadores
    Color tile, tileStroke;     // cartões dentro de painéis
    Color field;                // campos e trilhas
    Color danger, good, warn;
};
const Theme& theme();
void refreshTheme(); // relê o tema do sistema e as preferências; atualiza os materiais
void onThemeChanged(std::function<void()> fn);

// ---------------------------------------------------------------- dispositivos

bool init(); // thread de UI, depois do DispatcherQueue
void shutdown();
wuc::Compositor& comp();
wuc::CompositionGraphicsDevice& graphicsDevice();
ID2D1Device* d2dDevice();
ID2D1DeviceContext* scratchDC(); // contexto compartilhado para criar recursos (thread de UI)
IDWriteFactory* dwrite();
bool blurAvailable();
void onDeviceReset(std::function<void()> fn); // redesenhar tudo
void checkDevice();                           // chama depois de retomar/desbloquear
void trimMemory();

// ---------------------------------------------------------------- texto

enum class Font { Text, Display, Icons };
enum Weight { Regular = 400, Medium = 500, Semibold = 600, Bold = 700 };

IDWriteTextFormat* textFormat(Font f, float px, int weight);
winrt::com_ptr<IDWriteTextLayout> textLayout(std::wstring_view s, Font f, float px, int weight, float maxW = 0, bool wrap = false);
D2D1_SIZE_F measureText(std::wstring_view s, Font f, float px, int weight, float maxW = 0, bool wrap = false);

// ---------------------------------------------------------------- imagens

// Pixels BGRA pré-multiplicados; podem ser produzidos em qualquer thread.
struct Pixels
{
    int w = 0, h = 0;
    std::vector<uint8_t> data;
    bool ok() const { return w > 0 && h > 0 && data.size() == (size_t)w * h * 4; }
};
Pixels pixelsFromHBITMAP(HBITMAP bmp);
Pixels pixelsFromHICON(HICON icon);
// Leva o quadrado (x0, y0, side) da origem a uma imagem size x size com filtro de qualidade.
// O quadrado pode sair da imagem: o que falta é transparente.
Pixels resample(const Pixels& src, float x0, float y0, float side, int size);
Pixels pixelsFromFile(const std::wstring& path, int maxSize = 0);
Pixels pixelsFromStream(IStream* stream, int maxSize = 0);
Pixels shellIcon(const std::wstring& parsingName, int size);   // ícone de um item do Shell (caminho ou shell:...)
Pixels stockIcon(SHSTOCKICONID id, int size);
winrt::com_ptr<ID2D1Bitmap1> bitmapFromPixels(const Pixels& px); // thread de UI

// ---------------------------------------------------------------- pintura

struct Painter
{
    ID2D1DeviceContext* dc = nullptr;
    winrt::com_ptr<ID2D1SolidColorBrush> brush;
    D2D1_MATRIX_3X2_F base{};

    explicit Painter(ID2D1DeviceContext* c);
    ID2D1SolidColorBrush* b(Color c);
    void fill(D2D1_RECT_F r, Color c);
    void fillRound(D2D1_RECT_F r, float radius, Color c);
    void strokeRound(D2D1_RECT_F r, float radius, Color c, float width = 1);
    void fillCircle(float cx, float cy, float radius, Color c);
    void strokeCircle(float cx, float cy, float radius, Color c, float width = 1);
    void line(float x0, float y0, float x1, float y1, Color c, float width = 1);
    void gradientV(D2D1_RECT_F r, float radius, Color top, Color bottom);
    // ha: 0 esquerda, 1 centro, 2 direita · va: 0 topo, 1 centro, 2 base
    void text(std::wstring_view s, D2D1_RECT_F r, Font f, float px, int weight, Color c, int ha = 0, int va = 1, bool wrap = false);
    void glyph(wchar_t g, D2D1_RECT_F r, float px, Color c);
    void bitmap(ID2D1Bitmap* bmp, D2D1_RECT_F r, float opacity = 1);
    void bitmapRound(ID2D1Bitmap* bmp, D2D1_RECT_F r, float radius, float opacity = 1);
    void pushClip(D2D1_RECT_F r);
    void popClip();
    void geometry(ID2D1Geometry* g, Color c);
    void strokeGeometry(ID2D1Geometry* g, Color c, float width, bool roundCaps = true);
};

ID2D1Factory1* d2dFactory();

// Superfície de desenho do compositor.
class Surface
{
public:
    bool ensure(int w, int h); // cria ou redimensiona; true se mudou
    bool draw(const std::function<void(Painter&)>& fn);
    wuc::CompositionSurfaceBrush brush();
    int width() const { return w_; }
    int height() const { return h_; }
    explicit operator bool() const { return surface_ != nullptr; }
    void reset();

private:
    wuc::CompositionDrawingSurface surface_{ nullptr };
    wuc::CompositionSurfaceBrush brush_{ nullptr };
    int w_ = 0, h_ = 0;
};

// ---------------------------------------------------------------- vidro

enum class Material { Bar, Dock, Panel, Menu, Hud, Scrim };

// Conjunto de visuais de uma peça de vidro: sombra + fundo desfocado + brilho de borda.
struct GlassNode
{
    wuc::ContainerVisual root{ nullptr }; // posicione/anime este
    wuc::SpriteVisual shadow{ nullptr };
    wuc::ContainerVisual body{ nullptr }; // recortado; coloque o conteúdo aqui
    wuc::SpriteVisual glass{ nullptr };
    wuc::ShapeVisual rim{ nullptr };
    wuc::CompositionRoundedRectangleGeometry clipGeo{ nullptr }, rimGeo{ nullptr }, innerGeo{ nullptr };
    wuc::CompositionSpriteShape rimShape{ nullptr }, innerShape{ nullptr };
    Material material = Material::Panel;
    float radius = 0;
    float shadowSize = 0;
    float shadowAlpha = 0.5f;

    void create(Material m, float w, float h, float radiusPx, float shadowPx, float shadowAlpha = 0.5f);
    void resize(float w, float h);
    void setRadius(float radiusPx);
    void refresh(); // reaplica material e cores do tema
    void destroy();
    ~GlassNode() { destroy(); }
    GlassNode() = default;
    GlassNode(const GlassNode&) = delete;
    GlassNode& operator=(const GlassNode&) = delete;
};

wuc::CompositionBrush materialBrush(Material m);
wuc::CompositionBrush shadowBrush(float radiusPx, float sizePx, float alpha);

// ---------------------------------------------------------------- animação

enum class Ease { Out, InOut, In, Back, Linear, OutStrong };
bool motion(); // falso quando "reduzir movimento" está ligado
wuc::CompositionEasingFunction easing(Ease e);
void animScalar(const wuc::CompositionObject& o, const wchar_t* prop, float to, int ms, Ease e = Ease::Out, int delayMs = 0);
void animScalarFrom(const wuc::CompositionObject& o, const wchar_t* prop, float from, float to, int ms, Ease e = Ease::Out, int delayMs = 0);
void animVec3(const wuc::CompositionObject& o, const wchar_t* prop, wfn::float3 to, int ms, Ease e = Ease::Out, int delayMs = 0);
void animVec3From(const wuc::CompositionObject& o, const wchar_t* prop, wfn::float3 from, wfn::float3 to, int ms, Ease e = Ease::Out, int delayMs = 0);
void animVec2(const wuc::CompositionObject& o, const wchar_t* prop, wfn::float2 to, int ms, Ease e = Ease::Out, int delayMs = 0);
void spring3(const wuc::CompositionObject& o, const wchar_t* prop, wfn::float3 to, float damping = 0.6f, int periodMs = 50);
// Coleção de animações implícitas: tipos 's' escalar, '2' vec2, '3' vec3.
wuc::ImplicitAnimationCollection implicit(std::initializer_list<std::pair<const wchar_t*, char>> props, int ms, Ease e = Ease::Out);
// Executa `body` e chama `done` quando as animações iniciadas nele terminarem.
void batch(const std::function<void()>& body, std::function<void()> done);

} // namespace gfx
