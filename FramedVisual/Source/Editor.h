#pragma once
// Editing screen: the picture above; below it the tools, a dial for the chosen one and three sections (adjust, looks, crop).
#include "Edit.h"
#include "../../Shared/DesignSystem/Widgets.h"

struct Editor {
    bool on = false;
    std::function<void(const std::wstring& path, bool copy)> done;   // saved (or taken back to the original)

    void Start(const std::wstring& p, const Edits& from) {
        Close();
        on = true; path = p; e = from; hist = { Edits{} }; pos = 0; tab = 0;
        if (!(e == Edits{})) { hist.push_back(e); pos = 1; }
        hasOriginal = Originals::Has(p);
        int id = session;
        work.Run([this, p, id] {
            PicError err = PicError::None;
            auto full_ = std::make_shared<Pixels>(), small_ = std::make_shared<Pixels>();
            auto thumbs_ = std::make_shared<std::vector<Pixels>>();
            bool al = false;
            try {
                auto pic = LoadPicture(p, 0, L"", err);
                if (pic && CanEdit(*pic)) {
                    al = pic->alpha; full_->w = pic->w; full_->h = pic->h; full_->px = std::move(pic->frames[0].px);
                    *small_ = Reduce(*full_, kPreview);
                    Pixels t = Reduce(*small_, 168);
                    for (int i = 0; i < (int)Look::Count; ++i) { Edits k; k.look = (Look)i; thumbs_->push_back(Develop(t, k)); }
                }
            } catch (std::bad_alloc const&) { full_->w = 0; }
            Host::Post([this, id, full_, small_, thumbs_, al] {
                if (id != session) return;
                if (!*full_ || !*small_) { on = false; ++session; shell.Toast(T("edit.failed"), Glyph::Warning); return; }
                full = full_; proxy = small_; looks = thumbs_; alpha = al; shown = *small_; shownFor = {}; gen = -1;
                shell.needFrame = true;
            });
        });
        shell.needFrame = true;
    }
    bool Changed() const { return on && !(e == Edits{}); }
    bool Saving() const { return saving; }
    void Close() { ++session; on = saving = false; full.reset(); proxy.reset(); looks.reset(); shown = {}; bmp.Reset(); orig.Reset(); lookBmp.clear(); ratio = 0; grab = 0; gen = -1; }
    void Stop() { work.Stop(); }
    void Cancel() {
        if (saving) return;
        if (!Changed()) { Close(); shell.needFrame = true; return; }
        shell.Confirm(T("edit.discard"), T("edit.discard.d"), T("edit.discard.ok"), true, [this] { Close(); });
    }

    void Key(UINT k, bool ctrl, bool shift) {
        if (ctrl && k == 'Z') Step(shift ? 1 : -1);
        else if (ctrl && k == 'Y') Step(1);
        else if (ctrl && k == 'S') { if (Changed()) Save(true); }
        else if (k == VK_ESCAPE) Cancel();
        shell.needFrame = true;
    }

    void Draw(const RectF& w) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        shell.forceDark = true; shell.cursorHidden = false; shell.toastBottom = kPanel + 14;
        g.FillRect(w, Rgba(0x0E0F11));
        DrawTop(w);
        if (!on) return;
        if (!proxy) { ui.Spinner(w.w / 2, w.h / 2, 18, ui.pal.accentText); ui.KeepAnimating(); return; }
        if (gen != g.Generation()) { gen = g.Generation(); bmp.Reset(); orig.Reset(); lookBmp.clear(); }
        if (!bmp) bmp = g.CreateBitmapBGRA(shown.w, shown.h, shown.px.data(), shown.w * 4);
        if (!orig) orig = g.CreateBitmapBGRA(proxy->w, proxy->h, proxy->px.data(), proxy->w * 4);
        if (!bmp || !orig) return;

