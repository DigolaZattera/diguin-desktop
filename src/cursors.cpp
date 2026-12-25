#include "pch.h"
#include "cursors.h"
#include "app.h"
#include "config.h"
#include "gfx.h"
#include "util.h"

namespace cursors {

using winrt::com_ptr;
using gfx::Color;
using D2D1::Point2F;

namespace {

const wchar_t* kKey = L"Control Panel\\Cursors";
const int kVersion = 1; // aumente quando o desenho mudar: os arquivos são refeitos
const wchar_t* kSchemeName = L"Diguin 2";

// nome no registro, arquivo padrão do Windows (vazio: o embutido)
struct Role
{
    const wchar_t* name;
    const wchar_t* fallback;
    bool animated;
};
const Role kRoles[] = {
    { L"Arrow", L"aero_arrow.cur", false },     { L"Hand", L"aero_link.cur", false },       { L"IBeam", L"", false },
    { L"Crosshair", L"", false },               { L"Help", L"aero_helpsel.cur", false },    { L"No", L"aero_unavail.cur", false },
    { L"SizeNS", L"aero_ns.cur", false },       { L"SizeWE", L"aero_ew.cur", false },       { L"SizeNWSE", L"aero_nwse.cur", false },
    { L"SizeNESW", L"aero_nesw.cur", false },   { L"SizeAll", L"aero_move.cur", false },    { L"UpArrow", L"aero_up.cur", false },
    { L"NWPen", L"aero_pen.cur", false },       { L"Pin", L"aero_pin.cur", false },         { L"Person", L"aero_person.cur", false },
    { L"AppStarting", L"aero_working.ani", true }, { L"Wait", L"aero_busy.ani", true },
};

// ================================================================ desenho
//
// Tudo é desenhado numa grade de 32 unidades e escalado para cada tamanho do arquivo.

struct Pen
{
    com_ptr<ID2D1Factory> factory;
    com_ptr<IWICImagingFactory> wic;
    com_ptr<IDWriteFactory> write;
    com_ptr<ID2D1StrokeStyle> round;

    ID2D1RenderTarget* rt = nullptr;
    float u = 1; // pixels por unidade
    Color accent;

