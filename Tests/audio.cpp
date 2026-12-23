// Checks of Sonata's engine without a sound card. AudioTests <folder with tone.* and gap_a/gap_b files>
#include "../SonataVisual/Source/Audio.h"
#include "../SonataVisual/Source/Tags.h"
#include "../SonataVisual/Source/Lyrics.h"
#include <cstdio>
const AppInfo kApp{ L"Tests", L"Tests", L"0", 0, 0, 1, 1, 1, 1, false };
static int bad = 0;
#define CHECK(c, ...) do { bool k_ = (c); printf(k_ ? "ok    " : "FAIL  "); printf(__VA_ARGS__); printf("\n"); if (!k_) ++bad; } while (0)

// Signal to residue ratio of a sine of known frequency (least squares fit), left channel.
static double Snr(const std::vector<float>& s, int rate, double f, size_t from, size_t n) {
    double ss = 0, sc = 0, cc = 0, xs = 0, xc = 0, e = 0, r = 0;
    for (size_t i = 0; i < n; ++i) { double w = 2 * kPi * f * i / rate, a = sin(w), b = cos(w), x = s[(from + i) * 2]; ss += a * a; sc += a * b; cc += b * b; xs += x * a; xc += x * b; e += x * x; }
    double d = ss * cc - sc * sc, A = (xs * cc - xc * sc) / d, B = (xc * ss - xs * sc) / d;
    for (size_t i = 0; i < n; ++i) { double w = 2 * kPi * f * i / rate, x = s[(from + i) * 2] - A * sin(w) - B * cos(w); r += x * x; }
    return 10 * log10(e / (r + 1e-30));
}
static std::vector<float> RenderAll(Mixer& m, int block = 777) { std::vector<float> o, b((size_t)block * 2); for (;;) { int g = m.Render(b.data(), block); o.insert(o.end(), b.begin(), b.begin() + (size_t)g * 2); if (g < block) return o; } }

