#pragma once
#include "../CommonInfrastructure/Common.h"
#include <map>

enum class Align { Left, Center, Right };

// Direct3D11 + Direct2D 1.1 renderer presenting a premultiplied-alpha swap chain
// through DirectComposition, so the UI composes over the window's system backdrop.
class Gfx {
public:
    Gfx();
    ~Gfx();
    // overlayWnd (optional): transparent window floating above `hwnd`, used while a child window
    // (the video) covers the client area. Blur() regions there are live system acrylic.
    bool Init(HWND hwnd, HWND overlayWnd = nullptr);
    void SetOverlay(bool on);   // present on the overlay instead of the main window
    bool Overlay() const { return overlayOn_; }
    void Resize(UINT wPx, UINT hPx);
    bool Begin(float dpi);      // false if the device is unusable this frame
    void End();                 // presents; recreates the device if it was lost

    ID2D1DeviceContext* dc() const { return dc_.Get(); }
    ID2D1Factory1* factory() const { return d2dFactory_.Get(); }

    // Drawing helpers (all coordinates in DIPs).
    void Clear(D2D1_COLOR_F c) { dc_->Clear(c); }
    void FillRect(const RectF& r, D2D1_COLOR_F c);
    void FillRound(const RectF& r, float rad, D2D1_COLOR_F c);
    void StrokeRound(const RectF& r, float rad, D2D1_COLOR_F c, float w = 1.f);
    void FillRoundGradient(const RectF& r, float rad, D2D1_COLOR_F a, D2D1_COLOR_F b, bool horizontal = true);
    void StrokeRoundGradient(const RectF& r, float rad, D2D1_COLOR_F a, D2D1_COLOR_F b, float w);
    void FillEllipse(float cx, float cy, float rx, float ry, D2D1_COLOR_F c);
    void StrokeEllipse(float cx, float cy, float rx, float ry, D2D1_COLOR_F c, float w);
    void RadialGlow(float cx, float cy, float rx, float ry, D2D1_COLOR_F c);   // soft blob fading to transparent
    void Arc(float cx, float cy, float rad, float startDeg, float sweepDeg, D2D1_COLOR_F c, float w);
    void Line(float x0, float y0, float x1, float y1, D2D1_COLOR_F c, float w = 1.f);
    void SoftShadow(const RectF& r, float rad, D2D1_COLOR_F c, float spread = 10.f);

    // Frosted panel with a light tint. On the overlay Windows blurs what is behind the window; elsewhere this
    // renderer blurs what it already painted. When Windows has transparency off, `solid` is painted instead.
    void Glass(const RectF& r, float rad, D2D1_COLOR_F tint, D2D1_COLOR_F solid);

    // Text
    void Text(const std::wstring& s, const RectF& r, float size, D2D1_COLOR_F c, DWRITE_FONT_WEIGHT wt = DWRITE_FONT_WEIGHT_NORMAL,
              Align a = Align::Left, bool vcenter = true, bool wrap = false);
    void Icon(wchar_t glyph, const RectF& r, float size, D2D1_COLOR_F c);
    float MeasureText(const std::wstring& s, float size, DWRITE_FONT_WEIGHT wt = DWRITE_FONT_WEIGHT_NORMAL, float maxW = 10000.f, float* outH = nullptr);

    void PushClip(const RectF& r) { dc_->PushAxisAlignedClip(r.d2d(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE); }
    void PopClip() { dc_->PopAxisAlignedClip(); }
    void SetOpacity(float o) { opacity_ = o; }   // multiplies every color drawn
    float Opacity() const { return opacity_; }
    void SetMono(bool m) { mono_ = m; }        // monospace text
    // Bitmaps: device-dependent, re-create them when Generation() changes (device lost).
    ComPtr<ID2D1Bitmap> CreateBitmapBGRA(UINT w, UINT h, const void* pixels, UINT stride);
    // cover = fill dst and crop the overflow; otherwise fit inside dst.
    void DrawBitmap(ID2D1Bitmap* b, const RectF& dst, float opacity = 1.f, bool cover = true, float radius = 0.f);
    // Same picture, scaled down to `size` px and strongly blurred (backgrounds made from a cover).
    ComPtr<ID2D1Bitmap> Blurred(ID2D1Bitmap* b, UINT size, float sigma);
    int Generation() const { return gen_; }
    void SetLocale(const std::wstring& l) { if (locale_ != l) { locale_ = l; formats_.clear(); } }

private:
    bool CreateDevice();
    void CreateTarget();
    bool CreateOverlay();
    void SyncBlur();
    bool Frost(const RectF& r, float rad, D2D1_COLOR_F tint);
    struct Comp;                       // Windows.UI.Composition objects of the overlay
    std::unique_ptr<Comp> comp_;
    struct BlurRegion { RectF r; float rad, alpha; };
    std::vector<BlurRegion> blur_;
    HWND overlay_ = nullptr;
    bool overlayOn_ = false;
    float dpi_ = 96.f;
    IDWriteTextFormat* Format(float size, DWRITE_FONT_WEIGHT wt, bool icon, Align a, bool wrap, bool vcenter);
    ID2D1SolidColorBrush* Brush(D2D1_COLOR_F c);

    HWND hwnd_ = nullptr;
    UINT w_ = 1, h_ = 1;
    float opacity_ = 1.f;
    ComPtr<ID3D11Device> d3d_;
    ComPtr<IDXGISwapChain1> swap_;
    ComPtr<ID2D1Factory1> d2dFactory_;
    ComPtr<ID2D1Device> d2dDevice_;
    ComPtr<ID2D1DeviceContext> dc_;
    ComPtr<ID2D1Bitmap1> target_;
    ComPtr<IDCompositionDevice> dcomp_;
    ComPtr<IDCompositionTarget> dcompTarget_;
    ComPtr<IDCompositionVisual> visual_;
    ComPtr<IDWriteFactory> dwrite_;
    ComPtr<ID2D1SolidColorBrush> brush_;
    std::map<uint64_t, ComPtr<IDWriteTextFormat>> formats_;
    std::wstring iconFont_;
    std::wstring textFont_, displayFont_;
    std::wstring locale_ = L"es";
    std::wstring monoFont_;
    bool mono_ = false;
    int gen_ = 0;
};
