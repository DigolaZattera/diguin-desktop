#include "pch.h"
#include "gfx.h"
#include "fx.h"
#include "config.h"
#include "util.h"

namespace gfx {

using namespace winrt;
namespace abi_comp = ABI::Windows::UI::Composition;
namespace wgdx = winrt::Windows::Graphics::DirectX;

namespace {

struct State
{
    com_ptr<ID3D11Device> d3d;
    com_ptr<ID2D1Factory1> factory;
    com_ptr<ID2D1Device> d2d;
    com_ptr<ID2D1DeviceContext> scratch;
    com_ptr<IDWriteFactory> dw;
    wuc::Compositor comp{ nullptr };
    wuc::CompositionGraphicsDevice gdev{ nullptr };
    wuc::CompositionEffectFactory glassFactory{ nullptr }, scrimFactory{ nullptr };
    bool effectsSupported = true;
    bool blur = true;
    bool resetting = false;
    Theme theme;
    std::vector<std::function<void()>> resetListeners, themeListeners;
    std::map<std::tuple<int, int, int>, com_ptr<IDWriteTextFormat>> formats;
    std::map<IDWriteTextFormat*, com_ptr<IDWriteInlineObject>> ellipsis;
    std::wstring fontText = L"Segoe UI", fontDisplay = L"Segoe UI", fontIcons = L"Segoe MDL2 Assets";
    std::map<int, wuc::CompositionBrush> materials;
    std::map<std::tuple<int, int, int>, wuc::CompositionBrush> shadows;
    std::unordered_set<GlassNode*> nodes;
    std::map<int, wuc::CompositionEasingFunction> easings;
};

State* g = nullptr;

bool fontExists(const wchar_t* family)
{
    com_ptr<IDWriteFontCollection> fonts;
    if (FAILED(g->dw->GetSystemFontCollection(fonts.put(), FALSE))) return false;
    UINT32 index = 0;
    BOOL exists = FALSE;
    fonts->FindFamilyName(family, &index, &exists);
    return exists != FALSE;
}

bool createDevices()
{
    g->d3d = nullptr;
    g->d2d = nullptr;
    g->scratch = nullptr;
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    wchar_t mode[8]{};
    bool software = GetEnvironmentVariableW(L"DIGUIN_WARP", mode, 8) > 0 && mode[0] == L'1';
    HRESULT hr = E_FAIL;
    if (!software) hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, nullptr, 0, D3D11_SDK_VERSION, g->d3d.put(), nullptr, nullptr);
    if (FAILED(hr)) hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, nullptr, 0, D3D11_SDK_VERSION, g->d3d.put(), nullptr, nullptr);
    if (FAILED(hr)) return false;
    auto dxgi = g->d3d.as<IDXGIDevice>();
    if (FAILED(g->factory->CreateDevice(dxgi.get(), g->d2d.put()))) return false;
    g->d2d->SetMaximumTextureMemory(48ull * 1024 * 1024);
    if (FAILED(g->d2d->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, g->scratch.put()))) return false;
    return true;
}

void buildFactories()
{
    g->glassFactory = nullptr;
    g->scrimFactory = nullptr;
    if (!g->effectsSupported) return;
    try
    {
        auto sat = fx::Saturation(L"Sat", 1.6f, fx::Param(L"backdrop"));
        auto tint = fx::Flood(L"Tint", 0.1f, 0.1f, 0.12f, 0.5f);
        auto over = fx::Over(L"Glass", { fx::Src(sat), fx::Src(tint) });
        g->glassFactory = g->comp.CreateEffectFactory(over.as<fx::wge::IGraphicsEffect>(), { L"Tint.Color", L"Sat.Saturation" });

        auto blur = fx::Blur(L"Blur", 24.0f, fx::Param(L"backdrop"));
        auto sat2 = fx::Saturation(L"Sat", 1.4f, fx::Src(blur));
        auto tint2 = fx::Flood(L"Tint", 0.05f, 0.05f, 0.07f, 0.4f);
        auto over2 = fx::Over(L"Scrim", { fx::Src(sat2), fx::Src(tint2) });
        g->scrimFactory = g->comp.CreateEffectFactory(over2.as<fx::wge::IGraphicsEffect>(), { L"Tint.Color", L"Sat.Saturation", L"Blur.BlurAmount" });
    }
    catch (...)
    {
        g->glassFactory = nullptr;
        g->scrimFactory = nullptr;
        g->effectsSupported = false;
    }
}

Color materialTint(Material m, bool dark, float k, float& saturation)
{
    saturation = dark ? 1.7f : 1.45f;
    Color c;
    switch (m)
    {
    case Material::Bar: c = dark ? Color(0.055f, 0.065f, 0.085f, 0.44f) : Color(1, 1, 1, 0.52f); break;
    case Material::Dock: c = dark ? Color(0.10f, 0.11f, 0.14f, 0.40f) : Color(1, 1, 1, 0.44f); break;
    case Material::Panel: c = dark ? Color(0.085f, 0.095f, 0.125f, 0.64f) : Color(0.965f, 0.968f, 0.978f, 0.74f); break;
    case Material::Menu: c = dark ? Color(0.10f, 0.11f, 0.14f, 0.72f) : Color(0.975f, 0.978f, 0.985f, 0.82f); break;
    case Material::Hud: c = dark ? Color(0.07f, 0.075f, 0.095f, 0.56f) : Color(0.96f, 0.96f, 0.97f, 0.62f); break;
    case Material::Scrim: c = dark ? Color(0.02f, 0.03f, 0.05f, 0.42f) : Color(0.88f, 0.90f, 0.94f, 0.36f); break;
    }
    c.a = std::clamp(c.a * k, 0.08f, 0.96f);
    return c;
}

thread_local com_ptr<IWICImagingFactory> t_wic;
IWICImagingFactory* wicFactory()
{
    if (!t_wic) CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(t_wic.put()));
    return t_wic.get();
}