    bool init()
    {
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), nullptr, factory.put_void()))) return false;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(wic.put())))) return false;
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_ISOLATED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(write.put())))) return false;
        auto props = D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
        return SUCCEEDED(factory->CreateStrokeStyle(props, nullptr, 0, round.put()));
    }

    // ---- geometria ----
    using Geo = com_ptr<ID2D1Geometry>;

    Geo path(std::initializer_list<D2D1_POINT_2F> pts, bool closed = true)
    {
        com_ptr<ID2D1PathGeometry> g;
        factory->CreatePathGeometry(g.put());
        com_ptr<ID2D1GeometrySink> sink;
        g->Open(sink.put());
        sink->SetFillMode(D2D1_FILL_MODE_WINDING);
        auto it = pts.begin();
        sink->BeginFigure(*it++, closed ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
        for (; it != pts.end(); ++it) sink->AddLine(*it);
        sink->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
        sink->Close();
        return g.as<ID2D1Geometry>();
    }
    Geo widen(const Geo& line, float width)
    {
        com_ptr<ID2D1PathGeometry> g;
        factory->CreatePathGeometry(g.put());
        com_ptr<ID2D1GeometrySink> sink;
        g->Open(sink.put());
        sink->SetFillMode(D2D1_FILL_MODE_WINDING);
        line->Widen(width, round.get(), nullptr, 0.02f, sink.get());
        sink->Close();
        return g.as<ID2D1Geometry>();
    }
    Geo capsule(float x0, float y0, float x1, float y1, float width) { return widen(path({ { x0, y0 }, { x1, y1 } }, false), width); }
    Geo circle(float x, float y, float r)
    {
        com_ptr<ID2D1EllipseGeometry> g;
        factory->CreateEllipseGeometry(D2D1::Ellipse({ x, y }, r, r), g.put());
        return g.as<ID2D1Geometry>();
    }
    Geo combine(const Geo& a, const Geo& b, D2D1_COMBINE_MODE mode = D2D1_COMBINE_MODE_UNION)
    {
        com_ptr<ID2D1PathGeometry> g;
        factory->CreatePathGeometry(g.put());
        com_ptr<ID2D1GeometrySink> sink;
        g->Open(sink.put());
        a->CombineWithGeometry(b.get(), mode, nullptr, 0.02f, sink.get());
        sink->Close();
        return g.as<ID2D1Geometry>();
    }
    Geo turn(const Geo& a, float degrees, float cx = 15.5f, float cy = 15.5f)
    {
        com_ptr<ID2D1TransformedGeometry> g;
        factory->CreateTransformedGeometry(a.get(), D2D1::Matrix3x2F::Rotation(degrees, { cx, cy }), g.put());
        return g.as<ID2D1Geometry>();
    }
    Geo arc(float cx, float cy, float r, float startDeg, float sweepDeg)
    {
        auto at = [&](float deg) { return Point2F(cx + r * std::cos(deg * 3.14159265f / 180), cy + r * std::sin(deg * 3.14159265f / 180)); };
        com_ptr<ID2D1PathGeometry> g;
        factory->CreatePathGeometry(g.put());
        com_ptr<ID2D1GeometrySink> sink;
        g->Open(sink.put());
        sink->BeginFigure(at(startDeg), D2D1_FIGURE_BEGIN_HOLLOW);
        sink->AddArc(D2D1::ArcSegment(at(startDeg + sweepDeg), { r, r }, 0, D2D1_SWEEP_DIRECTION_CLOCKWISE, sweepDeg > 180 ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
        sink->Close();
        return g.as<ID2D1Geometry>();
    }

    // ---- pintura ----
    com_ptr<ID2D1SolidColorBrush> solid(Color c)
    {
        com_ptr<ID2D1SolidColorBrush> b;
        rt->CreateSolidColorBrush(c.d2d(), b.put());
        return b;
    }
    void fill(const Geo& g, Color c) { rt->FillGeometry(g.get(), solid(c).get()); }
    void stroke(const Geo& g, Color c, float w) { rt->DrawGeometry(g.get(), solid(c).get(), w, round.get()); }

    // Peça padrão: contorno branco, corpo em degradê e cantos arredondados (`soft`).
    void piece(const Geo& g, Color top, Color bottom, float soft = 0.9f, float rim = 1.15f)
    {
        stroke(g, Color(1, 1, 1), soft + rim * 2);
        D2D1_RECT_F b{};
        g->GetBounds(nullptr, &b);
        D2D1_GRADIENT_STOP stops[2] = { { 0, top.d2d() }, { 1, bottom.d2d() } };
        com_ptr<ID2D1GradientStopCollection> col;
        rt->CreateGradientStopCollection(stops, 2, col.put());
        com_ptr<ID2D1LinearGradientBrush> lb;
        rt->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({ b.left, b.top }, { b.left + (b.right - b.left) * 0.35f, b.bottom }), col.get(), lb.put());
        rt->FillGeometry(g.get(), lb.get());
        if (soft > 0) rt->DrawGeometry(g.get(), lb.get(), soft, round.get());
    }
    void graphite(const Geo& g, float soft = 0.9f, float rim = 1.15f) { piece(g, gfx::hex(0x474C57), gfx::hex(0x101216), soft, rim); }
    void tinted(const Geo& g, Color c, float soft = 0, float rim = 1.05f) { piece(g, gfx::mix(c, Color(1, 1, 1), 0.16f), gfx::mix(c, Color(0, 0, 0), 0.10f), soft, rim); }

    // ---- figuras ----
    static constexpr float kMid = 15.5f; // centro de um pixel no tamanho de 32: traços ímpares ficam nítidos
    Geo arrowGeo()
    {
        // bordas alinhadas aos pixels no tamanho de 32: a seta fica nítida em 100%
        const float x = 4.45f, y = 3.6f;
        return path({ { x, y }, { x, y + 16.0f }, { x + 3.85f, y + 12.6f }, { x + 6.45f, y + 18.6f }, { x + 8.75f, y + 17.6f }, { x + 6.3f, y + 11.7f }, { x + 11.3f, y + 11.4f } });
    }
    Geo handGeo()
    {
        Geo g = capsule(13.0f, 5.9f, 13.0f, 18.0f, 3.6f);              // indicador
        g = combine(g, capsule(16.75f, 12.9f, 16.75f, 19.0f, 3.6f));   // médio
        g = combine(g, capsule(20.35f, 13.6f, 20.35f, 19.5f, 3.5f));   // anelar
        g = combine(g, capsule(23.6f, 14.9f, 23.6f, 20.0f, 3.2f));     // mínimo
        g = combine(g, capsule(8.5f, 16.9f, 12.6f, 22.0f, 3.5f));      // polegar
        g = combine(g, path({ { 11.2f, 16.5f }, { 25.2f, 16.8f }, { 25.2f, 21.5f }, { 23.4f, 26.6f }, { 14.0f, 26.6f }, { 10.4f, 21.4f } }));
        return g;
    }
    Geo doubleArrow(float reach)
    {
        const float c = kMid, t = c - reach, b = c + reach, hw = 4.3f, hh = 4.8f, s = 1.05f;
        return path({ { c, t }, { c + hw, t + hh }, { c + s, t + hh }, { c + s, b - hh }, { c + hw, b - hh }, { c, b }, { c - hw, b - hh }, { c - s, b - hh }, { c - s, t + hh }, { c - hw, t + hh } });
    }
    void ring(float cx, float cy, float r, float w, float phase)
    {
        Geo track = widen(circle(cx, cy, r), w);
        graphite(track, 0, w > 3 ? 1.1f : 0.95f);
        // o arco nasce apagado e termina cheio, como um rastro
        const int steps = 26;
        const float sweep = 270;
        float head = phase * 360 - 90;
        for (int i = 0; i < steps; ++i)
        {
            float k = (i + 1) / (float)steps;
            float from = head - sweep + sweep * i / steps;
            rt->DrawGeometry(arc(cx, cy, r, from, sweep / steps + 0.6f).get(), solid(gfx::mix(accent, Color(1, 1, 1), 0.10f).alpha(std::min(1.f, k * 1.35f))).get(), w - 0.1f);
        }
        float rad = head * 3.14159265f / 180;
        fill(circle(cx + r * std::cos(rad), cy + r * std::sin(rad), (w - 0.1f) / 2), gfx::mix(accent, Color(1, 1, 1), 0.10f));
    }

    void figure(const std::wstring& name, float phase)
    {
        if (name == L"Arrow")
            graphite(arrowGeo(), 0.9f, 1.05f);
        else if (name == L"Hand")
        {
            graphite(handGeo(), 0.3f);
            for (auto [x, y] : { std::pair{ 14.9f, 15.2f }, std::pair{ 18.55f, 15.7f }, std::pair{ 22.0f, 16.3f } }) stroke(path({ { x, y }, { x, y + 4.0f } }, false), Color(1, 1, 1, 0.42f), 0.7f);
        }
        else if (name == L"IBeam")
        {
            const float c = kMid;
            Geo g = capsule(c, 6.6f, c, 24.4f, 1.0f);
            g = combine(g, widen(path({ { c - 3.0f, 5.5f }, { c - 1.2f, 5.6f }, { c, 6.8f }, { c + 1.2f, 5.6f }, { c + 3.0f, 5.5f } }, false), 1.0f));
            g = combine(g, widen(path({ { c - 3.0f, 25.5f }, { c - 1.2f, 25.4f }, { c, 24.2f }, { c + 1.2f, 25.4f }, { c + 3.0f, 25.5f } }, false), 1.0f));
            graphite(g, 0, 1.0f);
        }
        else if (name == L"Crosshair")
        {
            const float c = kMid;
            Geo g = capsule(c, 5.5f, c, 11.5f, 1.0f);
            for (float deg : { 90.f, 180.f, 270.f }) g = combine(g, turn(capsule(c, 5.5f, c, 11.5f, 1.0f), deg));
            graphite(g, 0, 1.0f);
            tinted(circle(c, c, 1.3f), accent, 0, 0.9f);
        }
        else if (name == L"SizeNS")
            graphite(doubleArrow(10.9f), 0.9f, 1.0f);
        else if (name == L"SizeWE")
            graphite(turn(doubleArrow(10.9f), 90), 0.9f, 1.0f);
        else if (name == L"SizeNWSE")
            graphite(turn(doubleArrow(11.6f), -45));
        else if (name == L"SizeNESW")
            graphite(turn(doubleArrow(11.6f), 45));
        else if (name == L"SizeAll")
        {
            const float c = kMid;
            Geo one = path({ { c, 3.6f }, { c + 3.5f, 7.6f }, { c + 1.05f, 7.6f }, { c + 1.05f, 23.4f }, { c + 3.5f, 23.4f }, { c, 27.4f }, { c - 3.5f, 23.4f }, { c - 1.05f, 23.4f }, { c - 1.05f, 7.6f }, { c - 3.5f, 7.6f } });
            graphite(combine(one, turn(one, 90)), 0.9f, 1.0f);
        }
        else if (name == L"UpArrow")
            graphite(path({ { 15.5f, 4.2f }, { 21.3f, 10.9f }, { 16.55f, 10.9f }, { 16.55f, 26.0f }, { 14.45f, 26.0f }, { 14.45f, 10.9f }, { 9.7f, 10.9f } }), 0.9f, 1.0f);
        else if (name == L"No")
        {
            Geo g = combine(widen(circle(16, 16, 8.7f), 3.0f), capsule(10.2f, 10.2f, 21.8f, 21.8f, 3.0f));
            tinted(g, gfx::hex(0xFF453A), 0, 1.1f);
        }
        else if (name == L"NWPen")
        {
            // lápis inclinado, ponta embaixo à esquerda
            Geo body = path({ { 4.6f, 27.4f }, { 6.2f, 21.0f }, { 21.0f, 6.2f }, { 25.8f, 11.0f }, { 11.0f, 25.8f } });
            graphite(body);
            fill(path({ { 18.2f, 9.0f }, { 21.0f, 6.2f }, { 25.8f, 11.0f }, { 23.0f, 13.8f } }), accent);
            stroke(path({ { 6.6f, 21.6f }, { 10.4f, 25.4f } }, false), Color(1, 1, 1, 0.45f), 0.8f);
        }
        else if (name == L"Help" || name == L"Person" || name == L"Pin")
        {
            graphite(arrowGeo(), 0.9f, 1.05f);
            const float cx = 23.0f, cy = 21.6f;
            if (name == L"Pin")
            {
                Geo g = combine(circle(cx, cy - 2.2f, 4.5f), path({ { cx - 4.1f, cy - 0.4f }, { cx + 4.1f, cy - 0.4f }, { cx, cy + 6.2f } }));
                tinted(g, accent, 0.4f);
                fill(circle(cx, cy - 2.2f, 1.7f), Color(1, 1, 1));
                return;
            }
            tinted(circle(cx, cy, 5.8f), accent);
            if (name == L"Person")
            {
                fill(circle(cx, cy - 1.7f, 1.8f), Color(1, 1, 1));
                Geo torso = combine(circle(cx, cy + 4.1f, 3.5f), circle(cx, cy, 5.2f), D2D1_COMBINE_MODE_INTERSECT);
                fill(torso, Color(1, 1, 1));
                return;
            }
            // "?" em traço, para ficar nítido em qualquer tamanho
            stroke(arc(cx, cy - 1.35f, 1.75f, 180, 250), Color(1, 1, 1), 1.15f);
            stroke(path({ { cx + 0.6f, cy + 0.3f }, { cx, cy + 1.3f } }, false), Color(1, 1, 1), 1.15f);
            fill(circle(cx, cy + 3.35f, 0.78f), Color(1, 1, 1));
        }
        else if (name == L"Wait")
            ring(16, 16, 8.6f, 3.6f, phase);
        else if (name == L"AppStarting")
        {
            graphite(arrowGeo(), 0.9f, 1.05f);
            ring(23.0f, 21.8f, 4.6f, 2.5f, phase);
        }
    }

    // Um quadro, em BGRA com alfa comum (não pré-multiplicado), de cima para baixo.
    bool frame(const std::wstring& name, int size, float phase, std::vector<uint8_t>& out)
    {
        com_ptr<IWICBitmap> bmp;
        if (FAILED(wic->CreateBitmap(size, size, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, bmp.put()))) return false;
        com_ptr<ID2D1RenderTarget> target;
        auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
        if (FAILED(factory->CreateWicBitmapRenderTarget(bmp.get(), props, target.put()))) return false;
        rt = target.get();
        u = size / 32.f;
        rt->BeginDraw();
        rt->Clear(D2D1::ColorF(0, 0, 0, 0));
        rt->SetTransform(D2D1::Matrix3x2F::Scale(u, u));
        figure(name, phase);
        HRESULT hr = rt->EndDraw();
        rt = nullptr;
        if (FAILED(hr)) return false;
        std::vector<uint8_t> px((size_t)size * size * 4);
        if (FAILED(bmp->CopyPixels(nullptr, size * 4, (UINT)px.size(), px.data()))) return false;

        // sombra: o próprio alfa, desfocado e deslocado para baixo
        std::vector<float> a((size_t)size * size), t(a.size());
        for (size_t i = 0; i < a.size(); ++i) a[i] = px[i * 4 + 3] / 255.f;
        float sigma = 1.15f * u;
        int rad = std::max(1, (int)std::ceil(sigma * 2.5f));
        std::vector<float> k(rad * 2 + 1);
        float sum = 0;
        for (int i = -rad; i <= rad; ++i) sum += k[i + rad] = std::exp(-(i * i) / (2 * sigma * sigma));
        for (auto& v : k) v /= sum;
        for (int pass = 0; pass < 2; ++pass)
        {
            for (int y = 0; y < size; ++y)
                for (int x = 0; x < size; ++x)
                {
                    float s = 0;
                    for (int i = -rad; i <= rad; ++i)
                    {
                        int xx = pass ? x : x + i, yy = pass ? y + i : y;
                        if (xx >= 0 && yy >= 0 && xx < size && yy < size) s += k[i + rad] * a[(size_t)yy * size + xx];
                    }
                    t[(size_t)y * size + x] = s;
                }
            a.swap(t);
        }
        int drop = std::max(1, (int)std::lround(1.0f * u));
        out.resize(px.size());
        for (int y = 0; y < size; ++y)
            for (int x = 0; x < size; ++x)
            {
                size_t i = ((size_t)y * size + x) * 4;
                float src = px[i + 3] / 255.f;
                float sh = y >= drop ? a[(size_t)(y - drop) * size + x] * 0.42f : 0.f;
                float alpha = src + sh * (1 - src);
                for (int c = 0; c < 3; ++c) out[i + c] = alpha > 0.002f ? (uint8_t)std::clamp(std::lround(px[i + c] / alpha), 0l, 255l) : 0;
                out[i + 3] = (uint8_t)std::clamp(std::lround(alpha * 255), 0l, 255l);
            }
        return true;
    }
};

// ================================================================ arquivos .cur e .ani

template <typename T>
void put(std::string& s, T v)
{
    s.append(reinterpret_cast<const char*>(&v), sizeof(v));
}

D2D1_POINT_2F hotspot(const std::wstring& name)
{
    if (name == L"Hand") return { 12.6f, 3.6f };
    if (name == L"UpArrow") return { 15.5f, 3.4f };
    if (name == L"NWPen") return { 4.0f, 28.0f };
    if (name == L"Arrow" || name == L"Help" || name == L"Pin" || name == L"Person" || name == L"AppStarting") return { 3.6f, 2.9f };
    if (name == L"No" || name == L"Wait") return { 16, 16 };
    return { 15.5f, 15.5f };
}

std::string buildCur(Pen& pen, const std::wstring& name, const std::vector<int>& sizes, float phase)
{
    std::string head, body;
    put<WORD>(head, 0);
    put<WORD>(head, 2); // cursor
    put<WORD>(head, (WORD)sizes.size());
    DWORD offset = 6 + 16 * (DWORD)sizes.size();
    auto hot = hotspot(name);
    for (int size : sizes)
    {
        std::vector<uint8_t> px;
        if (!pen.frame(name, size, phase, px)) return {};
        std::string img;
        BITMAPINFOHEADER bi{ sizeof(bi) };
        bi.biWidth = size;
        bi.biHeight = size * 2;
        bi.biPlanes = 1;
        bi.biBitCount = 32;
        int maskStride = ((size + 31) / 32) * 4;
        bi.biSizeImage = size * size * 4 + maskStride * size;
        put(img, bi);
        for (int y = size - 1; y >= 0; --y) img.append(reinterpret_cast<const char*>(px.data()) + (size_t)y * size * 4, (size_t)size * 4);
        for (int y = size - 1; y >= 0; --y)
        {
            std::string row(maskStride, '\0');
            for (int x = 0; x < size; ++x)
                if (px[((size_t)y * size + x) * 4 + 3] == 0) row[x / 8] |= (char)(0x80 >> (x % 8));
            img += row;
        }
        put<BYTE>(head, (BYTE)size);
        put<BYTE>(head, (BYTE)size);
        put<WORD>(head, 0);
        put<WORD>(head, (WORD)(hot.x * size / 32));
        put<WORD>(head, (WORD)(hot.y * size / 32));
        put<DWORD>(head, (DWORD)img.size());
        put<DWORD>(head, offset + (DWORD)body.size());
        body += img;
    }
    return head + body;
}

std::string buildAni(Pen& pen, const std::wstring& name, const std::vector<int>& sizes, int frames, DWORD rate)
{
    std::string list = "fram";
    for (int i = 0; i < frames; ++i)
    {
        std::string cur = buildCur(pen, name, sizes, i / (float)frames);
        if (cur.empty()) return {};
        list += "icon";
        put<DWORD>(list, (DWORD)cur.size());
        list += cur;
        if (cur.size() & 1) list += '\0';
    }
    std::string riff = "ACONanih";
    put<DWORD>(riff, 36);
    for (DWORD v : { 36ul, (DWORD)frames, (DWORD)frames, 0ul, 0ul, 0ul, 0ul, rate, 1ul }) put<DWORD>(riff, v);
    riff += "LIST";
    put<DWORD>(riff, (DWORD)list.size());
    riff += list;
    std::string out = "RIFF";
    put<DWORD>(out, (DWORD)riff.size());
    return out + riff;
}

std::wstring fileFor(const std::wstring& dir, const Role& r) { return dir + L"\\" + r.name + (r.animated ? L".ani" : L".cur"); }

// ================================================================ registro

std::wstring setDir() { return util::dataDir() + L"\\Cursores"; }

// "tipo|conteúdo"; "-" quando o valor não existe
std::wstring readRaw(const wchar_t* name)
{
    wchar_t buf[1024]{};
    DWORD type = 0, size = sizeof(buf) - sizeof(wchar_t);
    if (RegGetValueW(HKEY_CURRENT_USER, kKey, name, RRF_RT_ANY | RRF_NOEXPAND, &type, buf, &size) != ERROR_SUCCESS) return L"-";
    if (type == REG_SZ) return std::wstring(L"s|") + buf;
    if (type == REG_EXPAND_SZ) return std::wstring(L"e|") + buf;
    if (type == REG_DWORD) return util::format(L"d|%u", *reinterpret_cast<DWORD*>(buf));
    return L"-";
}

void writeRaw(const wchar_t* name, const std::wstring& raw)
{
    if (raw.size() < 2 || raw[1] != L'|')
    {
        RegDeleteKeyValueW(HKEY_CURRENT_USER, kKey, name);
        return;
    }
    std::wstring v = raw.substr(2);
    if (raw[0] == L'd')
    {
        DWORD d = wcstoul(v.c_str(), nullptr, 10);
        RegSetKeyValueW(HKEY_CURRENT_USER, kKey, name, REG_DWORD, &d, sizeof(d));
    }
    else
        RegSetKeyValueW(HKEY_CURRENT_USER, kKey, name, raw[0] == L'e' ? REG_EXPAND_SZ : REG_SZ, v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)));
}

