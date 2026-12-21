#include <unknwn.h>
#include "Gfx.h"
#include <d2d1effects.h>
#include <dwmapi.h>
#include <windows.ui.composition.interop.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.Composition.Desktop.h>
namespace wuc = winrt::Windows::UI::Composition;

namespace {
bool FontExists(IDWriteFactory* f, const wchar_t* name) {
    ComPtr<IDWriteFontCollection> col;
    if (FAILED(f->GetSystemFontCollection(&col))) return false;
    UINT32 idx = 0; BOOL exists = FALSE;
    col->FindFamilyName(name, &idx, &exists);
    return exists != FALSE;
}
}

struct Gfx::Comp {
    wuc::Compositor compositor{ nullptr };
    wuc::Desktop::DesktopWindowTarget target{ nullptr };
    wuc::ContainerVisual root{ nullptr }, blurLayer{ nullptr };
    wuc::SpriteVisual content{ nullptr };
    struct Region { wuc::SpriteVisual v{ nullptr }; wuc::CompositionRoundedRectangleGeometry g{ nullptr }; };
    std::vector<Region> regions;
};

Gfx::Gfx() = default;
Gfx::~Gfx() = default;

// Live transparency needs Windows 11 and the user's "Transparency effects" switch.
static bool SystemBlurAllowed() {
    DWORD v = 1, sz = sizeof(v);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"EnableTransparency", RRF_RT_REG_DWORD, nullptr, &v, &sz);
    HIGHCONTRASTW hc{ sizeof(hc) };
    SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0);
    return v != 0 && !(hc.dwFlags & HCF_HIGHCONTRASTON) && WindowsBuild() >= 22000;
}

bool Gfx::CreateOverlay() {
    if (!overlay_) return true;
    try {
        if (!comp_) {
            comp_ = std::make_unique<Comp>();
            BOOL on = TRUE;
            DwmSetWindowAttribute(overlay_, 17 /* DWMWA_USE_HOSTBACKDROPBRUSH */, &on, sizeof(on));
            comp_->compositor = wuc::Compositor();
            auto di = comp_->compositor.as<ABI::Windows::UI::Composition::Desktop::ICompositorDesktopInterop>();
            winrt::check_hresult(di->CreateDesktopWindowTarget(overlay_, TRUE, reinterpret_cast<ABI::Windows::UI::Composition::Desktop::IDesktopWindowTarget**>(winrt::put_abi(comp_->target))));
            comp_->root = comp_->compositor.CreateContainerVisual();
            comp_->root.RelativeSizeAdjustment({ 1, 1 });
            comp_->target.Root(comp_->root);
            comp_->blurLayer = comp_->compositor.CreateContainerVisual();
            comp_->root.Children().InsertAtTop(comp_->blurLayer);
            comp_->content = comp_->compositor.CreateSpriteVisual();
            comp_->content.RelativeSizeAdjustment({ 1, 1 });
            comp_->root.Children().InsertAtTop(comp_->content);
        }
        auto ci = comp_->compositor.as<ABI::Windows::UI::Composition::ICompositorInterop>();
        wuc::ICompositionSurface surf{ nullptr };
        winrt::check_hresult(ci->CreateCompositionSurfaceForSwapChain(swap_.Get(), reinterpret_cast<ABI::Windows::UI::Composition::ICompositionSurface**>(winrt::put_abi(surf))));
        auto br = comp_->compositor.CreateSurfaceBrush(surf);
        br.Stretch(wuc::CompositionStretch::None);
        br.HorizontalAlignmentRatio(0); br.VerticalAlignmentRatio(0);
        comp_->content.Brush(br);
        return true;
    } catch (winrt::hresult_error const&) { comp_.reset(); return false; }
}

void Gfx::SetOverlay(bool on) {
    on = on && comp_;
    if (on == overlayOn_) return;
    overlayOn_ = on;
    if (visual_) {
        visual_->SetContent(on ? nullptr : swap_.Get());
        dcomp_->Commit();
    }
}