Pixels pixelsFromWic(IWICBitmapSource* source, int maxSize)
{
    Pixels px;
    IWICImagingFactory* wic = wicFactory();
    if (!wic || !source) return px;
    UINT w = 0, h = 0;
    source->GetSize(&w, &h);
    if (!w || !h) return px;
    com_ptr<IWICBitmapSource> src;
    src.copy_from(source);
    if (maxSize > 0 && ((int)w > maxSize || (int)h > maxSize))
    {
        double k = (double)maxSize / (double)std::max(w, h);
        UINT nw = std::max(1u, (UINT)std::lround(w * k)), nh = std::max(1u, (UINT)std::lround(h * k));
        com_ptr<IWICBitmapScaler> scaler;
        if (SUCCEEDED(wic->CreateBitmapScaler(scaler.put())) && SUCCEEDED(scaler->Initialize(src.get(), nw, nh, WICBitmapInterpolationModeFant)))
        {
            src = scaler;
            w = nw;
            h = nh;
        }
    }
    com_ptr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(conv.put()))) return px;
    if (FAILED(conv->Initialize(src.get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) return px;
    px.w = (int)w;
    px.h = (int)h;
    px.data.resize((size_t)w * h * 4);
    if (FAILED(conv->CopyPixels(nullptr, w * 4, (UINT)px.data.size(), px.data.data()))) px = {};
    return px;
}

} // namespace

// ---------------------------------------------------------------- cor / tema

winrt::Windows::UI::Color Color::ui() const
{
    auto ch = [](float v) { return (uint8_t)std::clamp((int)std::lround(v * 255.f), 0, 255); };
    return { ch(a), ch(r), ch(g), ch(b) };
}

Color mix(Color a, Color b, float t)
{
    return { a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t };
}

const Theme& theme() { return g->theme; }

void onThemeChanged(std::function<void()> fn) { g->themeListeners.push_back(std::move(fn)); }

void refreshTheme()
{
    const wchar_t* key = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
    bool dark = true;
    if (cfg().theme == 1)
        dark = true;
    else if (cfg().theme == 2)
        dark = false;
    else
        dark = util::regDword(HKEY_CURRENT_USER, key, L"SystemUsesLightTheme").value_or(0) == 0;

    Theme t;
    t.dark = dark;
    const auto& pal = accentPalette();
    t.accent = hex(pal[std::clamp(cfg().accent, 0, (int)pal.size() - 1)].rgb);
    t.onAccent = Color(1, 1, 1, 1);
    t.danger = hex(0xFF453A);
    t.good = hex(0x30D158);
    t.warn = hex(0xFFD60A);
    if (dark)
    {
        t.text = Color(1, 1, 1, 0.96f);
        t.text2 = Color(1, 1, 1, 0.64f);
        t.text3 = Color(1, 1, 1, 0.40f);
        t.hover = Color(1, 1, 1, 0.10f);
        t.press = Color(1, 1, 1, 0.17f);
        t.sep = Color(1, 1, 1, 0.10f);
        t.tile = Color(1, 1, 1, 0.075f);
        t.tileStroke = Color(1, 1, 1, 0.07f);
        t.field = Color(1, 1, 1, 0.11f);
    }
    else
    {
        t.text = Color(0, 0, 0, 0.88f);
        t.text2 = Color(0, 0, 0, 0.60f);
        t.text3 = Color(0, 0, 0, 0.38f);
        t.hover = Color(0, 0, 0, 0.07f);
        t.press = Color(0, 0, 0, 0.12f);
        t.sep = Color(0, 0, 0, 0.10f);
        t.tile = Color(1, 1, 1, 0.55f);
        t.tileStroke = Color(0, 0, 0, 0.06f);
        t.field = Color(0, 0, 0, 0.08f);
    }
    g->theme = t;

    bool transparency = util::regDword(HKEY_CURRENT_USER, key, L"EnableTransparency").value_or(1) != 0;
    g->blur = g->effectsSupported && g->glassFactory && transparency && !cfg().reduceTransparency;

    g->materials.clear();
    auto nodes = g->nodes;
    for (auto* n : nodes) n->refresh();
    auto listeners = g->themeListeners;
    for (auto& fn : listeners)
        if (fn) fn();
}

// ---------------------------------------------------------------- dispositivos

bool init()
{
    if (g) return true;
    g = new State();
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), nullptr, g->factory.put_void()))) return false;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<::IUnknown**>(g->dw.put())))) return false;
    if (!createDevices()) return false;

    if (fontExists(L"Segoe UI Variable Text")) g->fontText = L"Segoe UI Variable Text";
    if (fontExists(L"Segoe UI Variable Display")) g->fontDisplay = L"Segoe UI Variable Display";
    if (fontExists(L"Segoe Fluent Icons")) g->fontIcons = L"Segoe Fluent Icons";

    try
    {
        g->comp = wuc::Compositor();
        check_hresult(g->comp.as<abi_comp::ICompositorInterop>()->CreateGraphicsDevice(g->d2d.get(), reinterpret_cast<abi_comp::ICompositionGraphicsDevice**>(put_abi(g->gdev))));
        g->gdev.RenderingDeviceReplaced([](auto&&, auto&&) {
            util::post([] {
                if (!g) return;
                g->shadows.clear();
                auto nodes = g->nodes;
                for (auto* n : nodes) n->refresh();
                auto listeners = g->resetListeners;
                for (auto& fn : listeners)
                    if (fn) fn();
            });
        });
    }
    catch (...)
    {
        return false;
    }

    try
    {
        auto caps = wuc::CompositionCapabilities::GetForCurrentView();
        g->effectsSupported = caps.AreEffectsSupported();
    }
    catch (...)
    {
        // Sem CoreWindow (app Win32): assume suporte; a criação do efeito confirma.
        g->effectsSupported = true;
    }
    buildFactories();
    refreshTheme();
    return true;
}

