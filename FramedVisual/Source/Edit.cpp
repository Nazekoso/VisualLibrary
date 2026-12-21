#include "Edit.h"
#include "../../Shared/CommonInfrastructure/Settings.h"
#include <propkey.h>
#include <wincodecsdk.h>
#include <array>

namespace {
constexpr float kR = 0.2126f, kG = 0.7152f, kB = 0.0722f;
float Smooth(float a, float b, float x) { x = Clamp01((x - a) / (b - a)); return x * x * (3 - 2 * x); }
float ToLinear(float v) { return v <= 0.04045f ? v / 12.92f : powf((v + 0.055f) / 1.055f, 2.4f); }
float ToGamma(float v) { return v <= 0.0031308f ? v * 12.92f : 1.055f * powf(v, 1 / 2.4f) - 0.055f; }

// Rows in parallel. `fn(y0, y1)`
template<class F> void Rows(UINT h, F fn) {
    UINT n = std::clamp(std::thread::hardware_concurrency(), 1u, 16u), step = (h + n - 1) / n;
    if (h < 64) { fn(0u, h); return; }
    std::vector<std::thread> t;
    for (UINT y = step; y < h; y += step) t.emplace_back(fn, y, std::min(h, y + step));
    fn(0u, std::min(h, step));
    for (auto& x : t) x.join();
}

struct Table {                                     // function of 0..1 sampled finely
    std::array<float, 1025> t;
    template<class F> explicit Table(F f) { for (int i = 0; i <= 1024; ++i) t[i] = f(i / 1024.f); }
    float operator()(float x) const { x = Clamp01(x) * 1024; int i = std::min((int)x, 1023); return t[i] + (t[i + 1] - t[i]) * (x - i); }
};

// Light of the surroundings of each pixel, without crossing edges: what shadows, highlights and definition look at.
// A self-guided filter on a small copy; its coefficients are applied at full size, so the result does not depend on the size of the picture.
struct Surround {
    UINT w = 0, h = 0;
    std::vector<float> a, b;
    static void Blur(std::vector<float>& v, UINT w, UINT h, int r) {
        std::vector<float> t(v.size());
        auto pass = [r](const float* s, float* d, int n, int step) {
            double sum = 0; int cnt = 0;
            for (int i = 0; i <= std::min(r, n - 1); ++i) { sum += s[i * step]; ++cnt; }
            for (int i = 0; i < n; ++i) {
                d[i * step] = (float)(sum / cnt);
                if (i + r + 1 < n) { sum += s[(i + r + 1) * step]; ++cnt; }
                if (i - r >= 0) { sum -= s[(i - r) * step]; --cnt; }
            }
        };
        for (UINT y = 0; y < h; ++y) pass(&v[y * w], &t[y * w], w, 1);
        for (UINT x = 0; x < w; ++x) pass(&t[x], &v[x], h, w);
    }
    template<class F> Surround(const Pixels& src, F luma) {
        Pixels s = Reduce(src, 360);
        w = s.w; h = s.h;
        size_t n = (size_t)w * h;
        std::vector<float> y(n), yy(n);
        for (size_t i = 0; i < n; ++i) { const uint8_t* p = &s.px[i * 4]; float al = std::max<int>(1, p[3]); y[i] = luma(p[2] / al, p[1] / al, p[0] / al); yy[i] = y[i] * y[i]; }
        int r = std::max(2, (int)(std::max(w, h) / 24));
        Blur(y, w, h, r); Blur(yy, w, h, r);
        a.resize(n); b.resize(n);
        for (size_t i = 0; i < n; ++i) { float var = std::max(0.f, yy[i] - y[i] * y[i]); a[i] = var / (var + 0.012f); b[i] = y[i] * (1 - a[i]); }
        Blur(a, w, h, r); Blur(b, w, h, r);
    }
    float At(float fx, float fy, float luma) const {   // 0..1 across the picture
        float x = std::clamp(fx * w - 0.5f, 0.f, w - 1.f), y = std::clamp(fy * h - 0.5f, 0.f, h - 1.f);
        UINT i = (UINT)x, j = (UINT)y, i1 = std::min(i + 1, w - 1), j1 = std::min(j + 1, h - 1);
        float u = x - i, v = y - j;
        auto mix = [&](const std::vector<float>& t) { return Lerp(Lerp(t[j * w + i], t[j * w + i1], u), Lerp(t[j1 * w + i], t[j1 * w + i1], u), v); };
        return mix(a) * luma + mix(b);
    }
};

struct LookSpec { float sat, contrast, warm, tint, fade, light; float shadow[3], high[3]; bool mono; };   // shadow/high: colour added to each end
const LookSpec kLooks[] = {
    {},
    { 0.32f, 0.16f, 0, 0, 0, 0.02f, {}, {}, false },
    { 0.22f, 0.10f, 0.32f, 0.02f, 0, 0.03f, {}, { 0.02f, 0.01f, -0.01f }, false },
    { 0.16f, 0.12f, -0.32f, 0, 0, 0.01f, { 0, 0.005f, 0.02f }, {}, false },
    { 0.08f, 0.06f, 0.48f, 0.06f, 0.02f, 0.05f, { 0.02f, 0.005f, 0 }, { 0.04f, 0.02f, -0.03f }, false },
    { -0.08f, 0.18f, 0.04f, 0, 0.015f, -0.07f, { -0.015f, 0.015f, 0.035f }, { 0.045f, 0.015f, -0.03f }, false },
    { -0.10f, -0.14f, 0.08f, 0.03f, 0.03f, 0.05f, {}, { 0.015f, 0.008f, 0 }, false },
    { -0.34f, -0.12f, 0.06f, 0, 0.09f, 0.02f, { 0.01f, 0.005f, 0.025f }, { 0.01f, 0.01f, -0.015f }, false },
    { 0, 0.08f, 0, 0, 0, 0.01f, {}, {}, true },
    { 0, -0.06f, 0, 0, 0.035f, 0.07f, { 0.004f, 0.004f, 0.010f }, { 0.012f, 0.008f, 0 }, true },
    { 0, 0.46f, 0, 0, 0, -0.06f, {}, {}, true },
};
static_assert(std::size(kLooks) == (size_t)Look::Count);

float Contrast(float x, float c) {                 // S curve around the middle grey; both ends stay
    if (c < 0) return Lerp(x, 0.5f + (x - 0.5f) * 0.45f, -c);
    float s = x < 0.5f ? 0.5f * powf(2 * x, 1 + 1.3f * c) : 1 - 0.5f * powf(2 - 2 * x, 1 + 1.3f * c);
    return s;
}

// Smooths flat areas and keeps edges: average of the neighbours that look alike.
void Denoise(const Pixels& s, Pixels& d, float k) {
    d = s;
    float range = 6 + 34 * k;
    float w8[256]; for (int i = 0; i < 256; ++i) w8[i] = expf(-(i / range) * (i / range));
    Rows(s.h, [&](UINT y0, UINT y1) {
        for (UINT y = y0; y < y1; ++y) for (UINT x = 0; x < s.w; ++x) {
            const uint8_t* p = &s.px[((size_t)y * s.w + x) * 4];
            float sum[3]{}, tw = 0;
            for (int j = -2; j <= 2; ++j) for (int i = -2; i <= 2; ++i) {
                int X = std::clamp((int)x + i, 0, (int)s.w - 1), Y = std::clamp((int)y + j, 0, (int)s.h - 1);
                const uint8_t* q = &s.px[((size_t)Y * s.w + X) * 4];
                float w = w8[(abs(p[0] - q[0]) + 2 * abs(p[1] - q[1]) + abs(p[2] - q[2])) / 4];
                tw += w; for (int c = 0; c < 3; ++c) sum[c] += w * q[c];
            }
            uint8_t* o = &d.px[((size_t)y * s.w + x) * 4];
            for (int c = 0; c < 3; ++c) o[c] = (uint8_t)std::min<int>(p[3], (int)(Lerp(p[c], sum[c] / tw, std::min(1.f, 2 * k)) + 0.5f));
        }
    });
}

void Sharpen(Pixels& d, float k) {
    Pixels s = d;
    Rows(s.h, [&](UINT y0, UINT y1) {
        const float g[3][3] = { { 1, 2, 1 }, { 2, 4, 2 }, { 1, 2, 1 } };
        for (UINT y = y0; y < y1; ++y) for (UINT x = 0; x < s.w; ++x) {
            float sum = 0, own = 0;
            for (int j = -1; j <= 1; ++j) for (int i = -1; i <= 1; ++i) {
                int X = std::clamp((int)x + i, 0, (int)s.w - 1), Y = std::clamp((int)y + j, 0, (int)s.h - 1);
                const uint8_t* q = &s.px[((size_t)Y * s.w + X) * 4];
                float l = q[2] * kR + q[1] * kG + q[0] * kB;
                sum += g[j + 1][i + 1] * l / 16; if (!i && !j) own = l;
            }
            float add = std::clamp((own - sum) * 2.6f * k, -48.f, 48.f);
            uint8_t* o = &d.px[((size_t)y * s.w + x) * 4];
            for (int c = 0; c < 3; ++c) o[c] = (uint8_t)std::clamp(o[c] + add, 0.f, (float)o[3]);
        }
    });
}
}

