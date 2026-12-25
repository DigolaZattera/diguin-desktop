// Efeitos gráficos para Windows.UI.Composition sem depender do Win2D.
// Um único tipo genérico descreve qualquer efeito D2D suportado pelo compositor.
#pragma once
#include "pch.h"

namespace fx {

namespace wf = winrt::Windows::Foundation;
namespace wge = winrt::Windows::Graphics::Effects;
namespace abi_fx = ABI::Windows::Graphics::Effects;

struct Effect : winrt::implements<Effect, wge::IGraphicsEffect, wge::IGraphicsEffectSource, abi_fx::IGraphicsEffectD2D1Interop>
{
    struct Prop
    {
        std::wstring name;
        wf::IInspectable value;
        abi_fx::GRAPHICS_EFFECT_PROPERTY_MAPPING mapping = abi_fx::GRAPHICS_EFFECT_PROPERTY_MAPPING_DIRECT;
    };

    GUID clsid{};
    winrt::hstring name_;
    std::vector<Prop> props;
    std::vector<wge::IGraphicsEffectSource> sources;

    winrt::hstring Name() const { return name_; }
    void Name(winrt::hstring const& v) { name_ = v; }

    IFACEMETHODIMP GetEffectId(GUID* id) noexcept override
    {
        *id = clsid;
        return S_OK;
    }
    IFACEMETHODIMP GetNamedPropertyMapping(LPCWSTR name, UINT* index, abi_fx::GRAPHICS_EFFECT_PROPERTY_MAPPING* mapping) noexcept override
    {
        for (UINT i = 0; i < props.size(); ++i)
        {
            if (_wcsicmp(props[i].name.c_str(), name) == 0)
            {
                *index = i;
                *mapping = props[i].mapping;
                return S_OK;
            }
        }
        return E_INVALIDARG;
    }
    IFACEMETHODIMP GetPropertyCount(UINT* count) noexcept override
    {
        *count = static_cast<UINT>(props.size());
        return S_OK;
    }
    IFACEMETHODIMP GetProperty(UINT index, ABI::Windows::Foundation::IPropertyValue** value) noexcept override
    {
        if (index >= props.size()) return E_BOUNDS;
        try
        {
            auto pv = props[index].value.as<wf::IPropertyValue>();
            *value = reinterpret_cast<ABI::Windows::Foundation::IPropertyValue*>(winrt::detach_abi(pv));
            return S_OK;
        }
        catch (...) { return winrt::to_hresult(); }
    }
    IFACEMETHODIMP GetSource(UINT index, abi_fx::IGraphicsEffectSource** source) noexcept override
    {
        if (index >= sources.size()) return E_BOUNDS;
        auto copy = sources[index];
        *source = reinterpret_cast<abi_fx::IGraphicsEffectSource*>(winrt::detach_abi(copy));
        return S_OK;
    }
    IFACEMETHODIMP GetSourceCount(UINT* count) noexcept override
    {
        *count = static_cast<UINT>(sources.size());
        return S_OK;
    }
};

inline wf::IInspectable F(float v) { return wf::PropertyValue::CreateSingle(v); }
inline wf::IInspectable U(uint32_t v) { return wf::PropertyValue::CreateUInt32(v); }
inline wf::IInspectable B(bool v) { return wf::PropertyValue::CreateBoolean(v); }
inline wf::IInspectable FA(std::initializer_list<float> v)
{
    std::vector<float> data(v);
    return wf::PropertyValue::CreateSingleArray(data);
}

inline wge::IGraphicsEffectSource Param(const wchar_t* name)
{
    return winrt::Windows::UI::Composition::CompositionEffectSourceParameter(name);
}

inline winrt::com_ptr<Effect> Make(const GUID& clsid, const wchar_t* name = L"")
{
    auto e = winrt::make_self<Effect>();
    e->clsid = clsid;
    e->name_ = name;
    return e;
}

inline wge::IGraphicsEffectSource Src(const winrt::com_ptr<Effect>& e) { return e.as<wge::IGraphicsEffectSource>(); }

// Desfoque gaussiano. Propriedade animável: "<nome>.BlurAmount".
inline winrt::com_ptr<Effect> Blur(const wchar_t* name, float sigma, wge::IGraphicsEffectSource src)
{
    auto e = Make(CLSID_D2D1GaussianBlur, name);
    e->props = {
        { L"BlurAmount", F(sigma) },
        { L"Optimization", U(D2D1_GAUSSIANBLUR_OPTIMIZATION_SPEED) },
        { L"BorderMode", U(D2D1_BORDER_MODE_HARD) },
    };
    e->sources = { src };
    return e;
}

// Cor sólida. Propriedade animável: "<nome>.Color".
inline winrt::com_ptr<Effect> Flood(const wchar_t* name, float r, float g, float b, float a)
{
    auto e = Make(CLSID_D2D1Flood, name);
    e->props = { { L"Color", FA({ r, g, b, a }), abi_fx::GRAPHICS_EFFECT_PROPERTY_MAPPING_COLOR_TO_VECTOR4 } };
    return e;
}

// Saturação (1 = original, >1 reforça as cores). Animável: "<nome>.Saturation".
inline winrt::com_ptr<Effect> Saturation(const wchar_t* name, float amount, wge::IGraphicsEffectSource src)
{
    auto e = Make(CLSID_D2D1Saturation, name);
    e->props = { { L"Saturation", F(amount) } };
    e->sources = { src };
    return e;
}

// Composição source-over: a primeira fonte fica embaixo.
inline winrt::com_ptr<Effect> Over(const wchar_t* name, std::initializer_list<wge::IGraphicsEffectSource> layers)
{
    auto e = Make(CLSID_D2D1Composite, name);
    e->props = { { L"Mode", U(D2D1_COMPOSITE_MODE_SOURCE_OVER) } };
    e->sources.assign(layers.begin(), layers.end());
    return e;
}

// Mistura (D2D1_BLEND_MODE_*): fundo + frente.
inline winrt::com_ptr<Effect> Blend(const wchar_t* name, uint32_t mode, wge::IGraphicsEffectSource background, wge::IGraphicsEffectSource foreground)
{
    auto e = Make(CLSID_D2D1Blend, name);
    e->props = { { L"Mode", U(mode) } };
    e->sources = { background, foreground };
    return e;
}

// Opacidade. Animável: "<nome>.Opacity".
inline winrt::com_ptr<Effect> Opacity(const wchar_t* name, float amount, wge::IGraphicsEffectSource src)
{
    auto e = Make(CLSID_D2D1Opacity, name);
    e->props = { { L"Opacity", F(amount) } };
    e->sources = { src };
    return e;
}

// result = c1*A*B + c2*A + c3*B + c4. Animável: "<nome>.Source1Amount" etc. não mapeado; use Coefficients.
inline winrt::com_ptr<Effect> Arithmetic(const wchar_t* name, float c1, float c2, float c3, float c4, wge::IGraphicsEffectSource a, wge::IGraphicsEffectSource b)
{
    auto e = Make(CLSID_D2D1ArithmeticComposite, name);
    e->props = { { L"Coefficients", FA({ c1, c2, c3, c4 }) }, { L"ClampOutput", B(true) } };
    e->sources = { a, b };
    return e;
}

// Repetição de borda (ladrilho) para texturas pequenas como ruído.
inline winrt::com_ptr<Effect> Tile(const wchar_t* name, wge::IGraphicsEffectSource src)
{
    auto e = Make(CLSID_D2D1Border, name);
    e->props = { { L"ExtendX", U(D2D1_BORDER_EDGE_MODE_WRAP) }, { L"ExtendY", U(D2D1_BORDER_EDGE_MODE_WRAP) } };
    e->sources = { src };
    return e;
}

} // namespace fx