void shutdown()
{
    if (!g) return;
    g->nodes.clear();
    delete g;
    g = nullptr;
}

wuc::Compositor& comp() { return g->comp; }
wuc::CompositionGraphicsDevice& graphicsDevice() { return g->gdev; }
ID2D1Device* d2dDevice() { return g->d2d.get(); }
ID2D1DeviceContext* scratchDC() { return g->scratch.get(); }
ID2D1Factory1* d2dFactory() { return g->factory.get(); }
IDWriteFactory* dwrite() { return g->dw.get(); }
bool blurAvailable() { return g->blur; }
void onDeviceReset(std::function<void()> fn) { g->resetListeners.push_back(std::move(fn)); }

static void recoverDevice()
{
    if (!g || g->resetting) return;
    g->resetting = true;
    util::post([] {
        if (!g) return;
        util::log(L"gfx: dispositivo perdido, recriando");
        if (createDevices())
        {
            auto interop = g->gdev.as<abi_comp::ICompositionGraphicsDeviceInterop>();
            interop->SetRenderingDevice(g->d2d.get()); // dispara RenderingDeviceReplaced
        }
        g->resetting = false;
    });
}

void checkDevice()
{
    if (!g || !g->d3d) return;
    if (FAILED(g->d3d->GetDeviceRemovedReason())) recoverDevice();
}

void trimMemory()
{
    if (!g || !g->d3d) return;
    if (g->d2d) g->d2d->ClearResources(0);
    if (auto dxgi3 = g->d3d.try_as<IDXGIDevice3>()) dxgi3->Trim();
}

// ---------------------------------------------------------------- texto

IDWriteTextFormat* textFormat(Font f, float px, int weight)
{
    auto key = std::make_tuple((int)f, (int)std::lround(px * 4), weight);
    auto it = g->formats.find(key);
    if (it != g->formats.end()) return it->second.get();
    const std::wstring& family = f == Font::Icons ? g->fontIcons : (f == Font::Display ? g->fontDisplay : g->fontText);
    com_ptr<IDWriteTextFormat> fmt;
    g->dw->CreateTextFormat(family.c_str(), nullptr, (DWRITE_FONT_WEIGHT)weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px, L"pt-BR", fmt.put());
    IDWriteTextFormat* raw = fmt.get();
    g->formats[key] = std::move(fmt);
    return raw;
}

com_ptr<IDWriteTextLayout> textLayout(std::wstring_view s, Font f, float px, int weight, float maxW, bool wrap)
{
    IDWriteTextFormat* fmt = textFormat(f, px, weight);
    com_ptr<IDWriteTextLayout> layout;
    if (!fmt) return layout;
    float w = maxW > 0 ? maxW : 100000.f;
    if (FAILED(g->dw->CreateTextLayout(s.data(), (UINT32)s.size(), fmt, w, 100000.f, layout.put()))) return layout;
    layout->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    if (!wrap && maxW > 0)
    {
        auto& sign = g->ellipsis[fmt];
        if (!sign) g->dw->CreateEllipsisTrimmingSign(fmt, sign.put());
        DWRITE_TRIMMING trim{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
        layout->SetTrimming(&trim, sign.get());
    }
    return layout;
}

D2D1_SIZE_F measureText(std::wstring_view s, Font f, float px, int weight, float maxW, bool wrap)
{
    auto layout = textLayout(s, f, px, weight, maxW, wrap);
    if (!layout) return { 0, 0 };
    DWRITE_TEXT_METRICS m{};
    layout->GetMetrics(&m);
    return { m.widthIncludingTrailingWhitespace, m.height };
}

// ---------------------------------------------------------------- imagens

Pixels pixelsFromHBITMAP(HBITMAP bmp)
{
    Pixels px;
    BITMAP bm{};
    if (!bmp || !GetObjectW(bmp, sizeof(bm), &bm) || bm.bmWidth <= 0 || bm.bmHeight <= 0) return px;
    px.w = bm.bmWidth;
    px.h = bm.bmHeight;
    px.data.resize((size_t)px.w * px.h * 4);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = px.w;
    bi.bmiHeader.biHeight = -px.h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    HDC dc = GetDC(nullptr);
    int got = GetDIBits(dc, bmp, 0, px.h, px.data.data(), &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc);
    if (got != px.h) return {};
    // bitmaps sem canal alfa chegam com alfa zerado: torna opaco
    bool anyAlpha = false;
    for (size_t i = 3; i < px.data.size(); i += 4)
    {
        if (px.data[i])
        {
            anyAlpha = true;
            break;
        }
    }
    if (!anyAlpha)
    {
        for (size_t i = 3; i < px.data.size(); i += 4) px.data[i] = 255;
        return px;
    }
    // O Shell entrega os ícones com a cor "pura", sem multiplicar pela transparência; o desenho
    // espera a cor já multiplicada. Sem esta conversão a borda suave vira um contorno claro e serrilhado.
    // Cor maior que o alfa só existe na forma pura.
    bool straight = false;
    for (size_t i = 0; i < px.data.size() && !straight; i += 4)
    {
        uint8_t a = px.data[i + 3];
        straight = px.data[i] > a || px.data[i + 1] > a || px.data[i + 2] > a;
    }
    if (straight)
        for (size_t i = 0; i < px.data.size(); i += 4)
        {
            unsigned a = px.data[i + 3];
            for (int c = 0; c < 3; ++c) px.data[i + c] = (uint8_t)((px.data[i + c] * a + 127) / 255);
        }
    return px;
}

Pixels resample(const Pixels& src, float x0, float y0, float side, int size)
{
    Pixels out;
    if (!src.ok() || size <= 0 || side <= 0) return out;
    struct Tap
    {
        int first = 0;
        std::vector<float> w;
    };
    // Catmull-Rom; ao reduzir, o filtro alarga junto e cada pixel de saída média toda a área que cobre
    auto taps = [&](float origin) {
        std::vector<Tap> t(size);
        float scale = side / size, wide = std::max(1.f, scale);
        for (int i = 0; i < size; ++i)
        {
            float c = origin + (i + 0.5f) * scale - 0.5f;
            int a = (int)std::ceil(c - 2 * wide), b = (int)std::floor(c + 2 * wide);
            t[i].first = a;
            float sum = 0;
            for (int k = a; k <= b; ++k)
            {
                float d = std::fabs(k - c) / wide;
                float w = d < 1 ? (1.5f * d - 2.5f) * d * d + 1 : d < 2 ? ((-0.5f * d + 2.5f) * d - 4) * d + 2 : 0;
                t[i].w.push_back(w);
                sum += w;
            }
            if (sum != 0)
                for (float& w : t[i].w) w /= sum;
        }
        return t;
    };
    auto tx = taps(x0), ty = taps(y0);
    std::vector<float> mid((size_t)size * src.h * 4, 0.f);
    for (int y = 0; y < src.h; ++y)
    {
        const uint8_t* row = src.data.data() + (size_t)y * src.w * 4;
        float* o = mid.data() + (size_t)y * size * 4;
        for (int x = 0; x < size; ++x, o += 4)
            for (size_t k = 0; k < tx[x].w.size(); ++k)
            {
                int sx = tx[x].first + (int)k;
                if (sx < 0 || sx >= src.w) continue;
                for (int c = 0; c < 4; ++c) o[c] += row[sx * 4 + c] * tx[x].w[k];
            }
    }
    out.w = out.h = size;
    out.data.resize((size_t)size * size * 4);
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x)
        {
            float v[4]{};
            for (size_t k = 0; k < ty[y].w.size(); ++k)
            {
                int sy = ty[y].first + (int)k;
                if (sy < 0 || sy >= src.h) continue;
                const float* m = mid.data() + ((size_t)sy * size + x) * 4;
                for (int c = 0; c < 4; ++c) v[c] += m[c] * ty[y].w[k];
            }
            uint8_t* o = out.data.data() + ((size_t)y * size + x) * 4;
            float a = std::clamp(v[3], 0.f, 255.f);
            for (int c = 0; c < 3; ++c) o[c] = (uint8_t)std::lround(std::clamp(v[c], 0.f, a)); // cor nunca passa do alfa
            o[3] = (uint8_t)std::lround(a);
        }
    return out;
}

