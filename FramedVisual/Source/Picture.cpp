#include "Picture.h"
#include <wincodec.h>
#include <propvarutil.h>
#include <jxl/decode.h>
#include <jxl/thread_parallel_runner.h>

namespace {

constexpr UINT kMaxSide = 16384;                       // Direct3D 11 texture limit
constexpr double kFullPixels = 80e6;                   // decoded 1:1 up to here; larger images use previews + regions
constexpr double kPreviewPixels = 24e6;
constexpr size_t kAnimBudget = 768ull << 20;

using Src = ComPtr<IWICBitmapSource>;

ComPtr<IWICImagingFactory> Factory() {
    ComPtr<IWICImagingFactory> f;
    CoCreateInstance(CLSID_WICImagingFactory2, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
    return f;
}

bool QueryUInt(IWICMetadataQueryReader* q, const wchar_t* name, UINT& out) {
    PROPVARIANT v; PropVariantInit(&v);
    ULONG u = 0;
    bool ok = q && SUCCEEDED(q->GetMetadataByName(name, &v)) && SUCCEEDED(PropVariantToUInt32(v, &u));
    if (ok) out = u;
    PropVariantClear(&v);
    return ok;
}

std::wstring FormatName(IWICBitmapDecoder* d, const std::wstring& ext) {
    GUID g{};
    d->GetContainerFormat(&g);
    if (g == GUID_ContainerFormatJpeg) return L"JPEG";
    if (g == GUID_ContainerFormatPng) return L"PNG";
    if (g == GUID_ContainerFormatGif) return L"GIF";
    if (g == GUID_ContainerFormatBmp) return L"BMP";
    if (g == GUID_ContainerFormatIco) return L"ICO";
    if (g == GUID_ContainerFormatWmp) return L"JPEG XR";
    if (g == GUID_ContainerFormatDds) return L"DDS";
    if (g == GUID_ContainerFormatHeif) return ext == L"avif" ? L"AVIF" : L"HEIF";
    if (g == GUID_ContainerFormatWebp) return L"WebP";
    if (g == GUID_ContainerFormatTiff) return L"TIFF";
    std::wstring e = ext;
    CharUpperBuffW(e.data(), (DWORD)e.size());
    return L"RAW (" + e + L")";
}

WICBitmapTransformOptions Transform(int o) {
    switch (o) {
    case 2: return WICBitmapTransformFlipHorizontal;
    case 3: return WICBitmapTransformRotate180;
    case 4: return WICBitmapTransformFlipVertical;
    case 5: return (WICBitmapTransformOptions)(WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal);
    case 6: return WICBitmapTransformRotate90;
    case 7: return (WICBitmapTransformOptions)(WICBitmapTransformRotate270 | WICBitmapTransformFlipHorizontal);
    case 8: return WICBitmapTransformRotate270;
    default: return WICBitmapTransformRotate0;
    }
}

Src Scale(IWICImagingFactory* f, Src s, double k) {
    UINT w = 0, h = 0;
    s->GetSize(&w, &h);
    if (k >= 1) return s;
    ComPtr<IWICBitmapScaler> sc;
    if (FAILED(f->CreateBitmapScaler(&sc)) || FAILED(sc->Initialize(s.Get(), std::max(1u, (UINT)std::lround(w * k)), std::max(1u, (UINT)std::lround(h * k)), WICBitmapInterpolationModeFant))) return nullptr;
    return sc;
}

bool HasAlpha(IWICImagingFactory* f, IWICBitmapSource* s) {
    WICPixelFormatGUID pf{};
    ComPtr<IWICComponentInfo> ci; ComPtr<IWICPixelFormatInfo2> pi;
    BOOL a = FALSE;
    if (SUCCEEDED(s->GetPixelFormat(&pf)) && SUCCEEDED(f->CreateComponentInfo(pf, &ci)) && SUCCEEDED(ci.As(&pi))) pi->SupportsTransparency(&a);
    if (pf == GUID_WICPixelFormat8bppIndexed || pf == GUID_WICPixelFormat4bppIndexed || pf == GUID_WICPixelFormat2bppIndexed || pf == GUID_WICPixelFormat1bppIndexed) {
        ComPtr<IWICPalette> pal;
        if (SUCCEEDED(f->CreatePalette(&pal)) && SUCCEEDED(s->CopyPalette(pal.Get()))) pal->HasAlpha(&a);
    }
    return a != FALSE;
}

// True if the profile is the ordinary sRGB one (no conversion needed).
bool IsSrgb(const std::vector<BYTE>& icc) {
    static const char16_t w[] = u"sRGB";
    std::string_view v((const char*)icc.data(), std::min<size_t>(icc.size(), 4096));
    return v.find("sRGB") != v.npos || v.find(std::string_view((const char*)w, 8)) != v.npos ||
           v.find(std::string_view("\0s\0R\0G\0B", 8)) != v.npos;
}

std::vector<BYTE> ReadIcc(const std::wstring& path) {
    std::vector<BYTE> b;
    if (path.empty()) return b;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return b;
    LARGE_INTEGER s{};
    DWORD n = 0;
    if (GetFileSizeEx(h, &s) && s.QuadPart > 0 && s.QuadPart < (8 << 20)) { b.resize((size_t)s.QuadPart); if (!ReadFile(h, b.data(), (DWORD)b.size(), &n, nullptr) || n != b.size()) b.clear(); }
    CloseHandle(h);
    return b;
}

ComPtr<IWICColorContext> EmbeddedProfile(IWICImagingFactory* f, IWICBitmapFrameDecode* fr) {
    UINT n = 0;
    ComPtr<IWICColorContext> best;
    if (FAILED(fr->GetColorContexts(0, nullptr, &n)) || !n || n > 8) return best;
    std::vector<ComPtr<IWICColorContext>> c(n);
    std::vector<IWICColorContext*> raw(n);
    for (UINT i = 0; i < n; ++i) { if (FAILED(f->CreateColorContext(&c[i]))) return best; raw[i] = c[i].Get(); }
    if (FAILED(fr->GetColorContexts(n, raw.data(), &n))) return best;
    for (UINT i = 0; i < n; ++i) {
        WICColorContextType t{};
        c[i]->GetType(&t);
        if (t == WICColorContextProfile) return c[i];
        UINT cs = 0;
        if (t == WICColorContextExifColorSpace && SUCCEEDED(c[i]->GetExifColorSpace(&cs)) && cs == 2) best = c[i];   // Adobe RGB
    }
    return best;
}

// Converts to the display's colours when the picture or the display is not plain sRGB. Returns the source itself otherwise.
Src Manage(IWICImagingFactory* f, Src s, IWICColorContext* from, const std::wstring& monitorIcc, bool& managed) {
    std::vector<BYTE> mon = ReadIcc(monitorIcc);
    bool monSrgb = mon.empty() || IsSrgb(mon), srcSrgb = true;
    if (from) {
        WICColorContextType t{}; from->GetType(&t);
        UINT n = 0;
        if (t == WICColorContextExifColorSpace) srcSrgb = false;
        else if (SUCCEEDED(from->GetProfileBytes(0, nullptr, &n)) && n) { std::vector<BYTE> b(n); from->GetProfileBytes(n, b.data(), &n); srcSrgb = IsSrgb(b); }
    }
    if (monSrgb && srcSrgb) return s;
    ComPtr<IWICColorContext> src = from, dst;
    if (!src) { if (FAILED(f->CreateColorContext(&src)) || FAILED(src->InitializeFromExifColorSpace(1))) return s; }
    if (FAILED(f->CreateColorContext(&dst))) return s;
    if (FAILED(monSrgb ? dst->InitializeFromExifColorSpace(1) : dst->InitializeFromMemory(mon.data(), (UINT)mon.size()))) return s;
    ComPtr<IWICColorTransform> t;
    if (FAILED(f->CreateColorTransformer(&t)) || FAILED(t->Initialize(s.Get(), src.Get(), dst.Get(), GUID_WICPixelFormat32bppBGRA))) return s;
    managed = true;
    return t;
}

bool Copy(IWICImagingFactory* f, Src s, std::vector<uint8_t>& px, UINT& w, UINT& h) {
    ComPtr<IWICFormatConverter> cv;
    if (!s || FAILED(s->GetSize(&w, &h)) || !w || !h) return false;
    if (FAILED(f->CreateFormatConverter(&cv)) || FAILED(cv->Initialize(s.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeMedianCut))) return false;
    px.resize((size_t)w * h * 4);
    // In strips: one CopyPixels call cannot exceed 4 GB and strips keep decoders cache-friendly.
    for (UINT y = 0; y < h; y += 512) {
        WICRect r{ 0, (INT)y, (INT)w, (INT)std::min(512u, h - y) };
        if (FAILED(cv->CopyPixels(&r, w * 4, w * 4 * r.Height, px.data() + (size_t)y * w * 4))) return y > 0;   // a cut file still shows what it has
    }
    return true;
}

Src Orient(IWICImagingFactory* f, Src s, int o) {
    if (o <= 1) return s;
    ComPtr<IWICBitmapFlipRotator> r;
    // The rotator reads its source in random order: cache it first.
    ComPtr<IWICBitmap> b;
    if (FAILED(f->CreateBitmapFromSource(s.Get(), WICBitmapCacheOnLoad, &b)) || FAILED(f->CreateBitmapFlipRotator(&r)) || FAILED(r->Initialize(b.Get(), Transform(o)))) return s;
    return r;
}

// Frame composition shared by GIF, APNG and WebP.
struct Canvas {
    UINT W, H;
    std::vector<uint8_t> px, saved;
    Canvas(UINT w, UINT h) : W(w), H(h), px((size_t)w * h * 4, 0) {}
    enum Dispose { Keep, Clear, Previous };
    void Draw(const std::vector<uint8_t>& p, UINT pw, UINT ph, UINT left, UINT top, bool blend, Dispose d) {
        if (d == Previous) saved = px;
        for (UINT y = 0; y < ph && top + y < H; ++y) {
            const uint8_t* s = &p[(size_t)y * pw * 4];
            uint8_t* t = &px[((size_t)(top + y) * W + std::min(left, W - 1)) * 4];
            UINT n = left < W ? std::min(pw, W - left) : 0;
            if (!blend) { memcpy(t, s, (size_t)n * 4); continue; }
            for (UINT x = 0; x < n; ++x, s += 4, t += 4) {
                uint32_t ia = 255 - s[3];
                if (ia == 255) continue;
                for (int c = 0; c < 4; ++c) t[c] = (uint8_t)(s[c] + (t[c] * ia + 127) / 255);   // premultiplied "over"
            }
        }
    }
    void After(UINT pw, UINT ph, UINT left, UINT top, Dispose d) {
        if (d == Previous && !saved.empty()) px.swap(saved);
        if (d == Clear) for (UINT y = 0; y < ph && top + y < H; ++y) if (left < W) memset(&px[((size_t)(top + y) * W + left) * 4], 0, (size_t)std::min(pw, W - left) * 4);
    }
};

bool AddFrame(Picture& p, const Canvas& c, int delay) {
    if ((p.frames.size() + 1) * c.px.size() > kAnimBudget) { p.truncated = true; return false; }
    p.frames.push_back({ c.px, delay < 20 ? 100 : delay });   // like browsers: 0 or 10 ms means "unspecified"
    return true;
}

bool LoadGif(IWICImagingFactory* f, IWICBitmapDecoder* d, UINT count, Picture& p) {
    ComPtr<IWICMetadataQueryReader> gq;
    d->GetMetadataQueryReader(&gq);
    UINT W = 0, H = 0;
    if (!QueryUInt(gq.Get(), L"/logscrdesc/Width", W) || !QueryUInt(gq.Get(), L"/logscrdesc/Height", H) || !W || !H || (uint64_t)W * H > 64u << 20) return false;
    Canvas c(W, H);
    p.w = p.srcW = W; p.h = p.srcH = H;
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IWICBitmapFrameDecode> fr; ComPtr<IWICMetadataQueryReader> q;
        if (FAILED(d->GetFrame(i, &fr))) break;
        fr->GetMetadataQueryReader(&q);
        UINT l = 0, t = 0, delay = 0, disp = 0, w = 0, h = 0;
        QueryUInt(q.Get(), L"/imgdesc/Left", l); QueryUInt(q.Get(), L"/imgdesc/Top", t);
        QueryUInt(q.Get(), L"/grctlext/Delay", delay); QueryUInt(q.Get(), L"/grctlext/Disposal", disp);
        std::vector<uint8_t> px;
        if (!Copy(f, fr, px, w, h)) break;
        auto dd = disp == 2 ? Canvas::Clear : disp == 3 ? Canvas::Previous : Canvas::Keep;
        c.Draw(px, w, h, l, t, true, dd);
        if (!AddFrame(p, c, (int)delay * 10)) break;
        c.After(w, h, l, t, dd);
    }
    return !p.frames.empty();
}

std::vector<uint8_t> ReadAll(const std::wstring& path, size_t limit) {
    std::vector<uint8_t> b;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) return b;
    LARGE_INTEGER s{};
    if (GetFileSizeEx(h, &s) && s.QuadPart > 0 && (uint64_t)s.QuadPart <= limit) {
        b.resize((size_t)s.QuadPart);
        size_t o = 0; DWORD n = 0;
        while (o < b.size() && ReadFile(h, b.data() + o, (DWORD)std::min<size_t>(b.size() - o, 1 << 28), &n, nullptr) && n) o += n;
        b.resize(o);
    }
    CloseHandle(h);
    return b;
}