Pixels Reduce(const Pixels& s, UINT maxSide) {
    UINT big = std::max(s.w, s.h);
    if (big <= maxSide) return s;
    Pixels d;
    d.w = std::max(1u, (UINT)((uint64_t)s.w * maxSide / big)); d.h = std::max(1u, (UINT)((uint64_t)s.h * maxSide / big));
    d.px.resize((size_t)d.w * d.h * 4);
    Rows(d.h, [&](UINT y0, UINT y1) {
        for (UINT y = y0; y < y1; ++y) {
            UINT a = (UINT)((uint64_t)y * s.h / d.h), b = std::max(a + 1, (UINT)((uint64_t)(y + 1) * s.h / d.h));
            for (UINT x = 0; x < d.w; ++x) {
                UINT l = (UINT)((uint64_t)x * s.w / d.w), r = std::max(l + 1, (UINT)((uint64_t)(x + 1) * s.w / d.w));
                uint32_t sum[4]{}, n = (b - a) * (r - l);
                for (UINT j = a; j < b; ++j) { const uint8_t* p = &s.px[((size_t)j * s.w + l) * 4]; for (UINT i = l; i < r; ++i, p += 4) for (int c = 0; c < 4; ++c) sum[c] += p[c]; }
                for (int c = 0; c < 4; ++c) d.px[((size_t)y * d.w + x) * 4 + c] = (uint8_t)((sum[c] + n / 2) / n);
            }
        }
    });
    return d;
}