void Gfx::Glass(const RectF& r, float rad, D2D1_COLOR_F tint, D2D1_COLOR_F solid) {
    static double checked = -1e9; static bool allowed = false;
    double now = GetTickCount64() / 1000.0;
    if (now - checked > 1) { checked = now; allowed = SystemBlurAllowed(); }
    if (overlayOn_ && allowed) { blur_.push_back({ r, rad, opacity_ }); FillRound(r, rad, tint); }
    else if (overlayOn_ || !allowed || !Frost(r, rad, tint)) FillRound(r, rad, solid);
}

// Blurs what this frame has already painted under the panel (pictures, covers, lists).
bool Gfx::Frost(const RectF& r, float rad, D2D1_COLOR_F tint) {
    constexpr float kSigma = 18, kPad = 40;
    float s = dpi_ / 96.f;
    D2D1_RECT_F c{ std::max(0.f, r.x - kPad), std::max(0.f, r.y - kPad), std::min(w_ / s, r.r() + kPad), std::min(h_ / s, r.b() + kPad) };
    D2D1_RECT_U px{ (UINT)(c.left * s), (UINT)(c.top * s), (UINT)(c.right * s), (UINT)(c.bottom * s) };
    if (px.right <= px.left || px.bottom <= px.top) return false;
    ComPtr<ID2D1Bitmap> copy; ComPtr<ID2D1Effect> blur; ComPtr<ID2D1Image> img; ComPtr<ID2D1ImageBrush> br;
    if (FAILED(dc_->CreateBitmap({ px.right - px.left, px.bottom - px.top }, nullptr, 0, D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), dpi_, dpi_), &copy)) ||
        FAILED(copy->CopyFromRenderTarget(nullptr, dc_.Get(), &px)) || FAILED(dc_->CreateEffect(CLSID_D2D1GaussianBlur, &blur))) return false;
    blur->SetInput(0, copy.Get());
    blur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, kSigma);
    blur->SetValue(D2D1_GAUSSIANBLUR_PROP_OPTIMIZATION, D2D1_GAUSSIANBLUR_OPTIMIZATION_SPEED);
    blur->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);
    blur->GetOutput(&img);
    float x0 = px.left / s, y0 = px.top / s;
    D2D1_IMAGE_BRUSH_PROPERTIES ip = D2D1::ImageBrushProperties({ 0, 0, (px.right - px.left) / s, (px.bottom - px.top) / s });
    if (FAILED(dc_->CreateImageBrush(img.Get(), ip, D2D1::BrushProperties(opacity_, D2D1::Matrix3x2F::Translation(x0, y0)), &br))) return false;
    dc_->FillRoundedRectangle(D2D1::RoundedRect(r.d2d(), rad, rad), br.Get());
    FillRound(r, rad, tint);
    return true;
}

void Gfx::SyncBlur() {
    if (!comp_) return;
    float s = dpi_ / 96.f;
    try {
        while (comp_->regions.size() < blur_.size()) {
            Comp::Region n;
            n.v = comp_->compositor.CreateSpriteVisual();
            n.v.Brush(comp_->compositor.CreateHostBackdropBrush());
            n.g = comp_->compositor.CreateRoundedRectangleGeometry();
            n.v.Clip(comp_->compositor.CreateGeometricClip(n.g));
            comp_->blurLayer.Children().InsertAtTop(n.v);
            comp_->regions.push_back(n);
        }
        for (size_t i = 0; i < comp_->regions.size(); ++i) {
            auto& n = comp_->regions[i];
            bool on = overlayOn_ && i < blur_.size();
            n.v.IsVisible(on);
            if (!on) continue;
            auto& b = blur_[i];
            n.v.Offset({ b.r.x * s, b.r.y * s, 0 });
            n.v.Size({ b.r.w * s, b.r.h * s });
            n.g.Size({ b.r.w * s, b.r.h * s });
            n.g.CornerRadius({ b.rad * s, b.rad * s });
            n.v.Opacity(b.alpha);
        }
    } catch (winrt::hresult_error const&) { }
}