bool DecodeBytes(IWICImagingFactory* f, std::vector<uint8_t>& data, std::vector<uint8_t>& px, UINT& w, UINT& h) {
    ComPtr<IWICStream> st; ComPtr<IWICBitmapDecoder> d; ComPtr<IWICBitmapFrameDecode> fr;
    return SUCCEEDED(f->CreateStream(&st)) && SUCCEEDED(st->InitializeFromMemory(data.data(), (DWORD)data.size())) &&
           SUCCEEDED(f->CreateDecoderFromStream(st.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &d)) && SUCCEEDED(d->GetFrame(0, &fr)) && Copy(f, fr, px, w, h);
}

uint32_t Be32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }
uint32_t Le24(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16); }
void PutBe32(std::vector<uint8_t>& v, uint32_t x) { for (int i = 24; i >= 0; i -= 8) v.push_back((uint8_t)(x >> i)); }

uint32_t Crc(const uint8_t* p, size_t n) {
    static uint32_t t[256];
    static std::once_flag once;
    std::call_once(once, [] { for (uint32_t i = 0; i < 256; ++i) { uint32_t c = i; for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1; t[i] = c; } });
    uint32_t c = ~0u;
    for (size_t i = 0; i < n; ++i) c = t[(c ^ p[i]) & 255] ^ (c >> 8);
    return ~c;
}