Pixels Develop(const Pixels& src, const Edits& e) {
    auto v = [&](Adj a) { return e.v[(int)a]; };
    bool colour = e.look != Look::None && e.amount > 0;
    for (int i = 0; i < kAdj; ++i) if (e.v[i] != 0 && i != (int)Adj::Vignette && i != (int)Adj::Sharpness && i != (int)Adj::Noise) colour = true;
    Pixels d;
    if (v(Adj::Noise) > 0) Denoise(src, d, v(Adj::Noise)); else d = src;
    if (colour) {
        // Exposure and white balance act on light itself, one table per channel. Highlights roll off instead of clipping.
        float gain = powf(2.f, 1.6f * v(Adj::Exposure)), warm = v(Adj::Warmth), tint = v(Adj::Tint);
        float ch[3]{ 1 + 0.34f * warm + 0.10f * tint, 1 + 0.02f * warm - 0.20f * tint, 1 - 0.42f * warm + 0.10f * tint };
        float keep = kR * ch[0] + kG * ch[1] + kB * ch[2];
        auto light = [&](int c) {
            float k = gain * ch[c] / keep;
            return Table([k](float x) {
                if (k == 1) return x;
                float l = ToLinear(x) * k;
                if (k > 1 && l > 0.6f) { float t = (l - 0.6f) / 0.4f, top = (k - 0.6f) / 0.4f; l = 0.6f + 0.4f * t * (1 + t / (top * top)) / (1 + t); }
                return ToGamma(std::min(l, 1.f));
            });
        };
        const Table R = light(0), G = light(1), B = light(2);
        const float br = v(Adj::Brilliance), hi = v(Adj::Highlights), sh = v(Adj::Shadows);
        const Table local([=](float b) {   // new light of the surroundings
            float o = b;
            o += (0.34f * sh + 0.20f * br) * (1 - Smooth(0.0f, 0.62f, b)) * sqrtf(b) * (1 - 0.5f * b);
            o += (0.30f * hi - 0.14f * br) * Smooth(0.42f, 1.0f, b) * (hi > 0 ? 1 - b + 0.25f : 0.8f);
            return Clamp01(o);
        });
        const float co = v(Adj::Contrast) * 0.62f + br * 0.12f, bg = v(Adj::Brightness), bk = v(Adj::Black);
        const Table curve([=](float x) {
            x = powf(x, powf(2.f, -0.75f * bg));                          // brightness moves the middle, not the ends
            x = Contrast(x, co);
            return Clamp01(bk > 0 ? (x - 0.16f * bk) / (1 - 0.16f * bk) : x + (-bk) * 0.14f * (1 - x) * (1 - x));
        });
        const float sat = v(Adj::Saturation), vib = v(Adj::Vibrance), def = 1 + 1.1f * v(Adj::Definition) + 0.22f * br;
        const bool needLocal = br != 0 || hi != 0 || sh != 0 || v(Adj::Definition) != 0;
        std::unique_ptr<Surround> sur;
        if (needLocal) sur = std::make_unique<Surround>(d, [&](float r, float g, float b) { return kR * R(r) + kG * G(g) + kB * B(b); });
        const LookSpec& k = kLooks[(int)e.look];
        const float am = e.look == Look::None ? 0 : e.amount;
        const Table look([&](float x) { return Clamp01(Contrast(powf(x, powf(2.f, -4 * k.light)), k.contrast) * (1 - k.fade) + k.fade); });
        const Pixels& in = d;
        Rows(d.h, [&](UINT y0, UINT y1) {
            for (UINT y = y0; y < y1; ++y) for (UINT x = 0; x < in.w; ++x) {
                uint8_t* p = &d.px[((size_t)y * d.w + x) * 4];
                if (!p[3]) continue;
                float al = p[3], r = R(p[2] / al), g = G(p[1] / al), b = B(p[0] / al);
                float l = kR * r + kG * g + kB * b, n = l;
                if (sur) { float s = Clamp01(sur->At((x + 0.5f) / d.w, (y + 0.5f) / d.h, l)); n = Clamp01(local(s) + (l - s) * def); }
                n = curve(n);
                // The three channels follow the light, so colours keep their hue; very dark ones do not explode.
                float q = std::min(n / std::max(l, 0.004f), 6.f);
                r *= q; g *= q; b *= q;
                float mx = std::max({ r, g, b }), mn = std::min({ r, g, b }), chroma = mx - mn;
                float s = 1 + (sat < 0 ? sat : 0.9f * sat) + vib * (vib < 0 ? 0.7f : 1.0f) * (1 - Clamp01(chroma * 1.6f));
                if (s != 1) { r = n + (r - n) * s; g = n + (g - n) * s; b = n + (b - n) * s; }
                if (am > 0) {
                    float r0 = r, g0 = g, b0 = b;
                    if (k.mono) { float m = Clamp01(0.30f * r + 0.60f * g + 0.10f * b); r = g = b = m; }
                    r *= 1 + 0.22f * k.warm; b *= 1 - 0.28f * k.warm; g *= 1 - 0.14f * k.tint;
                    float o = Clamp01(kR * r + kG * g + kB * b), t = look(o), z = std::min(t / std::max(o, 0.004f), 6.f), ss = 1 + k.sat;
                    r = t + (r * z - t) * ss; g = t + (g * z - t) * ss; b = t + (b * z - t) * ss;
                    float lo = (1 - t) * (1 - t);
                    r += k.shadow[0] * lo + k.high[0] * t; g += k.shadow[1] * lo + k.high[1] * t; b += k.shadow[2] * lo + k.high[2] * t;
                    r = Lerp(r0, r, am); g = Lerp(g0, g, am); b = Lerp(b0, b, am);
                }
                // Colours that do not fit go towards white instead of changing hue.
                mx = std::max({ r, g, b });
                if (mx > 1) { float m = std::min(1.f, kR * r + kG * g + kB * b), f = mx > m ? (1 - m) / (mx - m) : 0; r = m + (r - m) * f; g = m + (g - m) * f; b = m + (b - m) * f; }
                p[2] = (uint8_t)(Clamp01(r) * al + 0.5f); p[1] = (uint8_t)(Clamp01(g) * al + 0.5f); p[0] = (uint8_t)(Clamp01(b) * al + 0.5f);
            }
        });
    }
    if (v(Adj::Sharpness) > 0) Sharpen(d, v(Adj::Sharpness));
    return d;
}