bool Gfx::Init(HWND hwnd, HWND overlayWnd) {
    hwnd_ = hwnd; overlay_ = overlayWnd;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)dwrite_.GetAddressOf()))) return false;
    // Windows 11 ships "Segoe Fluent Icons" and "Segoe UI Variable"; Windows 10 has "Segoe MDL2 Assets" and "Segoe UI".
    iconFont_ = FontExists(dwrite_.Get(), L"Segoe Fluent Icons") ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets";
    textFont_ = FontExists(dwrite_.Get(), L"Segoe UI Variable Text") ? L"Segoe UI Variable Text" : L"Segoe UI";
    displayFont_ = FontExists(dwrite_.Get(), L"Segoe UI Variable Display") ? L"Segoe UI Variable Display" : textFont_;
    monoFont_ = FontExists(dwrite_.Get(), L"Cascadia Mono") ? L"Cascadia Mono" : L"Consolas";
    D2D1_FACTORY_OPTIONS fo{};
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &fo, (void**)d2dFactory_.GetAddressOf()))) return false;
    RECT rc; GetClientRect(hwnd, &rc);
    w_ = std::max<UINT>(1, rc.right); h_ = std::max<UINT>(1, rc.bottom);
    return CreateDevice();
}

bool Gfx::CreateDevice() {
    ++gen_;
    target_.Reset(); dc_.Reset(); d2dDevice_.Reset(); swap_.Reset(); visual_.Reset(); dcompTarget_.Reset(); dcomp_.Reset(); d3d_.Reset(); brush_.Reset();
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, nullptr, 0, D3D11_SDK_VERSION, &d3d_, nullptr, nullptr);
    if (FAILED(hr)) hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, nullptr, 0, D3D11_SDK_VERSION, &d3d_, nullptr, nullptr);
    if (FAILED(hr)) return false;
    ComPtr<IDXGIDevice> dxgiDev; d3d_.As(&dxgiDev);
    ComPtr<IDXGIFactory2> dxgiFactory;
    if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&dxgiFactory)))) return false;

    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width = w_; sd.Height = h_;
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 2;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    sd.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    if (FAILED(dxgiFactory->CreateSwapChainForComposition(d3d_.Get(), &sd, nullptr, &swap_))) return false;

    if (FAILED(d2dFactory_->CreateDevice(dxgiDev.Get(), &d2dDevice_))) return false;
    if (FAILED(d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc_))) return false;
    dc_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);   // ClearType needs an opaque target

    if (FAILED(DCompositionCreateDevice(dxgiDev.Get(), IID_PPV_ARGS(&dcomp_)))) return false;
    if (FAILED(dcomp_->CreateTargetForHwnd(hwnd_, TRUE, &dcompTarget_))) return false;
    if (FAILED(dcomp_->CreateVisual(&visual_))) return false;
    visual_->SetContent(overlayOn_ ? nullptr : swap_.Get());
    dcompTarget_->SetRoot(visual_.Get());
    CreateTarget();
    dcomp_->Commit();
    if (!CreateOverlay() && overlayOn_) SetOverlay(false);
    return true;
}

void Gfx::CreateTarget() {
    ComPtr<IDXGISurface> surf;
    if (FAILED(swap_->GetBuffer(0, IID_PPV_ARGS(&surf)))) return;
    D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    dc_->CreateBitmapFromDxgiSurface(surf.Get(), &bp, &target_);
    dc_->SetTarget(target_.Get());
}

void Gfx::Resize(UINT w, UINT h) {
    w = std::max<UINT>(1, w); h = std::max<UINT>(1, h);
    if (w == w_ && h == h_) return;
    w_ = w; h_ = h;
    if (!swap_) return;
    dc_->SetTarget(nullptr);
    target_.Reset();
    if (FAILED(swap_->ResizeBuffers(0, w_, h_, DXGI_FORMAT_UNKNOWN, 0))) { CreateDevice(); return; }
    CreateTarget();
}

bool Gfx::Begin(float dpi) {
    if (!dc_ || !target_) { if (!CreateDevice()) return false; }
    dpi_ = dpi;
    blur_.clear();
    dc_->SetDpi(dpi, dpi);
    dc_->BeginDraw();
    dc_->SetTransform(D2D1::Matrix3x2F::Identity());
    opacity_ = 1.f;
    return true;
}

void Gfx::End() {
    HRESULT hr = dc_->EndDraw();
    SyncBlur();
    if (SUCCEEDED(hr)) hr = swap_->Present(1, 0);
    if (hr == D2DERR_RECREATE_TARGET || hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        formats_.clear();
        CreateDevice();
    }
}