// APNG: WIC shows only the default image, so every frame is rebuilt as a small PNG and decoded by WIC.
bool LoadApng(IWICImagingFactory* f, const std::vector<uint8_t>& b, Picture& p) {
    if (b.size() < 57 || memcmp(b.data(), "\x89PNG\r\n\x1a\n", 8) != 0) return false;
    struct Fr { uint32_t w, h, x, y; int delay, disp, blend; std::vector<uint8_t> data; };
    std::vector<Fr> fr;
    std::vector<uint8_t> ihdr, extra;
    bool animated = false, seenIdat = false;
    for (size_t o = 8; o + 12 <= b.size();) {
        uint32_t n = Be32(&b[o]);
        const uint8_t* t = &b[o + 4]; const uint8_t* d = t + 4;
        if (n > b.size() - o - 12) break;
        auto is = [&](const char* s) { return memcmp(t, s, 4) == 0; };
        if (is("IHDR") && n == 13) ihdr.assign(d, d + n);
        else if (is("acTL")) animated = true;
        else if (is("fcTL") && n == 26) {
            uint32_t num = (d[20] << 8) | d[21], den = (d[22] << 8) | d[23];
            fr.push_back({ Be32(d + 4), Be32(d + 8), Be32(d + 12), Be32(d + 16), (int)(num * 1000 / (den ? den : 100)), d[24], d[25], {} });
        } else if (is("IDAT")) {
            if (!animated) return false;   // acTL must come before IDAT: ordinary PNG
            seenIdat = true;
            if (!fr.empty()) fr.back().data.insert(fr.back().data.end(), d, d + n);
        } else if (is("fdAT") && n > 4 && !fr.empty()) fr.back().data.insert(fr.back().data.end(), d + 4, d + n);
        else if (is("IEND")) break;
        else if (!seenIdat && (is("PLTE") || is("tRNS") || is("gAMA") || is("cHRM") || is("sRGB") || is("sBIT"))) extra.insert(extra.end(), &b[o], d + n + 4);
        o += (size_t)n + 12;
    }
    if (ihdr.empty() || fr.size() < 2) return false;
    UINT W = Be32(&ihdr[0]), H = Be32(&ihdr[4]);
    if (!W || !H || (uint64_t)W * H > 64u << 20) return false;
    Canvas c(W, H);
    p.w = p.srcW = W; p.h = p.srcH = H;
    for (size_t i = 0; i < fr.size(); ++i) {
        Fr& r = fr[i];
        if (r.data.empty() || !r.w || !r.h || r.w > W || r.h > H) continue;
        std::vector<uint8_t> png(b.begin(), b.begin() + 8);
        auto chunk = [&](const char* type, const std::vector<uint8_t>& data) {
            PutBe32(png, (uint32_t)data.size());
            size_t s = png.size();
            png.insert(png.end(), type, type + 4);
            png.insert(png.end(), data.begin(), data.end());
            PutBe32(png, Crc(&png[s], png.size() - s));
        };
        std::vector<uint8_t> h;
        PutBe32(h, r.w); PutBe32(h, r.h);
        h.insert(h.end(), ihdr.begin() + 8, ihdr.end());
        chunk("IHDR", h);
        png.insert(png.end(), extra.begin(), extra.end());
        chunk("IDAT", r.data);
        chunk("IEND", {});
        std::vector<uint8_t> px; UINT w = 0, hh = 0;
        if (!DecodeBytes(f, png, px, w, hh)) break;
        auto dd = r.disp == 1 || (r.disp == 2 && i == 0) ? Canvas::Clear : r.disp == 2 ? Canvas::Previous : Canvas::Keep;
        c.Draw(px, w, hh, r.x, r.y, r.blend == 1, dd);
        if (!AddFrame(p, c, r.delay)) break;
        c.After(w, hh, r.x, r.y, dd);
    }
    return p.frames.size() > 1;
}