void reload() { SystemParametersInfoW(SPI_SETCURSORS, 0, nullptr, 0); }

bool oursInUse()
{
    auto v = util::regString(HKEY_CURRENT_USER, kKey, L"Arrow");
    return v && util::iequals(util::expandEnv(*v), setDir() + L"\\Arrow.cur");
}

bool g_busy = false;

int signature() { return kVersion * 100 + cfg().accent; }

void evaluate()
{
    if (g_busy) return;
    auto& c = cfg();
    if (!c.cursors)
    {
        if (c.cursorsApplied < 0) return;
        if (oursInUse()) restore(c.cursorsPrev);
        c.cursorsApplied = -1;
        c.cursorsPrev.clear();
        saveConfigNow();
        util::log(L"cursores: devolvidos os anteriores");
        return;
    }
    if (c.cursorsApplied == signature()) return;
    g_busy = true;
    int sig = signature();
    uint32_t accent = accentPalette()[c.accent].rgb;
    util::taskWorker().run([sig, accent] {
        bool ok = writeSet(setDir(), accent);
        util::post([sig, ok] {
            g_busy = false;
            auto& c = cfg();
            if (!ok)
            {
                util::log(L"cursores: não foi possível gerar os arquivos");
                return;
            }
            if (c.cursors)
            {
                if (c.cursorsApplied < 0)
                {
                    // guarda o que havia antes de mexer
                    c.cursorsPrev.clear();
                    c.cursorsPrev.emplace_back(L"(esquema)", readRaw(L""));
                    c.cursorsPrev.emplace_back(L"Scheme Source", readRaw(L"Scheme Source"));
                    for (auto& r : kRoles) c.cursorsPrev.emplace_back(r.name, readRaw(r.name));
                }
                c.cursorsApplied = sig;
                saveConfigNow();
                for (auto& r : kRoles) writeRaw(r.name, L"s|" + fileFor(setDir(), r));
                writeRaw(L"", std::wstring(L"s|") + kSchemeName);
                writeRaw(L"Scheme Source", L"d|1"); // esquema do usuário
                reload();
                util::log(L"cursores: aplicados (%d)", sig);
            }
            evaluate(); // a preferência pode ter mudado enquanto os arquivos eram gerados
        });
    });
}

} // namespace