ID2D1SolidColorBrush* Gfx::Brush(D2D1_COLOR_F c) {
    c.a *= opacity_;
    if (!brush_) dc_->CreateSolidColorBrush(c, &brush_);
    else brush_->SetColor(c);
    return brush_.Get();
}

void Gfx::FillRect(const RectF& r, D2D1_COLOR_F c) { dc_->FillRectangle(r.d2d(), Brush(c)); }
void Gfx::FillRound(const RectF& r, float rad, D2D1_COLOR_F c) { dc_->FillRoundedRectangle(D2D1::RoundedRect(r.d2d(), rad, rad), Brush(c)); }
void Gfx::StrokeRound(const RectF& r, float rad, D2D1_COLOR_F c, float w) {
    RectF q = r.inset(w / 2);
    dc_->DrawRoundedRectangle(D2D1::RoundedRect(q.d2d(), rad, rad), Brush(c), w);
}
void Gfx::FillEllipse(float cx, float cy, float rx, float ry, D2D1_COLOR_F c) { dc_->FillEllipse(D2D1::Ellipse({ cx, cy }, rx, ry), Brush(c)); }
void Gfx::StrokeEllipse(float cx, float cy, float rx, float ry, D2D1_COLOR_F c, float w) { dc_->DrawEllipse(D2D1::Ellipse({ cx, cy }, rx, ry), Brush(c), w); }
void Gfx::Line(float x0, float y0, float x1, float y1, D2D1_COLOR_F c, float w) { dc_->DrawLine({ x0, y0 }, { x1, y1 }, Brush(c), w); }

void Gfx::FillRoundGradient(const RectF& r, float rad, D2D1_COLOR_F a, D2D1_COLOR_F b, bool horizontal) {
    a.a *= opacity_; b.a *= opacity_;
    D2D1_GRADIENT_STOP st[2] = { { 0.f, a }, { 1.f, b } };
    ComPtr<ID2D1GradientStopCollection> col;
    if (FAILED(dc_->CreateGradientStopCollection(st, 2, &col))) return;
    ComPtr<ID2D1LinearGradientBrush> br;
    D2D1_POINT_2F p0{ r.x, r.y }, p1 = horizontal ? D2D1_POINT_2F{ r.r(), r.b() } : D2D1_POINT_2F{ r.x, r.b() };
    if (FAILED(dc_->CreateLinearGradientBrush({ p0, p1 }, col.Get(), &br))) return;
    dc_->FillRoundedRectangle(D2D1::RoundedRect(r.d2d(), rad, rad), br.Get());
}

void Gfx::StrokeRoundGradient(const RectF& r, float rad, D2D1_COLOR_F a, D2D1_COLOR_F b, float w) {
    a.a *= opacity_; b.a *= opacity_;
    D2D1_GRADIENT_STOP st[2] = { { 0.f, a }, { 1.f, b } };
    ComPtr<ID2D1GradientStopCollection> col;
    if (FAILED(dc_->CreateGradientStopCollection(st, 2, &col))) return;
    ComPtr<ID2D1LinearGradientBrush> br;
    if (FAILED(dc_->CreateLinearGradientBrush({ { r.x, r.y }, { r.x, r.b() } }, col.Get(), &br))) return;
    RectF q = r.inset(w / 2);
    dc_->DrawRoundedRectangle(D2D1::RoundedRect(q.d2d(), rad, rad), br.Get(), w);
}

void Gfx::RadialGlow(float cx, float cy, float rx, float ry, D2D1_COLOR_F c) {
    c.a *= opacity_;
    D2D1_COLOR_F mid = c; mid.a *= 0.45f;
    D2D1_COLOR_F end = c; end.a = 0;
    D2D1_GRADIENT_STOP st[3] = { { 0.f, c }, { 0.5f, mid }, { 1.f, end } };
    ComPtr<ID2D1GradientStopCollection> col;
    if (FAILED(dc_->CreateGradientStopCollection(st, 3, &col))) return;
    ComPtr<ID2D1RadialGradientBrush> br;
    if (FAILED(dc_->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties({ cx, cy }, { 0, 0 }, rx, ry), col.Get(), &br))) return;
    dc_->FillEllipse(D2D1::Ellipse({ cx, cy }, rx, ry), br.Get());
}