void AutoLevels(const Pixels& src, Edits& e) {
    Pixels s = Reduce(src, 400);
    std::array<double, 256> h{}; double n = 0, chroma = 0;
    for (size_t i = 0; i + 3 < s.px.size(); i += 4) {
        const uint8_t* p = &s.px[i];
        if (p[3] < 128) continue;
        ++h[std::min(255, (int)((p[2] * kR + p[1] * kG + p[0] * kB) * 255 / p[3]))]; ++n;
        chroma += (std::max({ p[0], p[1], p[2] }) - std::min({ p[0], p[1], p[2] })) / 255.0;
    }
    for (int i = 0; i < kAdj; ++i) if (i != (int)Adj::Vignette && i != (int)Adj::Noise) e.v[i] = 0;
    if (!n) return;
    auto at = [&](double f) { double c = 0; for (int i = 0; i < 256; ++i) if ((c += h[i]) >= f * n) return i / 255.f; return 1.f; };
    float lo = at(0.01), mid = at(0.5), top = at(0.99);
    chroma /= n;
    auto set = [&](Adj a, float x, float m) { x = std::clamp(x, -m, m); e.v[(int)a] = fabsf(x) < 0.02f ? 0 : std::round(x * 100) / 100; };
    set(Adj::Exposure, top < 0.93f ? log2f(ToLinear(0.95f) / std::max(ToLinear(top), 0.05f)) / 1.6f * 0.6f : 0, top - lo < 0.5f ? 0.5f : 0.32f);   // room above: use it, more in a flat picture
    set(Adj::Shadows, (0.42f - mid) * 1.3f, 0.5f);
    set(Adj::Highlights, std::min(0.f, (0.56f - mid) * 1.2f) - (top > 0.985f ? 0.12f : 0), 0.5f);
    set(Adj::Black, lo > 0.02f ? lo * 3 : 0, 0.4f);
    set(Adj::Contrast, (0.80f - (top - lo)) * 0.5f, 0.3f);
    set(Adj::Brilliance, 0.15f, 0.2f);
    set(Adj::Vibrance, chroma > 0.02 ? (0.32f - (float)chroma) * 0.8f : 0, 0.25f);   // black and white stays so
}