// Animated WebP: each ANMF chunk is rewrapped as a still WebP for WIC.
bool LoadWebpAnim(IWICImagingFactory* f, const std::vector<uint8_t>& b, Picture& p) {
    if (b.size() < 30 || memcmp(&b[0], "RIFF", 4) || memcmp(&b[8], "WEBPVP8X", 8) || !(b[20] & 2)) return false;
    UINT W = Le24(&b[24]) + 1, H = Le24(&b[27]) + 1;
    if ((uint64_t)W * H > 64u << 20) return false;
    Canvas c(W, H);
    p.w = p.srcW = W; p.h = p.srcH = H;
    auto le32 = [](std::vector<uint8_t>& v, uint32_t x) { for (int i = 0; i < 4; ++i) v.push_back((uint8_t)(x >> (8 * i))); };
    for (size_t o = 12; o + 8 <= b.size();) {
        uint32_t n = Le24(&b[o + 4]) | ((uint32_t)b[o + 7] << 24);
        if (n > b.size() - o - 8) break;
        const uint8_t* d = &b[o] + 8;
        if (memcmp(&b[o], "ANMF", 4) == 0 && n > 24) {
            uint32_t x = Le24(d) * 2, y = Le24(d + 3) * 2, w = Le24(d + 6) + 1, h = Le24(d + 9) + 1, delay = Le24(d + 12);
            bool clear = d[15] & 1, noBlend = (d[15] & 2) != 0, hasAlph = memcmp(d + 16, "ALPH", 4) == 0;
            std::vector<uint8_t> v{ 'R', 'I', 'F', 'F' };
            le32(v, 4 + (hasAlph ? 18 : 0) + (n - 16));
            for (char ch : { 'W', 'E', 'B', 'P' }) v.push_back(ch);
            if (hasAlph) {
                for (char ch : { 'V', 'P', '8', 'X' }) v.push_back(ch);
                le32(v, 10); le32(v, 0x10);
                for (uint32_t q : { w - 1, h - 1 }) for (int i = 0; i < 3; ++i) v.push_back((uint8_t)(q >> (8 * i)));
            }
            v.insert(v.end(), d + 16, d + n);
            std::vector<uint8_t> px; UINT pw = 0, ph = 0;
            if (!DecodeBytes(f, v, px, pw, ph)) break;
            auto dd = clear ? Canvas::Clear : Canvas::Keep;
            c.Draw(px, pw, ph, x, y, !noBlend, dd);
            if (!AddFrame(p, c, (int)delay)) break;
            c.After(pw, ph, x, y, dd);
        }
        o += 8 + (size_t)n + (n & 1);
    }
    return p.frames.size() > 1;
}

