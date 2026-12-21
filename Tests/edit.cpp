// Photo editing of Framed Visual: colour, geometry, saving and going back to the original. Usage: EditTests <empty working folder> <a JPEG with EXIF orientation 6>
#include "../FramedVisual/Source/Edit.h"
#include <cstdio>

const AppInfo kApp{ L"EditTests", L"Edit Tests", L"0", 0, 0, 0, 0, 0, 0, false };
static int bad = 0;
static void Is(const char* what, bool ok) { if (!ok) ++bad; printf("%s %s\n", ok ? "ok  " : "FAIL", what); }

static Pixels Ramp(UINT w, UINT h) {   // light grows to the right, colour changes downwards
    Pixels p{ w, h, std::vector<uint8_t>((size_t)w * h * 4) };
    for (UINT y = 0; y < h; ++y) for (UINT x = 0; x < w; ++x) { uint8_t* o = &p.px[((size_t)y * w + x) * 4]; int l = x * 255 / (w - 1); o[2] = (uint8_t)l; o[1] = (uint8_t)(l * (h - y / 2) / h); o[0] = (uint8_t)(l * (h - y) / h); o[3] = 255; }
    return p;
}
static double Mean(const Pixels& p, UINT x0, UINT x1) { double s = 0; for (UINT y = 0; y < p.h; ++y) for (UINT x = x0; x < x1; ++x) for (int c = 0; c < 3; ++c) s += p.px[((size_t)y * p.w + x) * 4 + c]; return s / (3.0 * p.h * (x1 - x0)); }
static double Chroma(const Pixels& p) { double s = 0; for (size_t i = 0; i < p.px.size(); i += 4) s += std::max({ p.px[i], p.px[i + 1], p.px[i + 2] }) - std::min({ p.px[i], p.px[i + 1], p.px[i + 2] }); return s / (p.w * p.h); }
static double Diff(const Pixels& a, const Pixels& b) { if (a.w != b.w || a.h != b.h) return 999; double s = 0; for (size_t i = 0; i < a.px.size(); ++i) s += abs(a.px[i] - b.px[i]); return s / a.px.size(); }