Pixels pixelsFromHICON(HICON icon)
{
    IWICImagingFactory* wic = wicFactory();
    if (!wic || !icon) return {};
    com_ptr<IWICBitmap> bmp;
    if (FAILED(wic->CreateBitmapFromHICON(icon, bmp.put()))) return {};
    return pixelsFromWic(bmp.get(), 0);
}

Pixels pixelsFromFile(const std::wstring& path, int maxSize)
{
    IWICImagingFactory* wic = wicFactory();
    if (!wic) return {};
    com_ptr<IWICBitmapDecoder> dec;
    if (FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, dec.put()))) return {};
    com_ptr<IWICBitmapFrameDecode> frame;
    if (FAILED(dec->GetFrame(0, frame.put()))) return {};
    return pixelsFromWic(frame.get(), maxSize);
}

Pixels pixelsFromStream(IStream* stream, int maxSize)
{
    IWICImagingFactory* wic = wicFactory();
    if (!wic || !stream) return {};
    com_ptr<IWICBitmapDecoder> dec;
    if (FAILED(wic->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnDemand, dec.put()))) return {};
    com_ptr<IWICBitmapFrameDecode> frame;
    if (FAILED(dec->GetFrame(0, frame.put()))) return {};
    return pixelsFromWic(frame.get(), maxSize);
}

Pixels shellIcon(const std::wstring& parsingName, int size)
{
    com_ptr<IShellItemImageFactory> factory;
    if (FAILED(SHCreateItemFromParsingName(parsingName.c_str(), nullptr, IID_PPV_ARGS(factory.put())))) return {};
    HBITMAP bmp = nullptr;
    HRESULT hr = factory->GetImage(SIZE{ size, size }, SIIGBF_ICONONLY, &bmp);
    if (FAILED(hr) || !bmp) return {};
    Pixels px = pixelsFromHBITMAP(bmp);
    DeleteObject(bmp);
    return px;
}

Pixels stockIcon(SHSTOCKICONID id, int size)
{
    SHSTOCKICONINFO info{ sizeof(info) };
    if (FAILED(SHGetStockIconInfo(id, SHGSI_ICONLOCATION, &info))) return {};
    HICON icon = nullptr;
    if (FAILED(SHDefExtractIconW(info.szPath, info.iIcon, 0, &icon, nullptr, size)) || !icon) return {};
    Pixels px = pixelsFromHICON(icon);
    DestroyIcon(icon);
    return px;
}

com_ptr<ID2D1Bitmap1> bitmapFromPixels(const Pixels& px)
{
    com_ptr<ID2D1Bitmap1> bmp;
    if (!px.ok() || !g || !g->scratch) return bmp;
    D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    g->scratch->CreateBitmap(D2D1::SizeU(px.w, px.h), px.data.data(), px.w * 4, &props, bmp.put());
    return bmp;
}

// ---------------------------------------------------------------- Painter

Painter::Painter(ID2D1DeviceContext* c) : dc(c)
{
    dc->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 1), brush.put());
    dc->GetTransform(&base);
}

ID2D1SolidColorBrush* Painter::b(Color c)
{
    brush->SetColor(c.d2d());
    return brush.get();
}

void Painter::fill(D2D1_RECT_F r, Color c) { dc->FillRectangle(r, b(c)); }