bool LoadJxl(IWICImagingFactory* f, const std::vector<uint8_t>& b, Picture& p, const std::wstring& monitorIcc) {
    std::unique_ptr<JxlDecoder, decltype(&JxlDecoderDestroy)> dec(JxlDecoderCreate(nullptr), JxlDecoderDestroy);
    std::unique_ptr<void, decltype(&JxlThreadParallelRunnerDestroy)> run(JxlThreadParallelRunnerCreate(nullptr, JxlThreadParallelRunnerDefaultNumWorkerThreads()), JxlThreadParallelRunnerDestroy);
    if (!dec || !run) return false;
    JxlDecoderSetParallelRunner(dec.get(), JxlThreadParallelRunner, run.get());
    JxlDecoderSubscribeEvents(dec.get(), JXL_DEC_BASIC_INFO | JXL_DEC_COLOR_ENCODING | JXL_DEC_FRAME | JXL_DEC_FULL_IMAGE);
    JxlDecoderSetInput(dec.get(), b.data(), b.size());
    JxlDecoderCloseInput(dec.get());
    JxlBasicInfo info{};
    JxlPixelFormat fmt{ 4, JXL_TYPE_UINT8, JXL_NATIVE_ENDIAN, 0 };
    std::vector<uint8_t> icc, px;
    int delay = 0;
    for (;;) {
        JxlDecoderStatus s = JxlDecoderProcessInput(dec.get());
        if (s == JXL_DEC_SUCCESS || s == JXL_DEC_ERROR || s == JXL_DEC_NEED_MORE_INPUT) break;
        if (s == JXL_DEC_BASIC_INFO) {
            if (JxlDecoderGetBasicInfo(dec.get(), &info) != JXL_DEC_SUCCESS || !info.xsize || !info.ysize || (double)info.xsize * info.ysize > 400e6) return false;
            p.alpha = info.alpha_bits > 0;
            p.orientation = info.orientation;
        } else if (s == JXL_DEC_COLOR_ENCODING) {
            JxlColorEncoding srgb{};
            srgb.color_space = JXL_COLOR_SPACE_RGB; srgb.white_point = JXL_WHITE_POINT_D65; srgb.primaries = JXL_PRIMARIES_SRGB;
            srgb.transfer_function = JXL_TRANSFER_FUNCTION_SRGB; srgb.rendering_intent = JXL_RENDERING_INTENT_RELATIVE;
            JxlDecoderSetPreferredColorProfile(dec.get(), &srgb);
            size_t n = 0;
            if (JxlDecoderGetICCProfileSize(dec.get(), JXL_COLOR_PROFILE_TARGET_DATA, &n) == JXL_DEC_SUCCESS && n < (8u << 20)) {
                icc.resize(n);
                JxlDecoderGetColorAsICCProfile(dec.get(), JXL_COLOR_PROFILE_TARGET_DATA, icc.data(), n);
            }
        } else if (s == JXL_DEC_FRAME) {
            JxlFrameHeader h{};
            JxlDecoderGetFrameHeader(dec.get(), &h);
            delay = info.have_animation && info.animation.tps_numerator ? (int)(1000.0 * h.duration * info.animation.tps_denominator / info.animation.tps_numerator) : 0;
        } else if (s == JXL_DEC_NEED_IMAGE_OUT_BUFFER) {
            size_t n = 0;
            if (JxlDecoderImageOutBufferSize(dec.get(), &fmt, &n) != JXL_DEC_SUCCESS) return false;
            px.resize(n);
            if (JxlDecoderSetImageOutBuffer(dec.get(), &fmt, px.data(), n) != JXL_DEC_SUCCESS) return false;
        } else if (s == JXL_DEC_FULL_IMAGE) {
            // RGBA -> display colours -> premultiplied BGRA through WIC, at preview size when huge.
            UINT W = info.xsize, H = info.ysize;
            ComPtr<IWICBitmap> bmp;
            if ((uint64_t)W * 4 * H > 0xFFFFFFFFull || FAILED(f->CreateBitmapFromMemory(W, H, GUID_WICPixelFormat32bppRGBA, W * 4, (UINT)px.size(), px.data(), &bmp))) return false;
            ComPtr<IWICColorContext> cc;
            if (!icc.empty() && SUCCEEDED(f->CreateColorContext(&cc)) && FAILED(cc->InitializeFromMemory(icc.data(), (UINT)icc.size()))) cc.Reset();
            double k = std::min({ 1.0, (double)kMaxSide / W, (double)kMaxSide / H });
            Src src = Manage(f, Scale(f, bmp, k), cc.Get(), monitorIcc, p.colorManaged);
            PicFrame fr; fr.delayMs = info.have_animation ? (delay < 20 ? 100 : delay) : 0;
            if (!Copy(f, src, fr.px, p.w, p.h)) return false;
            p.srcW = p.w; p.srcH = p.h;
            if ((p.frames.size() + 1) * fr.px.size() > kAnimBudget && !p.frames.empty()) { p.truncated = true; break; }
            p.frames.push_back(std::move(fr));
        }
    }
    p.format = L"JPEG XL";
    return !p.frames.empty();
}