void Gfx::SoftShadow(const RectF& r, float rad, D2D1_COLOR_F c, float spread) {
    // Cheap layered shadow: a few expanding translucent rounded rects, offset downward.
    const int steps = 5;
    for (int i = steps; i >= 1; --i) {
        float t = (float)i / steps;
        RectF q{ r.x - spread * t * 0.6f, r.y - spread * t * 0.3f + spread * 0.35f, r.w + spread * t * 1.2f, r.h + spread * t * 1.1f };
        FillRound(q, rad + spread * t, WithAlpha(c, (1.f - t) * 0.35f + 0.05f));
    }
}

void Gfx::Arc(float cx, float cy, float rad, float startDeg, float sweepDeg, D2D1_COLOR_F c, float w) {
    if (sweepDeg <= 0.1f) return;
    sweepDeg = std::min(sweepDeg, 359.9f);
    const float k = 3.14159265f / 180.f;
    D2D1_POINT_2F p0{ cx + rad * cosf(startDeg * k), cy + rad * sinf(startDeg * k) };
    D2D1_POINT_2F p1{ cx + rad * cosf((startDeg + sweepDeg) * k), cy + rad * sinf((startDeg + sweepDeg) * k) };
    ComPtr<ID2D1PathGeometry> g;
    if (FAILED(d2dFactory_->CreatePathGeometry(&g))) return;
    ComPtr<ID2D1GeometrySink> s;
    g->Open(&s);
    s->BeginFigure(p0, D2D1_FIGURE_BEGIN_HOLLOW);
    s->AddArc(D2D1::ArcSegment(p1, { rad, rad }, 0, D2D1_SWEEP_DIRECTION_CLOCKWISE, sweepDeg > 180 ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
    s->EndFigure(D2D1_FIGURE_END_OPEN);
    s->Close();
    ComPtr<ID2D1StrokeStyle> ss;
    D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND);
    d2dFactory_->CreateStrokeStyle(sp, nullptr, 0, &ss);
    dc_->DrawGeometry(g.Get(), Brush(c), w, ss.Get());
}

IDWriteTextFormat* Gfx::Format(float size, DWRITE_FONT_WEIGHT wt, bool icon, Align a, bool wrap, bool vcenter) {
    uint64_t key = ((uint64_t)(size * 4) << 24) | ((uint64_t)wt << 8) | (icon << 6) | ((int)a << 3) | (wrap << 1) | (uint64_t)vcenter | ((uint64_t)(mono_ && !icon) << 62);
    auto it = formats_.find(key);
    if (it != formats_.end()) return it->second.Get();
    ComPtr<IDWriteTextFormat> f;
    dwrite_->CreateTextFormat(icon ? iconFont_.c_str() : (mono_ ? monoFont_.c_str() : size >= 19.f ? displayFont_.c_str() : textFont_.c_str()), nullptr, wt, DWRITE_FONT_STYLE_NORMAL,
                              DWRITE_FONT_STRETCH_NORMAL, size, locale_.c_str(), &f);
    if (!f) return nullptr;
    f->SetTextAlignment(a == Align::Left ? DWRITE_TEXT_ALIGNMENT_LEADING : a == Align::Center ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_TRAILING);
    f->SetParagraphAlignment(vcenter ? DWRITE_PARAGRAPH_ALIGNMENT_CENTER : DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    f->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    if (!wrap) {
        DWRITE_TRIMMING tr{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
        ComPtr<IDWriteInlineObject> ell;
        dwrite_->CreateEllipsisTrimmingSign(f.Get(), &ell);
        f->SetTrimming(&tr, ell.Get());
    }
    formats_[key] = f;
    return f.Get();
}

void Gfx::Text(const std::wstring& s, const RectF& r, float size, D2D1_COLOR_F c, DWRITE_FONT_WEIGHT wt, Align a, bool vcenter, bool wrap) {
    if (s.empty()) return;
    IDWriteTextFormat* f = Format(size, wt, false, a, wrap, vcenter);
    if (f) dc_->DrawTextW(s.c_str(), (UINT32)s.size(), f, r.d2d(), Brush(c), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void Gfx::Icon(wchar_t glyph, const RectF& r, float size, D2D1_COLOR_F c) {
    IDWriteTextFormat* f = Format(size, DWRITE_FONT_WEIGHT_NORMAL, true, Align::Center, false, true);
    if (f) dc_->DrawTextW(&glyph, 1, f, r.d2d(), Brush(c));
}

float Gfx::MeasureText(const std::wstring& s, float size, DWRITE_FONT_WEIGHT wt, float maxW, float* outH) {
    IDWriteTextFormat* f = Format(size, wt, false, Align::Left, maxW < 9999.f, false);
    ComPtr<IDWriteTextLayout> l;
    if (!f || FAILED(dwrite_->CreateTextLayout(s.c_str(), (UINT32)s.size(), f, maxW, 10000.f, &l))) return 0;
    DWRITE_TEXT_METRICS m{};
    l->GetMetrics(&m);
    if (outH) *outH = m.height;
    return m.widthIncludingTrailingWhitespace;
}

ComPtr<ID2D1Bitmap> Gfx::CreateBitmapBGRA(UINT w, UINT h, const void* px, UINT stride) {
    ComPtr<ID2D1Bitmap> b;
    if (!dc_) return b;
    D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    dc_->CreateBitmap(D2D1::SizeU(w, h), px, stride, bp, &b);
    return b;
}

void Gfx::DrawBitmap(ID2D1Bitmap* b, const RectF& dst, float opacity, bool cover, float radius) {
    if (!b || dst.w <= 0 || dst.h <= 0) return;
    D2D1_SIZE_F sz = b->GetSize();
    if (sz.width <= 0 || sz.height <= 0) return;
    float sx = dst.w / sz.width, sy = dst.h / sz.height;
    float s = cover ? std::max(sx, sy) : std::min(sx, sy);
    float w = sz.width * s, h = sz.height * s;
    float x = dst.x + (dst.w - w) / 2, y = dst.y + (dst.h - h) / 2;
    ComPtr<ID2D1BitmapBrush> br;
    D2D1_BITMAP_BRUSH_PROPERTIES bbp = D2D1::BitmapBrushProperties(D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    if (FAILED(dc_->CreateBitmapBrush(b, bbp, &br))) return;
    br->SetTransform(D2D1::Matrix3x2F::Scale(s, s) * D2D1::Matrix3x2F::Translation(x, y));
    br->SetOpacity(opacity * opacity_);
    RectF area = cover ? dst : RectF{ x, y, w, h };
    if (radius > 0) dc_->FillRoundedRectangle(D2D1::RoundedRect(area.d2d(), radius, radius), br.Get());
    else dc_->FillRectangle(area.d2d(), br.Get());
}

ComPtr<ID2D1Bitmap> Gfx::Blurred(ID2D1Bitmap* b, UINT size, float sigma) {
    ComPtr<ID2D1Bitmap1> out;
    if (!b || !dc_) return out;
    D2D1_SIZE_F sz = b->GetSize();
    ComPtr<ID2D1DeviceContext> dc;
    if (FAILED(d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc))) return out;
    if (FAILED(dc->CreateBitmap({ size, size }, nullptr, 0, D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)), &out))) return out;
    ComPtr<ID2D1Effect> scale, blur;
    dc->CreateEffect(CLSID_D2D1Scale, &scale);
    dc->CreateEffect(CLSID_D2D1GaussianBlur, &blur);
    if (!scale || !blur) { out.Reset(); return out; }
    float s = std::max(size / sz.width, size / sz.height);
    scale->SetInput(0, b);
    scale->SetValue(D2D1_SCALE_PROP_SCALE, D2D1::Vector2F(s, s));
    scale->SetValue(D2D1_SCALE_PROP_INTERPOLATION_MODE, D2D1_SCALE_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
    blur->SetInputEffect(0, scale.Get());
    blur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, sigma);
    blur->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);
    dc->SetTarget(out.Get());
    dc->BeginDraw();
    dc->Clear(D2D1::ColorF(0, 0, 0, 1));
    dc->DrawImage(blur.Get(), D2D1::Point2F((size - sz.width * s) / 2, (size - sz.height * s) / 2));
    if (FAILED(dc->EndDraw())) out.Reset();
    return out;
}