void Painter::fillRound(D2D1_RECT_F r, float radius, Color c)
{
    if (radius <= 0.01f)
        dc->FillRectangle(r, b(c));
    else
        dc->FillRoundedRectangle(D2D1::RoundedRect(r, radius, radius), b(c));
}

void Painter::strokeRound(D2D1_RECT_F r, float radius, Color c, float width)
{
    float h = width / 2;
    D2D1_RECT_F rr{ r.left + h, r.top + h, r.right - h, r.bottom - h };
    dc->DrawRoundedRectangle(D2D1::RoundedRect(rr, std::max(0.f, radius - h), std::max(0.f, radius - h)), b(c), width);
}

void Painter::fillCircle(float cx, float cy, float radius, Color c) { dc->FillEllipse(D2D1::Ellipse({ cx, cy }, radius, radius), b(c)); }

void Painter::strokeCircle(float cx, float cy, float radius, Color c, float width) { dc->DrawEllipse(D2D1::Ellipse({ cx, cy }, radius, radius), b(c), width); }

void Painter::line(float x0, float y0, float x1, float y1, Color c, float width) { dc->DrawLine({ x0, y0 }, { x1, y1 }, b(c), width); }

void Painter::gradientV(D2D1_RECT_F r, float radius, Color top, Color bottom)
{
    D2D1_GRADIENT_STOP stops[2] = { { 0, top.d2d() }, { 1, bottom.d2d() } };
    com_ptr<ID2D1GradientStopCollection> col;
    if (FAILED(dc->CreateGradientStopCollection(stops, 2, col.put()))) return;
    com_ptr<ID2D1LinearGradientBrush> lg;
    if (FAILED(dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({ r.left, r.top }, { r.left, r.bottom }), col.get(), lg.put()))) return;
    if (radius > 0.01f)
        dc->FillRoundedRectangle(D2D1::RoundedRect(r, radius, radius), lg.get());
    else
        dc->FillRectangle(r, lg.get());
}

void Painter::text(std::wstring_view s, D2D1_RECT_F r, Font f, float px, int weight, Color c, int ha, int va, bool wrap)
{
    if (s.empty() || r.right <= r.left) return;
    auto layout = textLayout(s, f, px, weight, r.right - r.left, wrap);
    if (!layout) return;
    DWRITE_TEXT_METRICS m{};
    layout->GetMetrics(&m);
    float x = r.left, y = r.top;
    if (wrap)
    {
        layout->SetTextAlignment(ha == 1 ? DWRITE_TEXT_ALIGNMENT_CENTER : (ha == 2 ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING));
    }
    else
    {
        if (ha == 1)
            x = r.left + ((r.right - r.left) - m.width) / 2;
        else if (ha == 2)
            x = r.right - m.width;
    }
    if (va == 1)
        y = r.top + ((r.bottom - r.top) - m.height) / 2;
    else if (va == 2)
        y = r.bottom - m.height;
    dc->DrawTextLayout({ std::round(x), std::round(y) }, layout.get(), b(c), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
}

void Painter::glyph(wchar_t gch, D2D1_RECT_F r, float px, Color c)
{
    wchar_t s[2] = { gch, 0 };
    auto layout = textLayout(std::wstring_view(s, 1), Font::Icons, px, Regular, 0, false);
    if (!layout) return;
    DWRITE_TEXT_METRICS m{};
    layout->GetMetrics(&m);
    float x = r.left + ((r.right - r.left) - m.width) / 2;
    float y = r.top + ((r.bottom - r.top) - m.height) / 2;
    dc->DrawTextLayout({ std::round(x), std::round(y) }, layout.get(), b(c), D2D1_DRAW_TEXT_OPTIONS_NONE);
}

void Painter::bitmap(ID2D1Bitmap* bmp, D2D1_RECT_F r, float opacity)
{
    if (!bmp) return;
    // Imagem já no tamanho certo: encaixa nos pixels da tela e copia sem refazer a conta (que borraria).
    D2D1_SIZE_U sz = bmp->GetPixelSize();
    D2D1_MATRIX_3X2_F m;
    dc->GetTransform(&m);
    bool plain = std::fabs(m._11 - 1) < 1e-4f && std::fabs(m._22 - 1) < 1e-4f && std::fabs(m._12) < 1e-4f && std::fabs(m._21) < 1e-4f;
    if (plain && std::fabs(r.right - r.left - sz.width) < 0.75f && std::fabs(r.bottom - r.top - sz.height) < 0.75f)
    {
        float x = std::round(r.left + m._31) - m._31, y = std::round(r.top + m._32) - m._32;
        D2D1_RECT_F snap{ x, y, x + sz.width, y + sz.height };
        dc->DrawBitmap(bmp, &snap, opacity, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR, nullptr, nullptr);
        return;
    }
    dc->DrawBitmap(bmp, &r, opacity, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr, nullptr);
}

void Painter::bitmapRound(ID2D1Bitmap* bmp, D2D1_RECT_F r, float radius, float opacity)
{
    if (!bmp) return;
    com_ptr<ID2D1BitmapBrush1> bb;
    if (FAILED(dc->CreateBitmapBrush(bmp, bb.put()))) return;
    D2D1_SIZE_F sz = bmp->GetSize();
    if (sz.width <= 0 || sz.height <= 0) return;
    // cobre o retângulo mantendo a proporção (corte central)
    float k = std::max((r.right - r.left) / sz.width, (r.bottom - r.top) / sz.height);
    float ox = r.left + ((r.right - r.left) - sz.width * k) / 2, oy = r.top + ((r.bottom - r.top) - sz.height * k) / 2;
    bb->SetTransform(D2D1::Matrix3x2F::Scale(k, k) * D2D1::Matrix3x2F::Translation(ox, oy));
    bb->SetInterpolationMode1(D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
    bb->SetOpacity(opacity);
    dc->FillRoundedRectangle(D2D1::RoundedRect(r, radius, radius), bb.get());
}

void Painter::pushClip(D2D1_RECT_F r) { dc->PushAxisAlignedClip(r, D2D1_ANTIALIAS_MODE_ALIASED); }
void Painter::popClip() { dc->PopAxisAlignedClip(); }

void Painter::geometry(ID2D1Geometry* geo, Color c)
{
    if (geo) dc->FillGeometry(geo, b(c));
}

void Painter::strokeGeometry(ID2D1Geometry* geo, Color c, float width, bool roundCaps)
{
    if (!geo) return;
    static com_ptr<ID2D1StrokeStyle> round;
    if (roundCaps && !round)
    {
        D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
        g->factory->CreateStrokeStyle(sp, nullptr, 0, round.put());
    }
    dc->DrawGeometry(geo, b(c), width, roundCaps ? round.get() : nullptr);
}

// ---------------------------------------------------------------- Surface

bool Surface::ensure(int w, int h)
{
    w = std::max(1, w);
    h = std::max(1, h);
    if (surface_ && w == w_ && h == h_) return false;
    try
    {
        if (!surface_)
        {
            surface_ = g->gdev.CreateDrawingSurface({ (float)w, (float)h }, wgdx::DirectXPixelFormat::B8G8R8A8UIntNormalized, wgdx::DirectXAlphaMode::Premultiplied);
            if (brush_) brush_.Surface(surface_);
        }
        else
        {
            surface_.Resize({ w, h });
        }
    }
    catch (...)
    {
        recoverDevice();
        return false;
    }
    w_ = w;
    h_ = h;
    return true;
}

bool Surface::draw(const std::function<void(Painter&)>& fn)
{
    if (!surface_) return false;
    auto interop = surface_.as<abi_comp::ICompositionDrawingSurfaceInterop>();
    com_ptr<ID2D1DeviceContext> dc;
    POINT off{};
    HRESULT hr = interop->BeginDraw(nullptr, __uuidof(ID2D1DeviceContext), dc.put_void(), &off);
    if (FAILED(hr))
    {
        if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || hr == D2DERR_RECREATE_TARGET) recoverDevice();
        return false;
    }
    dc->SetTransform(D2D1::Matrix3x2F::Translation((float)off.x, (float)off.y));
    dc->PushAxisAlignedClip(D2D1::RectF(0, 0, (float)w_, (float)h_), D2D1_ANTIALIAS_MODE_ALIASED);
    dc->Clear(D2D1::ColorF(0, 0, 0, 0));
    dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    {
        Painter p(dc.get());
        fn(p);
    }
    dc->PopAxisAlignedClip();
    hr = interop->EndDraw();
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || hr == D2DERR_RECREATE_TARGET) recoverDevice();
    return SUCCEEDED(hr);
}