bool IsRaw(const std::wstring& e) {
    for (auto x : { L"dng", L"cr2", L"cr3", L"nef", L"nrw", L"arw", L"srf", L"sr2", L"orf", L"rw2", L"raf", L"pef", L"srw", L"3fr", L"rwl", L"raw" }) if (e == x) return true;
    return false;
}

PicError ErrorOf(HRESULT hr, const std::wstring& ext) {
    if (hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || hr == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND)) return PicError::NotFound;
    if (hr == HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED) || hr == HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION)) return PicError::Access;
    if (hr == WINCODEC_ERR_COMPONENTNOTFOUND || hr == WINCODEC_ERR_COMPONENTINITIALIZEFAILURE) {
        if (ext == L"heic" || ext == L"heif" || ext == L"hif" || ext == L"avif") return PicError::NoHeif;
        if (ext == L"webp") return PicError::NoWebp;
        if (IsRaw(ext)) return PicError::NoRaw;
        for (auto x : { L"dds", L"jxr", L"wdp" }) if (ext == x) return PicError::NoCodec;
    }
    return PicError::Damaged;   // Windows always has the other decoders, so the content is wrong
}
}

std::shared_ptr<Picture> LoadPicture(const std::wstring& path, int page, const std::wstring& monitorIcc, PicError& err) {
    err = PicError::None;
    std::wstring ext = ExtOf(path);
    auto p = std::make_shared<Picture>();
    p->path = path;
    if (!FileExists(path)) { err = PicError::NotFound; return nullptr; }
    if (ext == L"svg") {
        auto b = ReadAll(path, 64u << 20);
        if (b.empty()) { err = PicError::Damaged; return nullptr; }
        p->svg = true; p->alpha = true; p->format = L"SVG";
        p->svgText.assign((const char*)b.data(), b.size());
        return p;   // measured and parsed by the renderer
    }
    auto f = Factory();
    if (!f) { err = PicError::NoCodec; return nullptr; }
    if (ext == L"jxl") {
        auto b = ReadAll(path, 1u << 30);
        if (b.empty() || !LoadJxl(f.Get(), b, *p, monitorIcc)) { err = PicError::Damaged; return nullptr; }
        return p;
    }
    ComPtr<IWICBitmapDecoder> d;
    HRESULT hr = f->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &d);
    if (FAILED(hr)) { err = ErrorOf(hr, ext); return nullptr; }
    p->format = FormatName(d.Get(), ext);
    UINT count = 0;
    d->GetFrameCount(&count);
    if (!count) { err = PicError::Damaged; return nullptr; }

    bool anim = false;
    if (p->format == L"GIF" && count > 1) anim = LoadGif(f.Get(), d.Get(), count, *p);
    else if (p->format == L"PNG") {
        // Only animated PNGs are read whole: acTL sits near the start.
        HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        char head[4096]; DWORD n = 0;
        if (h != INVALID_HANDLE_VALUE) { if (!ReadFile(h, head, sizeof(head), &n, nullptr)) n = 0; CloseHandle(h); }
        if (std::string_view(head, n).find("acTL") != std::string_view::npos) { auto b = ReadAll(path, 1u << 30); anim = LoadApng(f.Get(), b, *p); if (anim) p->format = L"APNG"; }
    } else if (p->format == L"WebP" && count > 1) { auto b = ReadAll(path, 1u << 30); anim = LoadWebpAnim(f.Get(), b, *p); }
    if (anim) { p->alpha = true; return p; }
    p->frames.clear();

    if (p->format == L"ICO") {   // largest size first
        UINT best = 0, area = 0;
        for (UINT i = 0; i < count; ++i) { ComPtr<IWICBitmapFrameDecode> fr; UINT w = 0, h = 0; if (SUCCEEDED(d->GetFrame(i, &fr)) && SUCCEEDED(fr->GetSize(&w, &h)) && w * h > area) { area = w * h; best = i; } }
        page = (int)best;
    } else if (p->format == L"TIFF") p->pages = (int)count;
    p->page = std::clamp(page, 0, (int)count - 1);
    ComPtr<IWICBitmapFrameDecode> fr;
    if (FAILED(hr = d->GetFrame(p->page, &fr))) { err = ErrorOf(hr, ext); return nullptr; }
    UINT w = 0, h = 0;
    if (FAILED(fr->GetSize(&w, &h)) || !w || !h) { err = PicError::Damaged; return nullptr; }
    ComPtr<IWICMetadataQueryReader> q;
    fr->GetMetadataQueryReader(&q);
    UINT o = 1;
    // The HEIF decoder already applies the rotation stored in the container.
    if (p->format != L"HEIF" && p->format != L"AVIF" && QueryUInt(q.Get(), L"System.Photo.Orientation", o) && o >= 2 && o <= 8) p->orientation = (int)o;
    p->alpha = HasAlpha(f.Get(), fr.Get());
    double k = 1;
    if ((double)w * h > kFullPixels) k = sqrt(kPreviewPixels / ((double)w * h));
    k = std::min({ k, (double)kMaxSide / w, (double)kMaxSide / h });
    auto cc = EmbeddedProfile(f.Get(), fr.Get());
    Src s = Scale(f.Get(), fr, k);
    if (s) s = Manage(f.Get(), s, cc.Get(), monitorIcc, p->colorManaged);
    if (s) s = Orient(f.Get(), s, p->orientation);
    PicFrame fm;
    if (!Copy(f.Get(), s, fm.px, p->w, p->h)) { err = PicError::Damaged; return nullptr; }
    p->frames.push_back(std::move(fm));
    bool swap = p->orientation >= 5;
    p->srcW = swap ? h : w; p->srcH = swap ? w : h;
    if (k >= 1) { p->srcW = p->w; p->srcH = p->h; }
    return p;
}