int wmain(int argc, wchar_t** argv) {
    if (argc < 3 || FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 2;
    const std::wstring dir = argv[1], photo = argv[2];
    SetAppDataDir(dir);
    Pixels r = Ramp(400, 240);
    auto with = [&](Adj a, float v) { Edits e; e.v[(int)a] = v; return Develop(r, e); };
    Is("nothing set changes nothing", Develop(r, {}).px == r.px && Reshape(r, {}).px == r.px);
    double all = Mean(r, 0, 400), dark = Mean(r, 20, 120), light = Mean(r, 290, 390);
    Is("exposure and brightness", Mean(with(Adj::Exposure, 1), 0, 400) > all + 20 && Mean(with(Adj::Exposure, -1), 0, 400) < all - 20 && Mean(with(Adj::Brightness, 1), 0, 400) > all + 15);
    auto sh = with(Adj::Shadows, 1), hi = with(Adj::Highlights, -1);
    Is("shadows act on the dark part", Mean(sh, 20, 120) - dark > 4 * fabs(Mean(sh, 290, 390) - light));
    Is("highlights act on the light part", light - Mean(hi, 290, 390) > 4 * fabs(Mean(hi, 20, 120) - dark) && light - Mean(hi, 290, 390) > 8);
    auto co = with(Adj::Contrast, 1), bk = with(Adj::Black, 1);
    Is("contrast and black point", Mean(co, 20, 120) < dark - 5 && Mean(co, 290, 390) > light && Mean(bk, 20, 120) < dark - 10);
    Is("saturation", Chroma(with(Adj::Saturation, -1)) < 1.5 && Chroma(with(Adj::Saturation, 1)) > Chroma(r) * 1.2 && Chroma(with(Adj::Vibrance, 1)) > Chroma(r));
    auto wm = with(Adj::Warmth, 1); double red = 0, blue = 0;
    for (size_t i = 0; i < r.px.size(); i += 4) { red += wm.px[i + 2] - r.px[i + 2]; blue += wm.px[i] - r.px[i]; }
    Is("warmth", red > 0 && blue < 0);
    bool smooth = true;   // a clean ramp must stay clean: no steps back in any adjustment
    for (int a = 0; a < kAdj; ++a) for (float v : { -1.f, 1.f }) {
        if (v < 0 && OneSided((Adj)a)) continue;
        auto d = with((Adj)a, v);
        for (UINT x = 1; x < d.w; ++x) if (d.px[((size_t)4 * d.w + x) * 4 + 1] + 3 < d.px[((size_t)4 * d.w + x - 1) * 4 + 1]) { if (smooth) printf("     adjustment %d at %.0f, column %u\n", a, v, x); smooth = false; }
    }
    Is("light never goes backwards", smooth);
    Edits mono; mono.look = Look::Noir;
    Is("black and white look", Chroma(Develop(r, mono)) < 1.5);
    mono.amount = 0; Is("a look at zero is the original", Develop(r, mono).px == r.px);
    Edits mix; mix.v[0] = 0.3f; mix.v[3] = 0.6f; mix.v[12] = 0.5f; mix.look = Look::Cinema;
    Is("a reduced copy looks like the original", Diff(Reduce(Develop(r, mix), 200), Develop(Reduce(r, 200), mix)) < 1.5);
    Pixels grain = r; unsigned seed = 7; for (size_t i = 0; i < grain.px.size(); ++i) if (i % 4 != 3) grain.px[i] = (uint8_t)std::clamp(grain.px[i] + (int)((seed = seed * 1103515245 + 12345) >> 16 & 15) - 7, 0, 255);
    Edits nr; nr.v[(int)Adj::Noise] = 1; Is("noise reduction", Diff(Develop(grain, nr), r) < 0.6 * Diff(grain, r));
    Pixels dull = r; for (size_t i = 0; i < dull.px.size(); ++i) if (i % 4 != 3) dull.px[i] = (uint8_t)(40 + dull.px[i] / 4);
    Edits au; AutoLevels(dull, au); auto fixed = Develop(dull, au);
    Is("automatic opens a flat picture", Mean(fixed, 300, 400) - Mean(fixed, 0, 100) > 1.3 * (Mean(dull, 300, 400) - Mean(dull, 0, 100)));

    Edits t; t.quarter = 1; auto q = Reshape(r, t);
    bool exact = q.w == 240 && q.h == 400;
    for (UINT y = 0; exact && y < r.h; ++y) for (UINT x = 0; x < r.w; ++x) if (memcmp(&q.px[((size_t)x * 240 + (239 - y)) * 4], &r.px[((size_t)y * 400 + x) * 4], 4)) { exact = false; break; }
    Is("a quarter turn is exact", exact);
    t = {}; t.flip = true; Pixels f1 = Reshape(r, t); Is("mirroring twice is the original", f1.px != r.px && Reshape(f1, t).px == r.px);
    t = {}; t.crop = { 0.25f, 0.5f, 0.5f, 0.25f }; auto cr = Reshape(r, t);
    Is("crop", cr.w == 200 && cr.h == 60 && !memcmp(&cr.px[0], &r.px[(120 * 400 + 100) * 4], 200 * 4));
    bool inside = true;   // whatever the angle and the perspective, the frame is always full
    for (float a : { -45.f, -7.f, 0.f, 20.f, 45.f }) for (float v : { -1.f, 0.f, 1.f }) for (float h : { -1.f, 0.f, 1.f }) for (int k = 0; k < 2; ++k) {
        Edits g; g.angle = a; g.vertical = v; g.horizontal = h; g.quarter = k; double W, H, z;
        FrameSize(g, 400, 240, W, H);
        auto m = SourceToFrame(g, 400, 240, &z).Inverse();
        for (int i = 0; i < 4; ++i) { double x, y; m.Map(i & 1 ? W : 0, i & 2 ? H : 0, x, y); if (x < -0.01 || y < -0.01 || x > 400.01 || y > 240.01 || z > 20) inside = false; }
    }
    Is("no empty corners", inside);
    t = {}; t.angle = 30; double z; SourceToFrame(t, 400, 240, &z); auto le = Reshape(r, t);
    Is("straightening keeps the shape", z > 1.3 && fabs((double)le.w / le.h - 400.0 / 240) < 0.02);

    // Files: orientation applied once, date kept, original recoverable byte for byte.
    std::wstring a = dir + L"\\foto ñ.jpg", copy = dir + L"\\copia.jpg";
    CopyFileW(photo.c_str(), a.c_str(), FALSE);
    PicError err; auto p = LoadPicture(a, 0, L"", err);
    if (!p) { puts("FAIL cannot read the test photo"); return 1; }
    Is("editable", CanEdit(*p) && p->orientation == 6);
    Pixels px{ p->w, p->h, p->frames[0].px };
    Is("saved", SavePicture(px, copy, a, false));
    auto c = LoadPicture(copy, 0, L"", err);
    Is("same picture, upright", c && c->orientation == 1 && c->w == p->w && c->h == p->h && Diff({ c->w, c->h, c->frames[0].px }, px) < 3);
    auto whole = [](const std::wstring& n) { std::string s; if (FILE* h = _wfopen(n.c_str(), L"rb")) { char b[4096]; size_t k; while ((k = fread(b, 1, sizeof b, h)) > 0) s.append(b, k); fclose(h); } return s; };
    std::string before = whole(a);
    Is("original kept before replacing", !Originals::Has(a) && Originals::Keep(a) && SavePicture(px, a, a, false));
    Originals::Replaced(a);
    Is("known as edited", Originals::Has(a) && whole(a) != before);
    Is("a second edit keeps the first version", Originals::Keep(a) && SavePicture(px, a, a, false)); Originals::Replaced(a);
    Is("back to the original, byte for byte", Originals::Restore(a) && whole(a) == before && !Originals::Has(a));
    Is("failure leaves nothing behind", !SavePicture(px, dir + L"\\no existe\\x.jpg", a, false) && !SavePicture({}, copy, a, false) && !FileExists(copy + L".tmp"));
    Pixels glass = r; for (size_t i = 0; i < glass.px.size(); i += 4) for (int k = 0; k < 4; ++k) glass.px[i + k] /= 2;
    std::wstring png = dir + L"\\transparente.png"; Is("transparency", SavePicture(glass, png, a, true));
    c = LoadPicture(png, 0, L"", err); Is("read back", c && c->alpha && Diff({ c->w, c->h, c->frames[0].px }, glass) < 1);
    Is("names", SaveExt(L"a.JPG", false) == L"jpg" && SaveExt(L"a.heic", false) == L"jpg" && SaveExt(L"a.webp", true) == L"png" && SaveExt(L"a.png", false) == L"png");
    puts(bad ? "FAILED" : "all passed");
    return bad != 0;
}