wuc::CompositionSurfaceBrush Surface::brush()
{
    if (!brush_)
    {
        brush_ = surface_ ? g->comp.CreateSurfaceBrush(surface_) : g->comp.CreateSurfaceBrush();
        brush_.Stretch(wuc::CompositionStretch::Fill);
    }
    return brush_;
}

void Surface::reset()
{
    surface_ = nullptr;
    brush_ = nullptr;
    w_ = h_ = 0;
}

// ---------------------------------------------------------------- vidro

wuc::CompositionBrush materialBrush(Material m)
{
    auto it = g->materials.find((int)m);
    if (it != g->materials.end()) return it->second;
    float sat = 1.6f;
    Color tint = materialTint(m, g->theme.dark, cfg().glass, sat);
    wuc::CompositionBrush result{ nullptr };
    if (g->blur)
    {
        try
        {
            auto& factory = m == Material::Scrim ? g->scrimFactory : g->glassFactory;
            auto brush = factory.CreateBrush();
            brush.SetSourceParameter(L"backdrop", g->comp.CreateHostBackdropBrush());
            brush.Properties().InsertColor(L"Tint.Color", tint.ui());
            brush.Properties().InsertScalar(L"Sat.Saturation", sat);
            result = brush;
        }
        catch (...)
        {
            result = nullptr;
        }
    }
    if (!result)
    {
        Color solid = tint;
        solid.a = m == Material::Scrim ? 0.80f : 0.95f;
        result = g->comp.CreateColorBrush(solid.ui());
    }
    g->materials.insert_or_assign((int)m, result);
    return result;
}

wuc::CompositionBrush shadowBrush(float radiusPx, float sizePx, float alpha)
{
    auto key = std::make_tuple((int)std::lround(radiusPx), (int)std::lround(sizePx), (int)std::lround(alpha * 100));
    auto it = g->shadows.find(key);
    if (it != g->shadows.end()) return it->second;

    int m = (int)std::ceil(sizePx);
    int core = (int)std::ceil(radiusPx) + 2;
    int dim = 2 * (m + core);
    Surface surf;
    surf.ensure(dim, dim);

    com_ptr<ID2D1Bitmap1> shape;
    D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    ID2D1DeviceContext* sc = g->scratch.get();
    if (SUCCEEDED(sc->CreateBitmap(D2D1::SizeU(dim, dim), nullptr, 0, &bp, shape.put())))
    {
        sc->SetTarget(shape.get());
        sc->BeginDraw();
        sc->SetTransform(D2D1::Matrix3x2F::Identity());
        sc->Clear(D2D1::ColorF(0, 0, 0, 0));
        com_ptr<ID2D1SolidColorBrush> black;
        sc->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, alpha), black.put());
        sc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF((float)m, (float)m, (float)(dim - m), (float)(dim - m)), radiusPx, radiusPx), black.get());
        sc->EndDraw();
        sc->SetTarget(nullptr);
        surf.draw([&](Painter& p) {
            com_ptr<ID2D1Effect> blur;
            if (SUCCEEDED(p.dc->CreateEffect(CLSID_D2D1GaussianBlur, blur.put())))
            {
                blur->SetInput(0, shape.get());
                blur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, sizePx / 2.6f);
                p.dc->DrawImage(blur.get());
            }
        });
    }
    auto nine = g->comp.CreateNineGridBrush();
    nine.Source(surf.brush());
    nine.SetInsets((float)(m + core));
    nine.IsCenterHollow(true);
    g->shadows.insert_or_assign(key, nine);
    return nine;
}