int wmain(int argc, wchar_t** argv) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    std::wstring dir = argc > 1 ? argv[1] : L"out\\media";
    { // lyrics: tags, several times on a line, offset, word times, plain text
        Lyrics l = ParseLyrics(L"[ar:Someone]\r\n[offset:+500]\r\n[00:10.5][01:00.00]Chorus\r\n[00:02.25]<00:02.25>First <00:03.00>line\r\n");
        CHECK(l.timed && l.lines.size() == 3 && l.lines[0].ms == 1750 && l.lines[0].text == L"First line" && l.lines[1].ms == 10000 && l.lines[2].ms == 59500, "timed lyrics");
        CHECK(l.At(0) == -1 && l.At(1750) == 0 && l.At(60000) == 2, "line being sung");
        Lyrics p = ParseLyrics(L"\n[Chorus]\nWords here\n\n");
        CHECK(!p.timed && p.lines.size() == 2 && p.lines[0].text == L"[Chorus]", "plain lyrics");
    }
    if (GetFileAttributesW((dir + L"\\tone.flac").c_str()) == INVALID_FILE_ATTRIBUTES) { printf("FAIL  test sounds not found: give their folder\n"); return 2; }
    for (auto [in, out] : { std::pair{ 44100, 48000 }, { 48000, 44100 }, { 96000, 44100 }, { 22050, 48000 }, { 44100, 192000 } }) {
        std::vector<float> s((size_t)in * 2), o;
        for (int i = 0; i < in; ++i) s[i * 2] = s[i * 2 + 1] = 0.5f * (float)sin(2 * kPi * 997 * i / in);
        Resampler r; r.Init(in, out);
        for (int i = 0; i < in; i += 1000) r.Process(&s[i * 2], std::min(1000, in - i), o);
        r.Finish(o);
        double q = Snr(o, out, 997, 2000, out / 2);
        CHECK(q > 95 && llabs((int64_t)o.size() / 2 - out) <= 1, "converter %d to %d: SNR %.0f dB, %zu frames", in, out, q, o.size() / 2);
    }
    { // a tone above the new limit must vanish
        std::vector<float> s(96000 * 2), o;
        for (int i = 0; i < 96000; ++i) s[i * 2] = s[i * 2 + 1] = (float)sin(2 * kPi * 30000 * i / 96000);
        Resampler r; r.Init(96000, 44100); r.Process(s.data(), 96000, o);
        double e = 0; for (size_t i = 4000; i < o.size() - 4000; ++i) e += o[i] * o[i];
        double db = 10 * log10(e / (o.size() - 8000) * 2 + 1e-20);
        CHECK(db < -90, "aliasing of 30 kHz at 44.1 kHz: %.0f dB", db);
    }
    { // equaliser: +6 dB at 1 kHz with the automatic reduction stays at 0 dB, and 60 Hz drops 6
        std::array<float, 10> g{}; g[5] = 6;
        for (auto [f, want] : { std::pair{ 1000., 0. }, { 40., -6. } }) {
            Equalizer e; e.Set(48000, true, g);
            std::vector<float> s(48000 * 2); for (int i = 0; i < 48000; ++i) s[i * 2] = s[i * 2 + 1] = (float)sin(2 * kPi * f * i / 48000);
            e.Process(s.data(), 48000);
            double p = 0; for (int i = 24000; i < 48000; ++i) p += s[i * 2] * s[i * 2];
            double db = 10 * log10(p / 24000 * 2);
            CHECK(fabs(db - want) < 0.3, "equaliser at %.0f Hz: %.2f dB", f, db);
        }
    }
    for (auto e : { L"wav", L"flac", L"mp3", L"ogg", L"opus", L"m4a", L"wma", L"aiff" }) {
        std::wstring p = dir + L"\\tone." + e;
        auto d = OpenDecoder(p);
        if (!d) { CHECK(false, "%ls: cannot open", e); continue; }
        std::vector<float> o, b(1000 * 2); int g;
        while ((g = d->Read(b.data(), 1000)) > 0) o.insert(o.end(), b.begin(), b.begin() + (size_t)g * 2);
        double secs = (double)(o.size() / 2) / d->rate, q = Snr(o, d->rate, 440, d->rate / 2, d->rate / 2);
        bool sk = d->Seek(d->rate); std::vector<float> c(d->rate); int n = 0; while (n < d->rate / 4 && (g = d->Read(&c[n * 2], d->rate / 4 - n)) > 0) n += g;
        double diff = 0; for (int i = 0; i < n * 2; ++i) diff = std::max(diff, (double)fabsf(c[i] - o[(size_t)d->rate * 2 + i]));
        CHECK(q > 25 && sk && n == d->rate / 4 && diff < (d->codec == L"WMA" ? 0.1 : 0.05), "%-5ls %ls %d Hz %d ch %d bit, %.3f s (says %.3f), tone %.0f dB, seek error %.4f", e, d->codec.c_str(), d->rate, d->channels, d->bits, secs, (double)d->frames / d->rate, q, diff);
    }
    if (auto d = OpenDecoder(dir + L"\\tone_alac.m4a")) { std::vector<float> o(d->rate * 2); int n = 0, g; while (n < d->rate && (g = d->Read(&o[n * 2], d->rate - n)) > 0) n += g; CHECK(Snr(o, d->rate, 440, 1000, n - 1000) > 60, "ALAC: %ls %d bit", d->codec.c_str(), d->bits); } else CHECK(false, "ALAC: cannot open");
    CHECK(!OpenDecoder(dir + L"\\broken.mkv") && !OpenDecoder(dir + L"\\none.mp3"), "damaged and missing files are refused");
    // Two halves of one tone must join without a seam, converted or not.
    for (int rate : { 44100, 48000 }) for (float fade : { 0.f, 0.5f }) {
        Mixer m; m.SetRate(rate); m.SetCrossfade(fade);
        bool ok = m.Start({ dir + L"\\gap_a.flac", 1, 1 }, 0);
        m.SetNext(PlayItem{ dir + L"\\gap_b.flac", 1, 2 });
        auto o = RenderAll(m);
        size_t n = o.size() / 2;
        double want = (fade ? 3.5 : 4.0) * rate;
        if (fade) CHECK(ok && fabs(n - want) < 3000 && m.marks.size() == 2, "crossfade at %d: %.3f s", rate, (double)n / rate);
        else { double q = Snr(o, rate, 440, rate, rate * 2); CHECK(ok && fabs(n - want) < 3 && q > 72 && m.marks.size() == 2 && llabs(m.marks[1].frame - rate * 2) < 40, "gapless at %d: %.4f s, tone across the join %.0f dB", rate, (double)n / rate, q); }
    }
    { Mixer m; m.Start({ dir + L"\\gap_a.flac", 0.5f, 1 }, 1000); m.SetNext(PlayItem{ dir + L"\\broken.mkv", 1, 9 }); auto o = RenderAll(m); CHECK(fabs(o.size() / 2.0 - 48000) < 3 && m.marks.back().failed, "a damaged next track does not cut the current one"); }
    for (auto e : { L"flac", L"mp3", L"ogg", L"opus", L"m4a", L"wma", L"wav", L"aiff" }) {   // tags are written, and the sound stays intact
        std::wstring f = dir + L"\\tagtest." + e;
        CopyFileW((dir + L"\\tone." + e).c_str(), f.c_str(), FALSE);
        Track a, b; ReadTags(f, a);
        bool w = WriteTags(f, { L"Título ñ", L"Artista", L"Varios", L"Álbum", L"Folk", L"2020", L"7" }), r = ReadTags(f, b);
        CHECK(w && r && b.title == L"Título ñ" && b.artist == L"Artista" && b.albumArtist == L"Varios" && b.album == L"Álbum" && b.genre == L"Folk" && b.year == 2020 && b.no == 7 && b.ms == a.ms && OpenDecoder(f), "tags in %ls", e);
        DeleteFileW(f.c_str());
    }
    printf(bad ? "%d FAILED\n" : "all passed\n", bad);
    return bad;
}