float VignetteAt(float amount, float dist) { return 0.85f * fabsf(amount) * Smooth(0.25f, 1.08f, dist); }

// ---- Geometry ------------------------------------------------------------

Mat3 Mat3::operator*(const Mat3& b) const {
    Mat3 r;
    for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) { r.m[i][j] = 0; for (int k = 0; k < 3; ++k) r.m[i][j] += m[i][k] * b.m[k][j]; }
    return r;
}
Mat3 Mat3::Inverse() const {
    Mat3 r;
    double d = 0;
    for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) {
        int a = (i + 1) % 3, b = (i + 2) % 3, c = (j + 1) % 3, f = (j + 2) % 3;
        r.m[j][i] = m[a][c] * m[b][f] - m[a][f] * m[b][c];
    }
    for (int j = 0; j < 3; ++j) d += m[0][j] * r.m[j][0];
    for (auto& row : r.m) for (double& x : row) x /= d;
    return r;
}
void Mat3::Map(double x, double y, double& X, double& Y) const {
    double w = x * m[0][2] + y * m[1][2] + m[2][2];
    X = (x * m[0][0] + y * m[1][0] + m[2][0]) / w; Y = (x * m[0][1] + y * m[1][1] + m[2][1]) / w;
}

void FrameSize(const Edits& e, double w, double h, double& W, double& H) { W = e.quarter & 1 ? h : w; H = e.quarter & 1 ? w : h; }

Mat3 SourceToFrame(const Edits& e, double w, double h, double* zoom) {
    double W, H;
    FrameSize(e, w, h, W, H);
    Mat3 toC; toC.m[2][0] = -w / 2; toC.m[2][1] = -h / 2;
    Mat3 flip; if (e.flip) flip.m[0][0] = -1;
    const double cs[]{ 1, 0, -1, 0 }, sn[]{ 0, 1, 0, -1 };
    auto rot = [](double c, double s) { Mat3 r; r.m[0][0] = c; r.m[0][1] = s; r.m[1][0] = -s; r.m[1][1] = c; return r; };
    Mat3 turn = rot(cs[e.quarter & 3], sn[e.quarter & 3]);   // exact, so a plain turn copies pixels untouched
    double a = e.angle * 3.14159265358979 / 180;
    Mat3 lean = e.angle ? rot(cos(a), sin(a)) : Mat3{};
    double R = std::max(W, H) / 2;
    Mat3 persp; persp.m[0][2] = 0.38 * e.horizontal / R; persp.m[1][2] = 0.38 * e.vertical / R;
    Mat3 m = toC * flip * turn * lean * persp, inv = m.Inverse();
    // Smallest enlargement whose four corners fall inside the picture (both are convex, so the corners are enough).
    auto fits = [&](double z) {
        for (int i = 0; i < 4; ++i) {
            double X = (i & 1 ? W : -W) / 2 / z, Y = (i & 2 ? H : -H) / 2 / z, x, y;
            if (X * inv.m[0][2] + Y * inv.m[1][2] + inv.m[2][2] <= 0) return false;
            inv.Map(X, Y, x, y);
            if (x < -1e-6 * w || y < -1e-6 * h || x > w * (1 + 1e-6) || y > h * (1 + 1e-6)) return false;
        }
        return true;
    };
    double z = 1;
    if (!fits(1)) { double lo = 1, hi = 2; while (!fits(hi) && hi < 64) hi *= 2; for (int i = 0; i < 40; ++i) { double c = (lo + hi) / 2; (fits(c) ? hi : lo) = c; } z = hi; }
    if (zoom) *zoom = z;
    Mat3 out; out.m[0][0] = out.m[1][1] = z; out.m[2][0] = W / 2; out.m[2][1] = H / 2;
    return m * out;
}