static void bindSize(const wuc::CompositionObject& target, const wuc::Visual& host, const wchar_t* expression)
{
    auto e = g->comp.CreateExpressionAnimation(expression);
    e.SetReferenceParameter(L"host", host);
    target.StartAnimation(L"Size", e);
}

void GlassNode::create(Material m, float w, float h, float radiusPx, float shadowPx, float shadowAlphaValue)
{
    destroy();
    auto& c = g->comp;
    material = m;
    radius = radiusPx;
    shadowSize = shadowPx;
    shadowAlpha = shadowAlphaValue;

    root = c.CreateContainerVisual();
    root.Size({ w, h });

    if (shadowPx > 0)
    {
        shadow = c.CreateSpriteVisual();
        shadow.RelativeSizeAdjustment({ 1, 1 });
        shadow.Size({ 2 * shadowPx, 2 * shadowPx });
        shadow.Offset({ -shadowPx, -shadowPx + shadowPx * 0.30f, 0 });
        shadow.Brush(shadowBrush(radiusPx, shadowPx, shadowAlpha));
        root.Children().InsertAtBottom(shadow);
    }

    body = c.CreateContainerVisual();
    body.RelativeSizeAdjustment({ 1, 1 });
    clipGeo = c.CreateRoundedRectangleGeometry();
    clipGeo.CornerRadius({ radiusPx, radiusPx });
    bindSize(clipGeo, root, L"host.Size");
    body.Clip(c.CreateGeometricClip(clipGeo));
    root.Children().InsertAtTop(body);

    glass = c.CreateSpriteVisual();
    glass.RelativeSizeAdjustment({ 1, 1 });
    body.Children().InsertAtBottom(glass);

    // brilho interno (fica sob o conteúdo) e contorno de luz (fica por cima)
    auto sheen = c.CreateShapeVisual();
    sheen.RelativeSizeAdjustment({ 1, 1 });
    innerGeo = c.CreateRoundedRectangleGeometry();
    innerGeo.CornerRadius({ radiusPx, radiusPx });
    bindSize(innerGeo, root, L"host.Size");
    innerShape = c.CreateSpriteShape(innerGeo);
    sheen.Shapes().Append(innerShape);
    body.Children().InsertAbove(sheen, glass);

    rim = c.CreateShapeVisual();
    rim.RelativeSizeAdjustment({ 1, 1 });
    rimGeo = c.CreateRoundedRectangleGeometry();
    rimGeo.Offset({ 0.5f, 0.5f });
    rimGeo.CornerRadius({ std::max(0.f, radiusPx - 0.5f), std::max(0.f, radiusPx - 0.5f) });
    bindSize(rimGeo, root, L"host.Size - Vector2(1, 1)");
    rimShape = c.CreateSpriteShape(rimGeo);
    rimShape.StrokeThickness(1.0f);
    rim.Shapes().Append(rimShape);
    root.Children().InsertAtTop(rim);

    g->nodes.insert(this);
    refresh();
}

void GlassNode::resize(float w, float h)
{
    if (root) root.Size({ w, h });
}

void GlassNode::setRadius(float radiusPx)
{
    radius = radiusPx;
    if (!root) return;
    clipGeo.CornerRadius({ radiusPx, radiusPx });
    innerGeo.CornerRadius({ radiusPx, radiusPx });
    rimGeo.CornerRadius({ std::max(0.f, radiusPx - 0.5f), std::max(0.f, radiusPx - 0.5f) });
}

void GlassNode::refresh()
{
    if (!root) return;
    auto& c = g->comp;
    bool dark = g->theme.dark;
    glass.Brush(materialBrush(material));
    if (shadow) shadow.Brush(shadowBrush(radius, shadowSize, shadowAlpha));

    if (material == Material::Scrim)
    {
        rimShape.StrokeBrush(nullptr);
        innerShape.FillBrush(nullptr);
        return;
    }

    float k = dark ? 1.0f : 1.6f;
    auto white = [&](float a) { return Color(1, 1, 1, std::min(1.f, a * k)).ui(); };

    auto rimBrush = c.CreateLinearGradientBrush();
    rimBrush.StartPoint({ 0.15f, 0 });
    rimBrush.EndPoint({ 0.85f, 1 });
    rimBrush.ColorStops().Append(c.CreateColorGradientStop(0.0f, white(0.46f)));
    rimBrush.ColorStops().Append(c.CreateColorGradientStop(0.30f, white(0.13f)));
    rimBrush.ColorStops().Append(c.CreateColorGradientStop(0.70f, white(0.06f)));
    rimBrush.ColorStops().Append(c.CreateColorGradientStop(1.0f, white(0.24f)));
    rimShape.StrokeBrush(rimBrush);

    auto sheenBrush = c.CreateLinearGradientBrush();
    sheenBrush.StartPoint({ 0, 0 });
    sheenBrush.EndPoint({ 0, 1 });
    float top = material == Material::Bar ? 0.05f : 0.11f;
    sheenBrush.ColorStops().Append(c.CreateColorGradientStop(0.0f, white(top)));
    sheenBrush.ColorStops().Append(c.CreateColorGradientStop(0.45f, white(0.02f)));
    sheenBrush.ColorStops().Append(c.CreateColorGradientStop(1.0f, white(0.0f)));
    innerShape.FillBrush(sheenBrush);
}

void GlassNode::destroy()
{
    if (g) g->nodes.erase(this);
    root = nullptr;
    shadow = nullptr;
    body = nullptr;
    glass = nullptr;
    rim = nullptr;
    clipGeo = nullptr;
    rimGeo = nullptr;
    innerGeo = nullptr;
    rimShape = nullptr;
    innerShape = nullptr;
}

