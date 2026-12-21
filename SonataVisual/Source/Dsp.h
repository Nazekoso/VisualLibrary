#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <vector>

constexpr double kPi = 3.14159265358979323846;

// Windowed-sinc polyphase converter between any two rates; interleaved stereo; output starts exactly at the first input sample.
class Resampler {
public:
    void Init(int in, int out) {
        int g = std::gcd(in, out);
        L_ = out / g; M_ = in / g;
        ph_ = 0; at_ = 0; fed_ = 0; made_ = 0; ended_ = false;
        buf_.clear();
        if (Bypass()) return;
        double down = std::max(1.0, (double)in / out);
        half_ = ((int)std::ceil(32 * down) + 1) / 2 * 2;   // the inner loop takes four at a time
        int taps = half_ * 2;
        double cut = 0.955 / down, beta = 10.0, i0b = I0(beta);
        h_.assign((size_t)L_ * taps, 0.f);
        for (int p = 0; p < L_; ++p) {
            double sum = 0; std::vector<double> t(taps);
            for (int k = 0; k < taps; ++k) {
                double x = k - (half_ - 1) - (double)p / L_, r = x / half_;
                double s = fabs(x) < 1e-9 ? cut : sin(kPi * cut * x) / (kPi * x);
                t[k] = fabs(r) >= 1 ? 0 : s * I0(beta * sqrt(1 - r * r)) / i0b;
                sum += t[k];
            }
            for (int k = 0; k < taps; ++k) h_[(size_t)p * taps + k] = (float)(t[k] / sum);   // unity gain in every phase
        }
        buf_.assign((size_t)(half_ - 1) * 2, 0.f);
    }
    bool Bypass() const { return L_ == M_; }
    void Process(const float* in, int frames, std::vector<float>& out) {
        if (Bypass()) { out.insert(out.end(), in, in + (size_t)frames * 2); return; }
        buf_.insert(buf_.end(), in, in + (size_t)frames * 2);
        fed_ += frames;
        Run(out);
    }
    // End of the stream: gives the samples still held.
    void Finish(std::vector<float>& out) {
        if (Bypass() || ended_) return;
        ended_ = true;
        buf_.insert(buf_.end(), (size_t)half_ * 2, 0.f);
        Run(out);
    }
private:
    static double I0(double x) { double s = 1, t = 1; for (int k = 1; k < 40; ++k) { t *= (x / (2 * k)) * (x / (2 * k)); s += t; } return s; }
    void Run(std::vector<float>& out) {
        int taps = half_ * 2;
        size_t n = buf_.size() / 2;
        while (at_ + taps <= n) {
            if (ended_ && made_ * M_ >= fed_ * L_) break;   // exactly as long as the source
            const float* c = &h_[(size_t)ph_ * taps]; const float* s = &buf_[at_ * 2];
            float l[4]{}, r[4]{};
            for (int k = 0; k < taps; k += 4) for (int j = 0; j < 4; ++j) { l[j] += c[k + j] * s[(k + j) * 2]; r[j] += c[k + j] * s[(k + j) * 2 + 1]; }
            out.push_back(l[0] + l[1] + l[2] + l[3]); out.push_back(r[0] + r[1] + r[2] + r[3]);
            ++made_;
            ph_ += M_; at_ += ph_ / L_; ph_ %= L_;
        }
        size_t drop = std::min(at_, n);
        buf_.erase(buf_.begin(), buf_.begin() + drop * 2);
        at_ -= drop;
    }
    int64_t L_ = 1, M_ = 1, ph_ = 0, fed_ = 0, made_ = 0;
    size_t at_ = 0;
    int half_ = 32;
    bool ended_ = false;
    std::vector<float> h_, buf_;
};

// Ten-band graphic equaliser. The level drops by the highest boost, so it never adds distortion.
class Equalizer {
public:
    static constexpr std::array<double, 10> kFreq{ 31.25, 62.5, 125, 250, 500, 1000, 2000, 4000, 8000, 16000 };
    void Set(int rate, bool on, const std::array<float, 10>& db) {
        on_ = on; pre_ = 1;
        float top = 0;
        for (int i = 0; i < 10; ++i) {
            top = std::max(top, db[i]);
            use_[i] = on && fabsf(db[i]) > 0.05f && kFreq[i] < rate * 0.45;
            double A = pow(10, db[i] / 40.0), w = 2 * kPi * kFreq[i] / rate, al = sin(w) / (2 * 1.1), a0 = 1 + al / A;
            c_[i] = { (1 + al * A) / a0, -2 * cos(w) / a0, (1 - al * A) / a0, -2 * cos(w) / a0, (1 - al / A) / a0 };
        }
        if (on) pre_ = pow(10, -top / 20.0);
    }
    void Reset() { z_ = {}; }
    void Process(float* s, int frames) {
        if (!on_) return;
        for (int c = 0; c < 2; ++c)
            for (int n = 0; n < frames; ++n) {
                double x = s[n * 2 + c] * pre_;
                for (int i = 0; i < 10; ++i) if (use_[i]) {
                    auto& k = c_[i]; auto& z = z_[i * 2 + c];
                    double y = k[0] * x + z[0];
                    z[0] = k[1] * x - k[3] * y + z[1]; z[1] = k[2] * x - k[4] * y;
                    x = y;
                }
                s[n * 2 + c] = (float)x;
            }
    }
private:
    bool on_ = false; double pre_ = 1;
    std::array<bool, 10> use_{};
    std::array<std::array<double, 5>, 10> c_{};
    std::array<std::array<double, 2>, 20> z_{};
};

// Magnitudes 0..1 of `bars` bands (40 Hz to 16 kHz) of the last 2048 mono samples.
inline void Spectrum(const float* mono, int rate, float* bars, int nBars) {
    constexpr int N = 2048;
    static float re[N], im[N];
    for (int i = 0; i < N; ++i) { re[i] = mono[i] * (0.5f - 0.5f * cosf(2 * (float)kPi * i / (N - 1))); im[i] = 0; }
    for (int i = 1, j = 0; i < N; ++i) { int b = N >> 1; for (; j & b; b >>= 1) j ^= b; j ^= b; if (i < j) std::swap(re[i], re[j]); }
    for (int len = 2; len <= N; len <<= 1) {
        float a = -2 * (float)kPi / len, wr = cosf(a), wi = sinf(a);
        for (int i = 0; i < N; i += len) {
            float cr = 1, ci = 0;
            for (int k = 0; k < len / 2; ++k) {
                int p = i + k, q = p + len / 2;
                float tr = re[q] * cr - im[q] * ci, ti = re[q] * ci + im[q] * cr;
                re[q] = re[p] - tr; im[q] = im[p] - ti; re[p] += tr; im[p] += ti;
                float t = cr * wr - ci * wi; ci = cr * wi + ci * wr; cr = t;
            }
        }
    }
    for (int b = 0; b < nBars; ++b) {
        float f0 = 40 * powf(400.f, (float)b / nBars), f1 = 40 * powf(400.f, (float)(b + 1) / nBars), m = 0;
        int k0 = std::max(1, (int)(f0 * N / rate)), k1 = std::min(N / 2 - 1, std::max(k0, (int)(f1 * N / rate)));
        for (int k = k0; k <= k1; ++k) m = std::max(m, re[k] * re[k] + im[k] * im[k]);
        float db = 10 * log10f(m / (N * N / 16.f) + 1e-9f) + 4.5f * b / nBars * 4;
        bars[b] = std::clamp((db + 62) / 58, 0.f, 1.f);
    }
}