Pixels LoadRegion(const Picture& p, const D2D1_RECT_U& r, double scale, const std::wstring& monitorIcc) {
    Pixels out;
    auto f = Factory();
    ComPtr<IWICBitmapDecoder> d; ComPtr<IWICBitmapFrameDecode> fr;
    if (!f || FAILED(f->CreateDecoderFromFilename(p.path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &d)) || FAILED(d->GetFrame(p.page, &fr))) return out;
    // Maps the visible rectangle back to the stored (unrotated) pixels.
    UINT W = p.srcW, H = p.srcH;
    auto back = [&](double x, double y, double& sx, double& sy) {
        switch (p.orientation) {
        case 2: sx = W - x; sy = y; break;
        case 3: sx = W - x; sy = H - y; break;
        case 4: sx = x; sy = H - y; break;
        case 5: sx = y; sy = x; break;
        case 6: sx = y; sy = W - x; break;
        case 7: sx = H - y; sy = W - x; break;
        case 8: sx = H - y; sy = x; break;
        default: sx = x; sy = y;
        }
    };
    double x0, y0, x1, y1;
    back(r.left, r.top, x0, y0); back(r.right, r.bottom, x1, y1);
    WICRect c{ (INT)std::min(x0, x1), (INT)std::min(y0, y1), (INT)std::abs(x1 - x0), (INT)std::abs(y1 - y0) };
    ComPtr<IWICBitmapClipper> cl;
    if (c.Width <= 0 || c.Height <= 0 || FAILED(f->CreateBitmapClipper(&cl)) || FAILED(cl->Initialize(fr.Get(), &c))) return out;
    auto cc = EmbeddedProfile(f.Get(), fr.Get());
    bool managed = false;
    Src s = Scale(f.Get(), cl, std::min(1.0, scale));
    if (s) s = Manage(f.Get(), s, cc.Get(), monitorIcc, managed);
    if (s) s = Orient(f.Get(), s, p.orientation);
    if (!Copy(f.Get(), s, out.px, out.w, out.h)) out = {};
    return out;
}

const std::vector<std::wstring>& PictureExts() {
    static const std::vector<std::wstring> v = { L"jpg", L"jpeg", L"jpe", L"jfif", L"png", L"apng", L"bmp", L"dib", L"gif", L"tif", L"tiff", L"webp", L"avif", L"heic",
        L"heif", L"hif", L"jxl", L"jxr", L"wdp", L"ico", L"svg", L"dng", L"cr2", L"cr3", L"nef", L"nrw", L"arw", L"sr2", L"orf", L"rw2", L"raf", L"pef", L"srw" };
    return v;
}
bool IsPictureExt(const std::wstring& e) { return std::find(PictureExts().begin(), PictureExts().end(), e) != PictureExts().end(); }