        RectF st{ 24, kCap + 16, w.w - 48, w.h - kCap - kPanel - 28 };
        DrawPicture(st);
        g.FillRect({ 0, w.h - kPanel, w.w, kPanel }, Rgba(0x17181B));
        g.FillRect({ 0, w.h - kPanel, w.w, 1 }, ui.pal.stroke);
        float y = w.h - kPanel + 8;
        if (tab == 0) DrawAdjust(w, y); else if (tab == 1) DrawLooks(w, y); else DrawCropTools(w, y);
        const std::vector<std::wstring> names{ T("edit.adjust"), T("edit.looks"), T("edit.crop") };
        float tw = std::min(390.f, w.w - 40);
        ui.Segmented(MakeId("ed-tab"), { (w.w - tw) / 2, w.h - 46, tw, 34 }, names, tab);
        Refresh();
        // One step of the history per gesture: written when the hand leaves the control.
        if (!(e == hist[pos])) {
            if (!(e == last)) { last = e; changedAt = ui.time; }
            if (!ui.mouseDown && ui.time - changedAt > 0.35) Commit(); else shell.WakeIn(0.36);
        }
    }

private:
    static constexpr float kPanel = 190;
    static constexpr UINT kPreview = 1600;
    std::wstring path;
    bool alpha = false, hasOriginal = false, saving = false, busy = false;
    int session = 0, tab = 0, tool = (int)Adj::Exposure, shape = 0, gen = -1;
    std::shared_ptr<Pixels> full, proxy;               // proxy: what is edited on screen
    std::shared_ptr<std::vector<Pixels>> looks;
    Pixels shown; Edits shownFor;                      // last colours developed
    ComPtr<ID2D1Bitmap> bmp, orig;
    std::vector<ComPtr<ID2D1Bitmap>> lookBmp;
    Edits e, last; double changedAt = 0;
    std::vector<Edits> hist; size_t pos = 0;
    float ratio = 0, rowX = 0;                         // ratio: width / height of the crop, 0 = free
    int grab = 0; float gx = 0, gy = 0; RectF from{};  // crop being dragged: 1 left, 2 top, 4 right, 8 bottom, 16 whole
    Workers work{ 1 };

    void Commit() { hist.resize(pos + 1); hist.push_back(e); ++pos; }
    void Step(int d) {
        if (!proxy || saving) return;
        if (!(e == hist[pos])) Commit();
        if (d < 0 && pos) e = hist[--pos];
        else if (d > 0 && pos + 1 < hist.size()) e = hist[++pos];
        last = e; ratio = 0;
        shell.needFrame = true;
    }
    // One picture is developed at a time; when it is ready, the newest state is the next one.
    void Refresh() {
        if (busy || saving || e.SameColour(shownFor)) return;
        busy = true;
        int id = session;
        work.Run([this, id, s = proxy, want = e] {
            auto p = std::make_shared<Pixels>(Develop(*s, want));
            Host::Post([this, id, p, want] {
                busy = false;
                if (id != session) return;
                shown = std::move(*p); shownFor = want;
                if (bmp) bmp->CopyFromMemory(nullptr, shown.px.data(), shown.w * 4);
                shell.needFrame = true;
            });
        });
    }

    void Save(bool copy) {
        if (saving || !full) return;
        saving = true;
        std::wstring ext = SaveExt(path, alpha), to = path;
        if (copy) {
            std::wstring stem = path.substr(0, path.find_last_of(L"\\/") + 1) + StemOf(path) + L" (" + T("edit.suffix") + L")";
            to = stem + L"." + ext;
            for (int i = 2; FileExists(to); ++i) to = stem + L" " + std::to_wstring(i) + L"." + ext;
        }
        int id = session;
        work.Run([this, id, f = full, want = e, from_ = path, to, copy, al = alpha] {
            bool ok = false;
            try {
                Pixels p = Reshape(Develop(*f, want), want);
                ok = (copy || Originals::Keep(from_)) && SavePicture(p, to, from_, al);
                if (ok && !copy) Originals::Replaced(to);
            } catch (std::bad_alloc const&) {}
            Host::Post([this, id, ok, to, copy] {
                if (id != session) return;
                saving = false; shell.needFrame = true;
                if (!ok) { shell.Toast(T("edit.save.failed"), Glyph::Warning); return; }
                Close();
                shell.Toast(copy ? TF("edit.saved.copy", { FileNameOf(to) }) : T("edit.saved"), Glyph::Save);
                if (done) done(to, copy);
            });
        });
    }

    void DrawTop(const RectF& w) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        const D2D1_COLOR_F fg = ui.pal.text;
        std::wstring cancel = T("edit.cancel"), save = T("edit.save");
        float cw = g.MeasureText(cancel, 13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD) + 30, sw = g.MeasureText(save, 13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD) + 36;
        RectF c{ 12, 4, cw, 32 }, u{ c.r() + 12, 4, 34, 32 }, r{ u.r() + 2, 4, 34, 32 }, o{ r.r() + 2, 4, 34, 32 }, s{ w.w - 150 - sw, 4, sw, 32 };
        for (auto& q : { c, u, r, o, s }) shell.CaptionHole(q);
        bool ready = proxy && !saving;
        if (ui.Button(MakeId("ed-cancel"), c, cancel, BtnStyle::Subtle, !saving)) { Cancel(); return; }
        if (ui.IconButton(MakeId("ed-undo"), u, Glyph::Undo, fg, ready && (pos > 0 || !(e == hist[pos])), T("edit.undo") + L"  (Ctrl+Z)", 14)) Step(-1);
        if (ui.IconButton(MakeId("ed-redo"), r, Glyph::Redo, fg, ready && pos + 1 < hist.size(), T("edit.redo") + L"  (Ctrl+Y)", 14)) Step(1);
        if (ui.IconButton(MakeId("ed-more"), o, Glyph::More, fg, ready, T("edit.more"), 14))
            shell.Menu(o.x, o.b() + 4, { { T("edit.reset"), L"", Glyph::Clear, [this] { e = {}; ratio = 0; }, false, Changed() },
                { T("edit.revert"), L"", Glyph::History, [this] { Revert(); }, false, hasOriginal } }, 240);
        if (saving) { ui.Spinner(s.x - 22, 20, 9, ui.pal.accentText, 2); ui.KeepAnimating(); }
        if (ui.Button(MakeId("ed-save"), s, save, BtnStyle::Primary, ready && Changed())) {
            bool same = SaveExt(path, alpha) == ExtOf(path);
            if (!same) Save(true);
            else shell.Menu(s.r() - 270, s.b() + 6, { { T("edit.save.copy"), L"Ctrl+S", Glyph::Copy, [this] { Save(true); } }, { T("edit.save.over"), L"", Glyph::Save, [this] { AskReplace(); } } }, 270);
        }
        float x = o.r() + 16;
        g.Text(FileNameOf(path), { x, 0, s.x - x - 50, kCap }, 13, ui.pal.textFaint);
    }
    void AskReplace() { shell.Confirm(T("edit.over.t"), T("edit.over.d"), T("edit.save.over"), false, [this] { Save(false); }); }
    void Revert() {
        shell.Confirm(T("edit.revert.t"), T("edit.revert.d"), T("edit.revert"), true, [this] {
            if (!Originals::Restore(path)) { shell.Toast(T("edit.save.failed"), Glyph::Warning); return; }
            std::wstring p = path; Close();
            shell.Toast(T("edit.reverted"), Glyph::History);
            if (done) done(p, false);
        });
    }

    // ---- Picture ----

    void Paint(ID2D1Bitmap* b, const Mat3& m) {
        D2D1_MATRIX_4X4_F p = D2D1::Matrix4x4F();
        p._11 = (float)m.m[0][0]; p._12 = (float)m.m[0][1]; p._14 = (float)m.m[0][2];
        p._21 = (float)m.m[1][0]; p._22 = (float)m.m[1][1]; p._24 = (float)m.m[1][2];
        p._41 = (float)m.m[2][0]; p._42 = (float)m.m[2][1]; p._44 = (float)m.m[2][2];
        D2D1_RECT_F r{ 0, 0, (float)proxy->w, (float)proxy->h };
        shell.gfx.dc()->DrawBitmap(b, &r, 1, D2D1_INTERPOLATION_MODE_MULTI_SAMPLE_LINEAR, nullptr, &p);
    }

    void DrawPicture(const RectF& st) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        double W, H;
        FrameSize(e, proxy->w, proxy->h, W, H);
        bool cropping = tab == 2;
        RectF c = cropping ? RectF{ 0, 0, 1, 1 } : e.crop;
        // The view glides between the whole picture and the part that is kept.
        float k = (float)std::min((st.w - (cropping ? 30 : 0)) / (c.w * W), (st.h - (cropping ? 30 : 0)) / (c.h * H));
        float cx = ui.Anim(MakeId("ed-cx", session), c.x + c.w / 2, 16.f), cy = ui.Anim(MakeId("ed-cy", session), c.y + c.h / 2, 16.f);
        k = ui.Anim(MakeId("ed-k", session * 2 + (e.quarter & 1)), k, 16.f);
        RectF frame{ (float)(st.x + st.w / 2 - cx * W * k), (float)(st.y + st.h / 2 - cy * H * k), (float)(W * k), (float)(H * k) };
        RectF kept{ frame.x + e.crop.x * frame.w, frame.y + e.crop.y * frame.h, e.crop.w * frame.w, e.crop.h * frame.h };
        Mat3 view; view.m[0][0] = view.m[1][1] = k; view.m[2][0] = frame.x; view.m[2][1] = frame.y;
        bool compare = !cropping && ui.mouseDown && pressedOn && ui.Hover(st);
        if (ui.pressed) pressedOn = kept.contains(ui.mx, ui.my) && ui.Hover(st) && !shell.MenuOpen() && !shell.DialogOpen();
        g.PushClip(cropping ? RectF{ 0, kCap, st.w + 48, st.h + 28 } : kept);
        Paint(compare ? orig.Get() : bmp.Get(), SourceToFrame(e, proxy->w, proxy->h) * view);
        float vig = e.v[(int)Adj::Vignette];
        if (vig && !cropping && !compare) Vignette(kept, vig);
        g.PopClip();
        ui.AccAdd(MakeId("ed-picture"), AccRole::Text, TF("acc.picture", { FileNameOf(path) }), kept);
        if (compare) { std::wstring t = T("edit.original"); float tw = g.MeasureText(t, 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD) + 24; RectF p{ st.x + (st.w - tw) / 2, kept.y + 12, tw, 28 }; g.FillRound(p, 14, Rgba(0x000000, 0.65f)); g.Text(t, p, 12.5f, Rgba(0xFFFFFF), DWRITE_FONT_WEIGHT_SEMI_BOLD, Align::Center); }
        if (cropping) DrawCrop(st, frame, kept);
        else if (ui.Hover(kept) && !ui.mouseDown) ui.ShowTip(MakeId("ed-hold"), { kept.x, kept.y, kept.w, 20 }, T("edit.hold"));
    }
    bool pressedOn = false;

    void Vignette(const RectF& r, float v) {   // the same curve that is written to the file
        D2D1_GRADIENT_STOP s[16];
        float c = v > 0 ? 0.f : 1.f;
        for (int i = 0; i < 16; ++i) s[i] = { i / 15.f, { c, c, c, VignetteAt(v, i / 15.f) } };
        ComPtr<ID2D1GradientStopCollection> gs; ComPtr<ID2D1RadialGradientBrush> b;
        auto* dc = shell.gfx.dc();
        const float q = 1.41421356f;
        if (FAILED(static_cast<ID2D1RenderTarget*>(dc)->CreateGradientStopCollection(s, 16, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, &gs)) ||
            FAILED(dc->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties({ r.x + r.w / 2, r.y + r.h / 2 }, { 0, 0 }, r.w / 2 * q, r.h / 2 * q), gs.Get(), &b))) return;
        dc->FillRectangle(r.d2d(), b.Get());
    }

    void DrawCrop(const RectF& st, const RectF& f, const RectF& c) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        const D2D1_COLOR_F dim = Rgba(0x0E0F11, grab ? 0.55f : 0.78f), line = Rgba(0xFFFFFF);
        const float L = 0, R = st.w + 48, Tp = kCap, B = st.b() + 12;
        g.FillRect({ L, Tp, R, std::max(0.f, c.y - Tp) }, dim); g.FillRect({ L, c.b(), R, std::max(0.f, B - c.b()) }, dim);
        g.FillRect({ L, c.y, c.x, c.h }, dim); g.FillRect({ c.r(), c.y, R - c.r(), c.h }, dim);
        float a = ui.Anim(MakeId("ed-grid"), grab || ui.Dragging(MakeId("ed-dial")) ? 0.55f : 0.18f, 12.f);
        for (int i = 1; i < 3; ++i) { g.Line(c.x + c.w * i / 3, c.y, c.x + c.w * i / 3, c.b(), Rgba(0xFFFFFF, a)); g.Line(c.x, c.y + c.h * i / 3, c.r(), c.y + c.h * i / 3, Rgba(0xFFFFFF, a)); }
        g.StrokeRound(c, 0, Rgba(0xFFFFFF, 0.8f), 1);
        const float n = std::min({ 24.f, c.w / 3, c.h / 3 });
        for (int i = 0; i < 4; ++i) {
            float x = i & 1 ? c.r() : c.x, y = i & 2 ? c.b() : c.y, sx = i & 1 ? -1.f : 1.f, sy = i & 2 ? -1.f : 1.f;
            g.Line(x - 1.5f * sx, y, x + n * sx, y, line, 4); g.Line(x, y - 1.5f * sy, x, y + n * sy, line, 4);
        }
        g.Line(c.x + c.w / 2 - 11, c.y, c.x + c.w / 2 + 11, c.y, line, 4); g.Line(c.x + c.w / 2 - 11, c.b(), c.x + c.w / 2 + 11, c.b(), line, 4);
        g.Line(c.x, c.y + c.h / 2 - 11, c.x, c.y + c.h / 2 + 11, line, 4); g.Line(c.r(), c.y + c.h / 2 - 11, c.r(), c.y + c.h / 2 + 11, line, 4);

        const float z = 16;
        int over = 0;
        if (ui.Hover({ c.x - z, c.y - z, c.w + 2 * z, c.h + 2 * z })) {
            if (ui.mx < c.x + z) over |= 1; else if (ui.mx > c.r() - z) over |= 4;
            if (ui.my < c.y + z) over |= 2; else if (ui.my > c.b() - z) over |= 8;
            if (!over) over = 16;
            ui.wantHand = true;
        }
        if (over && ui.pressed && !saving) { grab = over; gx = ui.mx; gy = ui.my; from = e.crop; }
        if (!ui.mouseDown) grab = 0;
        if (!grab) return;
        float dx = (ui.mx - gx) / f.w, dy = (ui.my - gy) / f.h;
        RectF q = from;
        if (grab == 16) { q.x = std::clamp(q.x + dx, 0.f, 1 - q.w); q.y = std::clamp(q.y + dy, 0.f, 1 - q.h); e.crop = q; return; }
        const float mw = std::min(1.f, 40 / f.w), mh = std::min(1.f, 40 / f.h);
        float x0 = q.x, y0 = q.y, x1 = q.r(), y1 = q.b();
        if (grab & 1) x0 = std::clamp(x0 + dx, 0.f, x1 - mw);
        if (grab & 4) x1 = std::clamp(x1 + dx, x0 + mw, 1.f);
        if (grab & 2) y0 = std::clamp(y0 + dy, 0.f, y1 - mh);
        if (grab & 8) y1 = std::clamp(y1 + dy, y0 + mh, 1.f);
        if (ratio > 0) {   // the other side follows; what is not being dragged stays in place
            float rn = ratio * f.h / f.w, w = x1 - x0, h = y1 - y0;   // ratio in fractions of the frame
            if (grab & 5) h = w / rn; else w = h * rn;
            float ax = grab & 1 ? from.r() : grab & 4 ? from.x : from.x + from.w / 2, ay = grab & 2 ? from.b() : grab & 8 ? from.y : from.y + from.h / 2;
            float maxW = grab & 1 ? ax : grab & 4 ? 1 - ax : 2 * std::min(ax, 1 - ax), maxH = grab & 2 ? ay : grab & 8 ? 1 - ay : 2 * std::min(ay, 1 - ay);
            float s = std::min({ 1.f, maxW / w, maxH / h }); w *= s; h *= s;
            x0 = grab & 1 ? ax - w : grab & 4 ? ax : ax - w / 2; y0 = grab & 2 ? ay - h : grab & 8 ? ay : ay - h / 2; x1 = x0 + w; y1 = y0 + h;
        }
        e.crop = { x0, y0, x1 - x0, y1 - y0 };
    }

    // ---- Tools ----

    // Round tool: its ring shows how much of it is applied. `sym` is an icon, or a letter-like sign when there is no icon for it.
    bool Tool(const RectF& r, const char* name, wchar_t sym, float v, float shownValue, bool sel) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        Id id = MakeId(name, 61);
        float h = 0;
        std::wstring label = T(name);
        bool hit = ui.Area(id, r, label, &h, nullptr, nullptr, AccRole::Tab);
        ui.acc.back().selected = sel;
        if (ui.Hover(r)) ui.wantHand = true;
        float cx = r.x + r.w / 2, cy = r.y + 24, a = ui.Anim(id + 5, sel ? 1.f : 0.f, 16.f);
        g.FillEllipse(cx, cy, 20, 20, Rgba(0xFFFFFF, 0.05f + 0.05f * std::max(h, a)));
        g.StrokeEllipse(cx, cy, 20, 20, Rgba(0xFFFFFF, 0.10f + 0.16f * a), 1.5f);
        if (v) g.Arc(cx, cy, 20, -90, 359.9f * std::clamp(v, -1.f, 1.f), ui.pal.accent, 2.5f);
        D2D1_COLOR_F fg = LerpColor(ui.pal.textDim, Rgba(0xFFFFFF), std::max(a, h));
        if (v && sel) g.Text(std::to_wstring((int)std::lround(shownValue)), { cx - 20, cy - 20, 40, 40 }, 13, ui.pal.accentText, DWRITE_FONT_WEIGHT_SEMI_BOLD, Align::Center);
        else if (sym >= 0xE000) g.Icon(sym, { cx - 20, cy - 20, 40, 40 }, 16, fg);
        else g.Text(std::wstring(1, sym), { cx - 20, cy - 21, 40, 40 }, 18, fg, DWRITE_FONT_WEIGHT_NORMAL, Align::Center);
        g.Text(label, { r.x - 2, r.y + 48, r.w + 4, 18 }, 11.f, fg, DWRITE_FONT_WEIGHT_NORMAL, Align::Center);
        if (ui.FocusVisible() && ui.Focused() == id) ui.FocusRing({ cx - 20, cy - 20, 40, 40 }, 20);
        return hit;
    }
    bool Dial(const RectF& w, float y, float& v, float lo, float hi, float units, const char* name, const wchar_t* unit = L"") {
        float W = std::min(480.f, w.w - 48);
        return shell.ui.Dial(MakeId("ed-dial"), { (w.w - W) / 2, y, W, 50 }, v, lo, hi, units, T(name), unit);
    }

    void DrawAdjust(const RectF& w, float y) {
        Ui& ui = shell.ui;
        static const struct { const char* name; wchar_t sym; } tools[kAdj] = {
            { "adj.exposure", Glyph::Sun }, { "adj.brilliance", 0xE793 }, { "adj.highlights", 0xEA80 }, { "adj.shadows", Glyph::Moon }, { "adj.contrast", 0x25D0 }, { "adj.brightness", 0xEC8A },
            { "adj.black", 0x25CF }, { "adj.saturation", 0xEB42 }, { "adj.vibrance", Glyph::Color }, { "adj.warmth", 0xE9CA }, { "adj.tint", 0xE771 }, { "adj.sharpness", 0x25B3 },
            { "adj.definition", 0xE81E }, { "adj.noise", 0xE75F }, { "adj.vignette", 0x25CE } };
        Adj a = (Adj)tool;
        if (Dial(w, y, e.v[tool], OneSided(a) ? 0.f : -1.f, 1.f, 100, tools[tool].name)) e.v[tool] = std::round(e.v[tool] * 100) / 100;
        const float cell = 70, total = (kAdj + 1) * cell, room = w.w - 32, maxX = std::max(0.f, total - room);
        RectF row{ 16, y + 58, room, 70 };
        if (ui.Hover(row) && ui.wheel != 0) { rowX -= ui.wheel * cell * 2; ui.wheel = 0; }
        static int followed = -1;
        if (followed != tool) { followed = tool; float at = (tool + 1) * cell; if (at - rowX > room - cell * 1.5f) rowX = at - room + cell * 2; if (at - rowX < cell) rowX = at - cell; }
        rowX = std::clamp(rowX, 0.f, maxX);
        float x = row.x + (maxX > 0 ? 0 : (room - total) / 2) - ui.Anim(MakeId("ed-row"), rowX, 14.f);
        shell.gfx.PushClip(row); ui.SetHitClip(row);
        if (Tool({ x, row.y, cell, 68 }, "adj.auto", Glyph::Sparkle, 0, 0, false)) {
            Edits n = e; AutoLevels(*proxy, n);
            if (n == e) for (int i = 0; i < kAdj; ++i) { if (i != (int)Adj::Vignette && i != (int)Adj::Noise) e.v[i] = 0; } else e = n;   // pressing it again takes it back
        }
        for (int i = 0; i < kAdj; ++i) {
            RectF r{ x + (i + 1) * cell, row.y, cell, 68 };
            if (r.r() < row.x || r.x > row.r()) continue;
            if (Tool(r, tools[i].name, tools[i].sym, e.v[i], e.v[i] * 100, i == tool)) tool = i;
        }
        ui.ClearHitClip(); shell.gfx.PopClip();
        if (maxX > 0) {   // there are more tools than room
            if (rowX > 1 && ui.IconButton(MakeId("ed-row<"), { 0, row.y + 6, 24, 36 }, Glyph::ChevronLeft, ui.pal.text, true, T("edit.tools.prev"), 11)) rowX -= cell * 4;
            if (rowX < maxX - 1 && ui.IconButton(MakeId("ed-row>"), { w.w - 24, row.y + 6, 24, 36 }, Glyph::ChevronRight, ui.pal.text, true, T("edit.tools.next"), 11)) rowX += cell * 4;
        }
    }

    void DrawLooks(const RectF& w, float y) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        static const char* names[] = { "look.none", "look.vivid", "look.warm", "look.cool", "look.golden", "look.cinema", "look.soft", "look.faded", "look.mono", "look.silver", "look.noir" };
        static_assert(std::size(names) == (size_t)Look::Count);
        if (e.look != Look::None) { if (Dial(w, y, e.amount, 0, 1, 100, "look.amount", L" %")) e.amount = std::round(e.amount * 100) / 100; }
        else ui.Label("look-hint", T("look.hint"), { 24, y, w.w - 48, 50 }, 13, ui.pal.textFaint, DWRITE_FONT_WEIGHT_NORMAL, Align::Center);
        lookBmp.resize(looks->size());
        const float cell = 84, total = looks->size() * cell, room = w.w - 32, maxX = std::max(0.f, total - room);
        RectF row{ 16, y + 52, room, 80 };
        static float sx = 0;
        if (ui.Hover(row) && ui.wheel != 0) { sx -= ui.wheel * cell * 2; ui.wheel = 0; }
        sx = std::clamp(sx, 0.f, maxX);
        float x = row.x + (maxX > 0 ? 0 : (room - total) / 2) - ui.Anim(MakeId("ed-looks"), sx, 14.f);
        g.PushClip(row); ui.SetHitClip(row);
        for (int i = 0; i < (int)looks->size(); ++i) {
            RectF r{ x + i * cell + 4, row.y + 3, cell - 8, 56 };
            const Pixels& p = (*looks)[i];
            if (!lookBmp[i]) lookBmp[i] = g.CreateBitmapBGRA(p.w, p.h, p.px.data(), p.w * 4);
            float h = 0; Id id = MakeId(names[i], 62); bool sel = (int)e.look == i;
            if (ui.Area(id, { r.x, r.y, r.w, 76 }, T(names[i]), &h, nullptr, nullptr, AccRole::Tab)) { e.look = (Look)i; e.amount = 1; }
            ui.acc.back().selected = sel;
            if (ui.Hover({ r.x, r.y, r.w, 76 })) ui.wantHand = true;
            if (lookBmp[i]) g.DrawBitmap(lookBmp[i].Get(), r, 0.82f + 0.18f * std::max(h, sel ? 1.f : 0.f), true, 8);
            if (sel) g.StrokeRound(r.inset(-1.5f), 9, ui.pal.accent, 2.5f);
            if (ui.FocusVisible() && ui.Focused() == id) ui.FocusRing(r, 8);
            g.Text(T(names[i]), { r.x - 4, r.b() + 3, r.w + 8, 18 }, 11, sel ? Rgba(0xFFFFFF) : ui.pal.textDim, DWRITE_FONT_WEIGHT_NORMAL, Align::Center);
        }
        ui.ClearHitClip(); g.PopClip();
        if (sx > 1 && ui.IconButton(MakeId("ed-look<"), { 0, row.y + 14, 24, 36 }, Glyph::ChevronLeft, ui.pal.text, true, T("edit.looks.prev"), 11)) sx -= cell * 4;
        if (sx < maxX - 1 && ui.IconButton(MakeId("ed-look>"), { w.w - 24, row.y + 14, 24, 36 }, Glyph::ChevronRight, ui.pal.text, true, T("edit.looks.next"), 11)) sx += cell * 4;
    }

    void DrawCropTools(const RectF& w, float y) {
        float* v[]{ &e.angle, &e.vertical, &e.horizontal };
        static const char* names[]{ "crop.straighten", "crop.vertical", "crop.horizontal" };
        const wchar_t sym[]{ 0x2220, 0xE809, 0xE8AB };
        if (Dial(w, y, *v[shape], shape ? -1.f : -45.f, shape ? 1.f : 45.f, shape ? 100.f : 1.f, names[shape], shape ? L"" : L"°")) *v[shape] = shape ? std::round(*v[shape] * 100) / 100 : std::round(*v[shape] * 10) / 10;
        const float cell = 76, x = (w.w - 6 * cell - 24) / 2;
        for (int i = 0; i < 3; ++i) if (Tool({ x + i * cell, y + 58, cell, 68 }, names[i], sym[i], i ? *v[i] : *v[i] / 45, i ? *v[i] * 100 : *v[i], i == shape)) shape = i;
        const float x2 = x + 3 * cell + 24;
        shell.gfx.Line(x2 - 12, y + 66, x2 - 12, y + 112, shell.ui.pal.stroke);
        if (Tool({ x2, y + 58, cell, 68 }, "crop.turn", Glyph::Rotate, 0, 0, false)) {   // everything already done turns with the picture
            auto c = e.crop; e.crop = { 1 - c.y - c.h, c.x, c.h, c.w };
            e.quarter = (e.quarter + 1) & 3; float h = e.horizontal; e.horizontal = e.vertical ? -e.vertical : 0; e.vertical = h;
            if (ratio > 0) ratio = 1 / ratio;
        }
        if (Tool({ x2 + cell, y + 58, cell, 68 }, "crop.mirror", 0x25E7, 0, 0, false)) {
            e.flip = !e.flip; e.quarter = (4 - e.quarter) & 3; e.crop.x = 1 - e.crop.x - e.crop.w;
            if (e.angle) e.angle = -e.angle;
            if (e.horizontal) e.horizontal = -e.horizontal;
        }
        if (Tool({ x2 + 2 * cell, y + 58, cell, 68 }, "crop.ratio", Glyph::Aspect, 0, 0, ratio > 0)) {
            double W, H; FrameSize(e, proxy->w, proxy->h, W, H);
            const float own = (float)(W / H);
            std::vector<MenuItem> m{ { T("crop.free"), L"", 0, [this] { ratio = 0; }, ratio == 0 }, { T("crop.own"), L"", 0, [this, own] { SetRatio(own); }, ratio == own }, { T("crop.square"), L"", 0, [this] { SetRatio(1); }, ratio == 1 }, MenuItem::Sep() };
            for (auto [a, b] : { std::pair{ 16, 9 }, { 3, 2 }, { 4, 3 }, { 5, 4 }, { 9, 16 }, { 2, 3 }, { 3, 4 }, { 4, 5 } }) m.push_back({ std::to_wstring(a) + L":" + std::to_wstring(b), L"", 0, [this, r = (float)a / b] { SetRatio(r); }, ratio == (float)a / b });
            shell.Menu(x2 + 2 * cell, y + 54, m, 180, true);
        }
    }
    void SetRatio(float r) {   // the largest centred part with that shape
        double W, H; FrameSize(e, proxy->w, proxy->h, W, H);
        ratio = r;
        float rn = (float)(r * H / W), w = std::min(1.f, rn), h = std::min(1.f, 1 / rn);
        e.crop = { (1 - w) / 2, (1 - h) / 2, w, h };
        shell.needFrame = true;
    }
};