Pixels Reshape(const Pixels& s, const Edits& e) {
    double W, H, z;
    FrameSize(e, s.w, s.h, W, H);
    Mat3 inv = SourceToFrame(e, s.w, s.h, &z).Inverse();
    // Edges of the crop on whole pixels when nothing is enlarged.
    double x0 = e.crop.x * W, y0 = e.crop.y * H, cw = e.crop.w * W, ch = e.crop.h * H;
    if (z == 1) { double x1 = std::round(x0 + cw), y1 = std::round(y0 + ch); x0 = std::round(x0); y0 = std::round(y0); cw = x1 - x0; ch = y1 - y0; }
    Pixels d;
    d.w = std::max(1u, (UINT)std::lround(cw / z)); d.h = std::max(1u, (UINT)std::lround(ch / z));
    d.px.resize((size_t)d.w * d.h * 4);
    const float vig = e.v[(int)Adj::Vignette];
    Rows(d.h, [&](UINT ya, UINT yb) {
        for (UINT y = ya; y < yb; ++y) for (UINT x = 0; x < d.w; ++x) {
            double X, Y;
            inv.Map(x0 + (x + 0.5) * cw / d.w, y0 + (y + 0.5) * ch / d.h, X, Y);
            X = std::clamp(X - 0.5, 0.0, s.w - 1.0); Y = std::clamp(Y - 0.5, 0.0, s.h - 1.0);
            UINT i = (UINT)X, j = (UINT)Y, i1 = std::min(i + 1, s.w - 1), j1 = std::min(j + 1, s.h - 1);
            float u = (float)(X - i), v = (float)(Y - j);
            if (u < 1e-3f) u = 0; if (u > 0.999f) u = 1; if (v < 1e-3f) v = 0; if (v > 0.999f) v = 1;
            const uint8_t *a = &s.px[((size_t)j * s.w + i) * 4], *b = &s.px[((size_t)j * s.w + i1) * 4], *c = &s.px[((size_t)j1 * s.w + i) * 4], *f = &s.px[((size_t)j1 * s.w + i1) * 4];
            uint8_t* o = &d.px[((size_t)y * d.w + x) * 4];
            float al = 0, to = 0;
            if (vig) { float dx = (x + 0.5f) / d.w * 2 - 1, dy = (y + 0.5f) / d.h * 2 - 1; al = VignetteAt(vig, sqrtf((dx * dx + dy * dy) / 2)); to = vig > 0 ? 0.f : 1.f; }
            for (int k = 3; k >= 0; --k) {
                float q = Lerp(Lerp(a[k], b[k], u), Lerp(c[k], f[k], u), v);
                if (al && k < 3) q = Lerp(q, to * o[3], al);
                o[k] = (uint8_t)(q + 0.5f);
            }
        }
    });
    return d;
}

// ---- Files -----------------------------------------------------------------

bool CanEdit(const Picture& p) { return !p.svg && p.frames.size() == 1 && p.pages <= 1 && !p.Huge(); }

std::wstring SaveExt(const std::wstring& path, bool alpha) {
    std::wstring e = ExtOf(path);
    if (!alpha && (e == L"jpg" || e == L"jpeg" || e == L"jpe" || e == L"jfif")) return e;
    if (e == L"png") return e;
    return alpha || e == L"bmp" || e == L"tif" || e == L"tiff" ? L"png" : L"jpg";
}