bool writeSet(const std::wstring& dir, uint32_t accent)
{
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    Pen pen;
    pen.accent = gfx::hex(accent);
    if (!pen.init()) return false;
    for (auto& r : kRoles)
    {
        std::string data = r.animated ? buildAni(pen, r.name, { 32, 48, 64 }, 30, 2) : buildCur(pen, r.name, { 32, 40, 48, 64, 96, 128 }, 0);
        if (data.empty() || !util::writeFile(fileFor(dir, r), data)) return false;
    }
    return true;
}

void restore(const Saved& saved)
{
    if (saved.empty()) return;
    for (auto& [name, raw] : saved)
    {
        if (name == L"(esquema)")
        {
            writeRaw(L"", raw);
            continue;
        }
        std::wstring value = raw;
        for (auto& r : kRoles)
            if (name == r.name && raw.size() > 2 && !util::fileExists(util::expandEnv(raw.substr(2))))
                // o arquivo de antes não existe mais: usa o padrão do Windows
                value = *r.fallback ? std::wstring(L"e|%SystemRoot%\\cursors\\") + r.fallback : L"s|";
        writeRaw(name.c_str(), value);
    }
    reload();
}

void init()
{
    if (app::options().dev) return;
    auto& c = cfg();
    if (c.cursors && c.cursorsApplied >= 0)
    {
        if (!oursInUse())
        {
            // a pessoa escolheu outros cursores nas configurações do Windows: respeita
            c.cursors = false;
            c.cursorsApplied = -1;
            c.cursorsPrev.clear();
            saveConfigSoon();
        }
        else if (!util::fileExists(setDir() + L"\\Arrow.cur"))
            c.cursorsApplied = 0; // refaz os arquivos sem perder o que foi guardado
    }
    onConfigChanged([] { evaluate(); });
    evaluate();
}

} // namespace cursors