// ---------------------------------------------------------------- animação

bool motion()
{
    if (cfg().reduceMotion) return false;
    return true;
}

wuc::CompositionEasingFunction easing(Ease e)
{
    auto it = g->easings.find((int)e);
    if (it != g->easings.end()) return it->second;
    wuc::CompositionEasingFunction fn{ nullptr };
    auto& c = g->comp;
    switch (e)
    {
    case Ease::Out: fn = c.CreateCubicBezierEasingFunction({ 0.22f, 0.9f }, { 0.3f, 1.0f }); break;
    case Ease::OutStrong: fn = c.CreateCubicBezierEasingFunction({ 0.16f, 1.0f }, { 0.3f, 1.0f }); break;
    case Ease::InOut: fn = c.CreateCubicBezierEasingFunction({ 0.45f, 0.0f }, { 0.25f, 1.0f }); break;
    case Ease::In: fn = c.CreateCubicBezierEasingFunction({ 0.5f, 0.0f }, { 0.9f, 0.4f }); break;
    case Ease::Back: fn = c.CreateCubicBezierEasingFunction({ 0.2f, 1.25f }, { 0.35f, 1.0f }); break;
    case Ease::Linear: fn = c.CreateLinearEasingFunction(); break;
    }
    g->easings.emplace((int)e, fn);
    return fn;
}

static std::chrono::milliseconds dur(int ms) { return std::chrono::milliseconds(motion() ? std::max(1, ms) : 1); }

template <typename A>
static void delay(A& a, int delayMs)
{
    if (delayMs > 0 && motion())
    {
        a.DelayTime(std::chrono::milliseconds(delayMs));
        a.DelayBehavior(wuc::AnimationDelayBehavior::SetInitialValueBeforeDelay);
    }
}

void animScalar(const wuc::CompositionObject& o, const wchar_t* prop, float to, int ms, Ease e, int delayMs)
{
    auto a = g->comp.CreateScalarKeyFrameAnimation();
    a.InsertKeyFrame(1.0f, to, easing(e));
    a.Duration(dur(ms));
    delay(a, delayMs);
    o.StartAnimation(prop, a);
}

void animScalarFrom(const wuc::CompositionObject& o, const wchar_t* prop, float from, float to, int ms, Ease e, int delayMs)
{
    auto a = g->comp.CreateScalarKeyFrameAnimation();
    a.InsertKeyFrame(0.0f, from);
    a.InsertKeyFrame(1.0f, to, easing(e));
    a.Duration(dur(ms));
    delay(a, delayMs);
    o.StartAnimation(prop, a);
}

void animVec3(const wuc::CompositionObject& o, const wchar_t* prop, wfn::float3 to, int ms, Ease e, int delayMs)
{
    auto a = g->comp.CreateVector3KeyFrameAnimation();
    a.InsertKeyFrame(1.0f, to, easing(e));
    a.Duration(dur(ms));
    delay(a, delayMs);
    o.StartAnimation(prop, a);
}

void animVec3From(const wuc::CompositionObject& o, const wchar_t* prop, wfn::float3 from, wfn::float3 to, int ms, Ease e, int delayMs)
{
    auto a = g->comp.CreateVector3KeyFrameAnimation();
    a.InsertKeyFrame(0.0f, from);
    a.InsertKeyFrame(1.0f, to, easing(e));
    a.Duration(dur(ms));
    delay(a, delayMs);
    o.StartAnimation(prop, a);
}

void animVec2(const wuc::CompositionObject& o, const wchar_t* prop, wfn::float2 to, int ms, Ease e, int delayMs)
{
    auto a = g->comp.CreateVector2KeyFrameAnimation();
    a.InsertKeyFrame(1.0f, to, easing(e));
    a.Duration(dur(ms));
    delay(a, delayMs);
    o.StartAnimation(prop, a);
}

void spring3(const wuc::CompositionObject& o, const wchar_t* prop, wfn::float3 to, float damping, int periodMs)
{
    if (!motion())
    {
        animVec3(o, prop, to, 1);
        return;
    }
    auto s = g->comp.CreateSpringVector3Animation();
    s.FinalValue(to);
    s.DampingRatio(damping);
    s.Period(std::chrono::milliseconds(periodMs));
    o.StartAnimation(prop, s);
}

wuc::ImplicitAnimationCollection implicit(std::initializer_list<std::pair<const wchar_t*, char>> props, int ms, Ease e)
{
    auto col = g->comp.CreateImplicitAnimationCollection();
    for (auto& p : props)
    {
        if (p.second == '3')
        {
            auto a = g->comp.CreateVector3KeyFrameAnimation();
            a.Target(p.first);
            a.InsertExpressionKeyFrame(1.0f, L"this.FinalValue", easing(e));
            a.Duration(dur(ms));
            col.Insert(p.first, a);
        }
        else if (p.second == '2')
        {
            auto a = g->comp.CreateVector2KeyFrameAnimation();
            a.Target(p.first);
            a.InsertExpressionKeyFrame(1.0f, L"this.FinalValue", easing(e));
            a.Duration(dur(ms));
            col.Insert(p.first, a);
        }
        else
        {
            auto a = g->comp.CreateScalarKeyFrameAnimation();
            a.Target(p.first);
            a.InsertExpressionKeyFrame(1.0f, L"this.FinalValue", easing(e));
            a.Duration(dur(ms));
            col.Insert(p.first, a);
        }
    }
    return col;
}

void batch(const std::function<void()>& body, std::function<void()> done)
{
    auto b = g->comp.CreateScopedBatch(wuc::CompositionBatchTypes::Animation);
    body();
    b.End();
    b.Completed([done = std::move(done)](auto&&, auto&&) {
        if (done) done();
    });
}

} // namespace gfx