bool SavePicture(const Pixels& px, const std::wstring& to, const std::wstring& from, bool alpha) {
    ComPtr<IWICImagingFactory> f; ComPtr<IWICStream> st; ComPtr<IWICBitmapEncoder> en; ComPtr<IWICBitmapFrameEncode> fr; ComPtr<IPropertyBag2> bag;
    if (!px || FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f)))) return false;
    const bool jpeg = ExtOf(to) != L"png";
    const std::wstring tmp = to + L".tmp";
    auto write = [&]() -> HRESULT {
        HRESULT hr;
        if (FAILED(hr = f->CreateStream(&st)) || FAILED(hr = st->InitializeFromFilename(tmp.c_str(), GENERIC_WRITE)) ||
            FAILED(hr = f->CreateEncoder(jpeg ? GUID_ContainerFormatJpeg : GUID_ContainerFormatPng, nullptr, &en)) || FAILED(hr = en->Initialize(st.Get(), WICBitmapEncoderNoCache)) ||
            FAILED(hr = en->CreateNewFrame(&fr, &bag))) return hr;
        if (jpeg) {
            PROPBAG2 o[2]{}; VARIANT v[2]{};
            o[0].pstrName = const_cast<LPOLESTR>(L"ImageQuality"); v[0].vt = VT_R4; v[0].fltVal = 0.95f;
            o[1].pstrName = const_cast<LPOLESTR>(L"JpegYCrCbSubsampling"); v[1].vt = VT_UI1; v[1].bVal = WICJpegYCrCbSubsampling444;
            bag->Write(2, o, v);
        }
        if (FAILED(hr = fr->Initialize(bag.Get())) || FAILED(hr = fr->SetSize(px.w, px.h))) return hr;
        // Metadata is welcome but never a reason to fail.
        ComPtr<IWICBitmapDecoder> dec; ComPtr<IWICBitmapFrameDecode> src;
        if (SUCCEEDED(f->CreateDecoderFromFilename(from.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) && SUCCEEDED(dec->GetFrame(0, &src))) {
            double dx = 0, dy = 0; if (SUCCEEDED(src->GetResolution(&dx, &dy)) && dx > 0 && dy > 0) fr->SetResolution(dx, dy);
            GUID kind{}; dec->GetContainerFormat(&kind);
            ComPtr<IWICMetadataBlockReader> br; ComPtr<IWICMetadataBlockWriter> bw; ComPtr<IWICMetadataQueryReader> qr; ComPtr<IWICMetadataQueryWriter> qw;
            bool same = jpeg && kind == GUID_ContainerFormatJpeg && SUCCEEDED(src.As(&br)) && SUCCEEDED(fr.As(&bw)) && SUCCEEDED(bw->InitializeFromBlockReader(br.Get()));
            if (SUCCEEDED(fr->GetMetadataQueryWriter(&qw))) {
                if (!same && SUCCEEDED(src->GetMetadataQueryReader(&qr)))
                    for (auto q : { L"System.Photo.DateTaken", L"System.Photo.CameraManufacturer", L"System.Photo.CameraModel", L"System.Photo.ExposureTime", L"System.Photo.FNumber", L"System.Photo.ISOSpeed",
                                    L"System.Photo.FocalLength", L"System.Author", L"System.Title", L"System.Comment", L"System.GPS.Latitude", L"System.GPS.LatitudeRef", L"System.GPS.Longitude", L"System.GPS.LongitudeRef" }) {
                        PROPVARIANT pv; PropVariantInit(&pv);
                        if (SUCCEEDED(qr->GetMetadataByName(q, &pv)) && pv.vt != VT_EMPTY) qw->SetMetadataByName(q, &pv);
                        PropVariantClear(&pv);
                    }
                // The pixels are already upright, and the preview the camera stored shows the old picture.
                PROPVARIANT one; PropVariantInit(&one); one.vt = VT_UI2; one.uiVal = 1;
                if (jpeg) { if (same) { qw->SetMetadataByName(L"/app1/ifd/{ushort=274}", &one); qw->RemoveMetadataByName(L"/app1/thumb"); } }
            }
        }
        ComPtr<IWICColorContext> cc;
        if (jpeg && /* the PNG encoder refuses it; without one it means sRGB */ SUCCEEDED(f->CreateColorContext(&cc)) && SUCCEEDED(cc->InitializeFromExifColorSpace(1))) { IWICColorContext* one[]{ cc.Get() }; fr->SetColorContexts(1, one); }
        const bool keepA = !jpeg && alpha;
        WICPixelFormatGUID want = keepA ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat24bppBGR, got = want;
        if (FAILED(hr = fr->SetPixelFormat(&got))) return hr;
        if (got != want) return E_FAIL;
        const UINT bpp = keepA ? 4 : 3, stride = (px.w * bpp + 3) & ~3u;
        std::vector<BYTE> rows((size_t)stride * 64);
        for (UINT y = 0; y < px.h; y += 64) {
            UINT n = std::min(64u, px.h - y);
            for (UINT j = 0; j < n; ++j) {
                const uint8_t* s = &px.px[(size_t)(y + j) * px.w * 4]; BYTE* o = &rows[(size_t)j * stride];
                for (UINT x = 0; x < px.w; ++x, s += 4, o += bpp) {
                    for (int c = 0; c < 3; ++c) o[c] = !keepA ? (BYTE)std::min(255, s[c] + 255 - s[3]) : s[3] ? (BYTE)std::min(255, (s[c] * 255 + s[3] / 2) / s[3]) : 0;   // on white where there is no transparency
                    if (keepA) o[3] = s[3];
                }
            }
            if (FAILED(hr = fr->WritePixels(n, stride, stride * n, rows.data()))) return hr;
        }
        if (FAILED(hr = fr->Commit())) return hr;
        return en->Commit();
    };
    HRESULT hr = write();
    bag.Reset(); fr.Reset(); en.Reset(); st.Reset();
    if (SUCCEEDED(hr) && MoveFileExW(tmp.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    DeleteFileW(tmp.c_str());
    return false;
}

namespace Originals {
    struct Row { std::wstring path, file, mark; };   // mark: size and date of the edited file
    static std::wstring Dir() { std::wstring d = AppDataDir() + L"\\originals"; CreateDirectoryW(d.c_str(), nullptr); return d; }
    static std::wstring Mark(const std::wstring& p) {
        WIN32_FILE_ATTRIBUTE_DATA a{};
        if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &a)) return {};
        return std::to_wstring(((uint64_t)a.nFileSizeHigh << 32) | a.nFileSizeLow) + L"-" + std::to_wstring(((uint64_t)a.ftLastWriteTime.dwHighDateTime << 32) | a.ftLastWriteTime.dwLowDateTime);
    }
    static std::vector<Row> Read() {
        std::vector<Row> v;
        std::wstring t = Settings::ReadText(Dir() + L"\\list.txt");
        for (size_t p = 0; p < t.size();) {
            size_t e = std::min(t.find(L'\n', p), t.size()), a = t.find(L'\t', p), b = a == std::wstring::npos ? a : t.find(L'\t', a + 1);
            if (b < e) v.push_back({ t.substr(p, a - p), t.substr(a + 1, b - a - 1), t.substr(b + 1, e - b - 1) });
            p = e + 1;
        }
        return v;
    }
    static bool Write(const std::vector<Row>& v) { std::wstring t; for (auto& r : v) t += r.path + L"\t" + r.file + L"\t" + r.mark + L"\n"; return Settings::WriteTextAtomic(Dir() + L"\\list.txt", t); }
    static Row* Find(std::vector<Row>& v, const std::wstring& p) { for (auto& r : v) if (_wcsicmp(r.path.c_str(), p.c_str()) == 0) return &r; return nullptr; }

    bool Has(const std::wstring& path) { auto v = Read(); auto* r = Find(v, path); return r && !r->mark.empty() && r->mark == Mark(path) && FileExists(Dir() + L"\\" + r->file); }
    bool Keep(const std::wstring& path) {
        if (Has(path)) return true;                  // the first version is already safe
        auto v = Read();
        SYSTEMTIME t; GetSystemTime(&t);
        wchar_t b[64]; swprintf_s(b, L"%04d%02d%02d-%02d%02d%02d-%03d.", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
        std::wstring file = b + ExtOf(path);
        if (!CopyFileW(path.c_str(), (Dir() + L"\\" + file).c_str(), TRUE)) return false;
        // The file was changed by another program since: that version is the original now. The older copy stays on disk, unlisted.
        if (auto* r = Find(v, path)) *r = { path, file, L"" }; else v.push_back({ path, file, L"" });
        return Write(v);
    }
    void Replaced(const std::wstring& path) { auto v = Read(); if (auto* r = Find(v, path)) { r->mark = Mark(path); Write(v); } }
    bool Restore(const std::wstring& path) {
        if (!Has(path)) return false;
        auto v = Read(); auto* r = Find(v, path);
        std::wstring kept = Dir() + L"\\" + r->file, tmp = path + L".tmp";
        if (!CopyFileW(kept.c_str(), tmp.c_str(), FALSE) || !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) { DeleteFileW(tmp.c_str()); return false; }
        v.erase(v.begin() + (r - v.data()));
        if (Write(v)) DeleteFileW(kept.c_str());
        return true;
    }
}
