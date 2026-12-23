#include "Ui.h"

void Ui::BeginFrame() {
    animating_ = false;
    block_.swap(blockNext_);
    blockNext_.clear();
    overlay_ = false;
    modal_ = modalNext_; modalNext_ = false; inModal_ = false;
    wantHand = wantIBeam = false;
    tips_.clear();
    acc.clear();
    focusRectValid_ = false;
    lastFocusOrder_.swap(focusOrder_);
    focusOrder_.clear();
    if ((keyTab || keyShiftTab) && !lastFocusOrder_.empty()) {
        focusVisible_ = true;
        auto it = std::find(lastFocusOrder_.begin(), lastFocusOrder_.end(), focus_);
        int n = (int)lastFocusOrder_.size();
        int i = it == lastFocusOrder_.end() ? (keyShiftTab ? n - 1 : 0)
                                            : ((int)(it - lastFocusOrder_.begin()) + (keyShiftTab ? n - 1 : 1)) % n;
        focus_ = lastFocusOrder_[i];
    }
    if (pressed) focusVisible_ = false;
}

void Ui::EndFrame() {
    // What a click or key changed may have been drawn already in this frame: one more shows it.
    if (pressed || released || dblClick || keyActivate || wheel != 0 || invoke_ || valueId_ || kLeft || kRight || kUp || kDown || kEnter) animating_ = true;
    for (auto& [id, t] : tipState_) t.show = false;
    for (auto& t : tips_) tipState_[t.id] = t;
    for (auto it = tipState_.begin(); it != tipState_.end();) {
        Tooltip(it->second);
        auto a = anims_.find(it->first);
        if (!it->second.show && (a == anims_.end() || a->second <= 0.f)) it = tipState_.erase(it); else ++it;
    }
    if (!mouseDown) active_ = 0;
    pressed = released = rightPressed = dblClick = midPressed = false;
    chars.clear();
    kBack = kDel = kLeft = kRight = kHome = kEnd = kEnter = kEsc = kSelAll = kUp = kDown = kCopy = kCut = false;
    wheel = 0;
    keyTab = keyShiftTab = keyActivate = false;
    invoke_ = valueId_ = textId_ = 0;
}

AccNode& Ui::AccAdd(Id id, AccRole role, const std::wstring& name, const RectF& r, bool enabled) {
    AccNode n;
    n.id = id; n.role = role; n.name = name; n.rect = r; n.enabled = enabled;
    n.offscreen = !(r.r() > hitClip_.x && r.x < hitClip_.r() && r.b() > hitClip_.y && r.y < hitClip_.b());
    acc.push_back(std::move(n));
    return acc.back();
}

float Ui::Anim(Id id, float target, float speed) {
    auto it = anims_.find(id);
    if (it == anims_.end()) { anims_[id] = target; return target; }
    float& v = it->second;
    if (motion <= 0.f) { v = target; return v; }
    v += (target - v) * (1.f - expf(-speed * dt));
    if (fabsf(target - v) < 0.002f) v = target;
    else animating_ = true;
    return v;
}

bool Ui::Focusable(Id id, const RectF& r) {
    if (r.r() > hitClip_.x && r.x < hitClip_.r()) focusOrder_.push_back(id);
    if (!acc.empty() && acc.back().id == id) acc.back().focusable = true;
    if (focus_ == id) { focusRect_ = r; focusRectValid_ = true; }
    return focus_ == id && focusVisible_;
}

void Ui::FocusRing(const RectF& r, float rad) {
    g.StrokeRound(RectF{ r.x - 3, r.y - 3, r.w + 6, r.h + 6 }, rad + 3, pal.text, 2.f);
}

bool Ui::Button(Id id, const RectF& r, const std::wstring& label, BtnStyle st, bool enabled, wchar_t icon) {
    bool hov = enabled && Hover(r);
    if (hov) wantHand = true;
    if (hov && pressed) active_ = id;
    bool down = active_ == id && mouseDown && hov;
    bool clicked = enabled && hov && released && active_ == id;
    AccAdd(id, AccRole::Button, label, r, enabled);
    bool focused = enabled && Focusable(id, r);
    if (enabled && FocusActivated(id)) clicked = true;

    float h = Anim(id, hov ? 1.f : 0.f, 18.f);
    float p = Anim(id + 1, down ? 1.f : 0.f, 28.f);
    float en = Anim(id + 2, enabled ? 1.f : 0.f, 12.f);
    RectF q = r.inset(1.2f * p);
    float rad = std::min(q.h / 2, 9.f), o = g.Opacity();
    g.SetOpacity(o * (0.42f + 0.58f * en));
    D2D1_COLOR_F fg = pal.text;
    switch (st) {
    case BtnStyle::Primary:
        g.FillRound(q, rad, LerpColor(pal.accent, pal.onAccent, 0.10f * h));
        fg = pal.onAccent;
        break;
    case BtnStyle::Danger:
        g.FillRound(q, rad, WithAlpha(pal.err, 0.13f + 0.11f * h));
        fg = pal.err;
        break;
    case BtnStyle::Secondary:
        g.FillRound(q, rad, LerpColor(pal.surface, pal.surfaceHi, h));
        g.StrokeRound(q, rad, pal.stroke);
        break;
    case BtnStyle::Subtle:
        g.FillRound(q, rad, WithAlpha(pal.surfaceHi, h));
        fg = LerpColor(pal.textDim, pal.text, h);
        break;
    }
    if (icon) {
        float tw = label.empty() ? 0 : std::min(g.MeasureText(label, 13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD), q.w - 44);
        float total = label.empty() ? 16.f : 24.f + tw, x0 = q.x + (q.w - total) / 2;
        g.Icon(icon, { x0, q.y, 16, q.h }, 15.f, fg);
        if (!label.empty()) g.Text(label, { x0 + 24, q.y, tw + 4, q.h }, 13.5f, fg, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    } else {
        g.Text(label, q.inset(4), 13.5f, fg, DWRITE_FONT_WEIGHT_SEMI_BOLD, Align::Center);
    }
    g.SetOpacity(o);
    if (focused) FocusRing(q, rad);
    return clicked;
}

bool Ui::Area(Id id, const RectF& r, const std::wstring& name, float* h, bool* ctx, bool* dbl, AccRole role, bool focusable) {
    bool hov = Hover(r);
    if (hov && pressed) active_ = id;
    bool clicked = hov && released && active_ == id;
    AccAdd(id, role, name, r);
    bool focused = focusable && Focusable(id, r);
    if (FocusActivated(id)) clicked = true;
    if (h) *h = Anim(id, hov || focused ? 1.f : 0.f, 18.f);
    if (ctx) *ctx = hov && rightPressed;
    if (dbl) *dbl = hov && dblClick;
    return clicked;
}

float Ui::Ripple(Id id, bool start) {
    if (start && motion > 0) ripples_[id] = time;
    auto it = ripples_.find(id);
    if (it == ripples_.end()) return -1;
    float t = (float)((time - it->second) / 0.45);
    if (t >= 1) { ripples_.erase(it); return -1; }
    KeepAnimating();
    return t;
}

bool Ui::IconButton(Id id, const RectF& r, wchar_t icon, D2D1_COLOR_F color, bool enabled, const std::wstring& tip, float size, bool on) {
    bool hov = enabled && Hover(r);
    if (hov) wantHand = true;
    if (hov && pressed) active_ = id;
    bool clicked = enabled && hov && released && active_ == id;
    AccAdd(id, AccRole::Button, tip, r, enabled).toggled = on;
    bool focused = enabled && Focusable(id, r);
    if (enabled && FocusActivated(id)) clicked = true;
    float h = Anim(id, hov ? 1.f : 0.f, 18.f);
    float p = Anim(id + 1, (active_ == id && mouseDown && hov) ? 1.f : 0.f, 28.f);
    float a = Anim(id + 2, on ? 1.f : 0.f, 16.f), rad = std::min(std::min(r.w, r.h) / 2, 9.f);
    g.FillRound(r, rad, WithAlpha(color, 0.12f * h));
    if (float t = Ripple(id + 3, clicked); t >= 0) { float e = 1 - (1 - t) * (1 - t); g.FillRound(r.inset(-5 * e), rad + 5 * e, WithAlpha(color, 0.16f * (1 - t))); }
    g.Icon(icon, r, size * (1.f - 0.10f * p), WithAlpha(LerpColor(color, pal.accentText, a), enabled ? 1.f : 0.35f));
    if (a > 0) g.FillRound({ r.x + r.w / 2 - 6 * a, r.b() - 4, 12 * a, 2.5f }, 1.2f, WithAlpha(pal.accentText, a));
    if (focused) FocusRing(r, rad);
    if (!tip.empty() && (hov || focused)) tips_.push_back({ id ^ 0x55, r, tip });
    return clicked;
}

bool Ui::RoundPrimary(Id id, float cx, float cy, float rad, wchar_t icon, const std::wstring& tip, float size) {
    RectF r{ cx - rad, cy - rad, rad * 2, rad * 2 };
    bool hov = Hover(r) && hypotf(mx - cx, my - cy) <= rad;
    if (hov) wantHand = true;
    if (hov && pressed) active_ = id;
    bool clicked = hov && released && active_ == id;
    AccAdd(id, AccRole::Button, tip, r);
    bool focused = Focusable(id, r);
    if (FocusActivated(id)) clicked = true;
    float h = Anim(id, hov ? 1.f : 0.f, 18.f), p = Anim(id + 1, (active_ == id && mouseDown && hov) ? 1.f : 0.f, 28.f);
    float q = rad * (1 + 0.04f * h - 0.06f * p);
    if (float t = Ripple(id + 3, clicked); t >= 0) { float e = 1 - (1 - t) * (1 - t); g.StrokeEllipse(cx, cy, rad + 14 * e, rad + 14 * e, WithAlpha(pal.accent, 0.55f * (1 - t)), 2.f); }
    g.FillEllipse(cx, cy, q, q, LerpColor(pal.accent, pal.onAccent, 0.08f * h));
    float pop = Anim(id + 4, 1.f, 9.f); if (Peek(id + 5) != (float)icon) { AnimSet(id + 5, (float)icon); AnimSet(id + 4, 0.6f); pop = 0.6f; }   // the new icon grows into place
    g.Icon(icon, r, size * (0.75f + 0.25f * pop), WithAlpha(pal.onAccent, 0.4f + 0.6f * pop));
    if (focused) FocusRing(r, rad);
    if (!tip.empty() && (hov || focused)) tips_.push_back({ id ^ 0x55, r, tip });
    return clicked;
}

bool Ui::Slider(Id id, const RectF& r, float& v, float vmin, float vmax, const std::wstring& name, float* hoverFrac, float keyStep, float trackH, const std::wstring& text) {
    bool hov = Hover(r);
    if (hov) wantHand = true;
    if (hov && pressed) { active_ = id; textFocus_ = 0; }
    bool drag = active_ == id && mouseDown;
    float old = v, range = std::max(1e-6f, vmax - vmin);
    float frac = Clamp01((mx - r.x) / std::max(1.f, r.w));
    if (drag) v = vmin + range * frac;
    bool focused = false;
    {
        wchar_t buf[32]; swprintf_s(buf, L"%.0f %%", (v - vmin) / range * 100.f);
        AccNode& n = AccAdd(id, AccRole::Slider, name, r);
        n.vmin = vmin; n.vmax = vmax; n.text = text.empty() ? buf : text;
        focused = Focusable(id, r);
    }
    if (focus_ == id && focusVisible_) {
        if (kLeft || kDown) v -= range * keyStep;
        if (kRight || kUp) v += range * keyStep;
    }
    if (valueId_ == id) v = valueNew_;
    v = std::clamp(v, vmin, vmax);
    acc.back().value = v;
    if (hoverFrac) *hoverFrac = (hov || drag) ? frac : -1.f;
    float h = Anim(id, hov || drag || focused ? 1.f : 0.f, 18.f);
    float t = (v - vmin) / range, th = trackH + 2.f * h, cy = r.y + r.h / 2;
    RectF tr{ r.x, cy - th / 2, r.w, th };
    g.FillRound(tr, th / 2, WithAlpha(pal.text, 0.20f));
    if (t > 0) g.FillRound({ tr.x, tr.y, std::max(th, tr.w * t), th }, th / 2, pal.accent);
    float kx = r.x + r.w * t, kr = 7.f * h;
    if (kr > 0.3f) {
        g.FillEllipse(kx, cy, kr + 1.5f, kr + 1.5f, Rgba(0x000000, 0.22f));
        g.FillEllipse(kx, cy, kr, kr, Rgba(0xFFFFFF));
    }
    if (focused) FocusRing({ r.x, cy - 9, r.w, 18 }, 6);
    return v != old;
}

bool Ui::VSlider(Id id, const RectF& r, float& v, float vmin, float vmax, const std::wstring& name, const std::wstring& text) {
    bool hov = Hover(r);
    if (hov) wantHand = true;
    if (hov && pressed) active_ = id;
    bool drag = active_ == id && mouseDown;
    float old = v, range = vmax - vmin;
    if (drag) v = vmax - range * Clamp01((my - r.y) / r.h);
    if (hov && dblClick) v = std::clamp(0.f, vmin, vmax);
    AccNode& n = AccAdd(id, AccRole::Slider, name, r);
    n.vmin = vmin; n.vmax = vmax; n.text = text;
    bool focused = Focusable(id, r);
    if (focused) { if (kDown || kLeft) v -= range * 0.025f; if (kUp || kRight) v += range * 0.025f; }
    if (valueId_ == id) v = valueNew_;
    v = std::clamp(v, vmin, vmax);
    acc.back().value = v;
    float h = Anim(id, hov || drag || focused ? 1.f : 0.f, 18.f), cx = r.x + r.w / 2;
    float y = r.y + r.h * (vmax - v) / range, zero = r.y + r.h * Clamp01(vmax / range);
    g.FillRound({ cx - 2, r.y, 4, r.h }, 2, WithAlpha(pal.text, 0.16f));
    g.FillRound({ cx - 2, std::min(y, zero), 4, std::max(1.f, fabsf(y - zero)) }, 2, pal.accent);
    g.FillEllipse(cx, y, 6.f + 1.5f * h, 6.f + 1.5f * h, Rgba(0xFFFFFF));
    g.StrokeEllipse(cx, y, 6.f + 1.5f * h, 6.f + 1.5f * h, Rgba(0x000000, 0.25f), 1);
    if (focused) FocusRing({ cx - 11, r.y - 4, 22, r.h + 8 }, 8);
    return v != old;
}

bool Ui::Dial(Id id, const RectF& r, float& v, float vmin, float vmax, float units, const std::wstring& name, const std::wstring& unit) {
    const float step = 1 / units, px = std::min(6.f, 560 / ((vmax - vmin) * units));   // DIPs per unit
    bool hov = Hover(r);
    if (hov) wantHand = true;
    if (hov && pressed) { active_ = id; dialX_ = mx; }
    float old = v;
    if (active_ == id && mouseDown) { v -= (mx - dialX_) / px * step; dialX_ = mx; }
    if (hov && dblClick) { v = std::clamp(0.f, vmin, vmax); active_ = 0; }
    if (hov && wheel != 0) { v = std::round(v * units + (wheel > 0 ? 1 : -1)) * step; wheel = 0; }
    wchar_t num[32]; swprintf_s(num, units < 10 ? L"%.1f" : L"%.0f", v * units + 0.0f);
    AccNode& n = AccAdd(id, AccRole::Slider, name, r);
    n.vmin = vmin; n.vmax = vmax; n.text = num + unit;
    bool focused = Focusable(id, r);
    if (focused) { if (kLeft || kDown) v -= step; if (kRight || kUp) v += step; }
    if (valueId_ == id) v = valueNew_;
    v = std::clamp(v, vmin, vmax);
    acc.back().value = v;
    float cx = r.x + r.w / 2, base = r.b() - 6, at = v * units;
    g.Text(name + L"   " + num + unit, { r.x, r.y, r.w, 20 }, 12.5f, v ? pal.accentText : pal.textDim, DWRITE_FONT_WEIGHT_SEMI_BOLD, Align::Center);
    const int every = units < 10 ? 1 : 5, big = every * 5;
    for (int i = (int)std::ceil(vmin * units / every) * every; i <= vmax * units + 0.01f; i += every) {
        float x = cx + (i - at) * px, a = 1 - fabsf(x - cx) / (r.w / 2);
        if (a <= 0) continue;
        bool in = v > 0 ? i >= 0 && i <= at : i <= 0 && i >= at;           // from zero to the value
        g.Line(x, base - (i % big ? 7.f : 12.f), x, base, WithAlpha(v && in ? pal.accent : pal.text, (i % big ? 0.35f : 0.65f) * std::min(1.f, a * 2)), 1.5f);
        if (i == 0) g.FillEllipse(x, base - 17, 2, 2, WithAlpha(pal.text, std::min(1.f, a * 2)));
    }
    g.Line(cx, base - 18, cx, base + 2, pal.text, 2.5f);
    if (focused) FocusRing(r, 8);
    return v != old;
}

bool Ui::Toggle(Id id, const RectF& r, bool& v, const std::wstring& name) {
    bool hov = Hover(r);
    if (hov) wantHand = true;
    if (hov && pressed) active_ = id;
    bool clicked = hov && released && active_ == id;
    AccAdd(id, AccRole::CheckBox, name, r);
    bool focused = Focusable(id, r);
    if (FocusActivated(id)) clicked = true;
    if (clicked) v = !v;
    acc.back().toggled = v;
    float on = Anim(id, v ? 1.f : 0.f, 18.f), h = Anim(id + 1, hov ? 1.f : 0.f, 16.f);
    RectF sw{ r.r() - 40, r.y + (r.h - 20) / 2, 40, 20 };
    g.FillRound(sw, 10, LerpColor(WithAlpha(pal.text, 0.06f + 0.05f * h), pal.accent, on));
    if (on < 1.f) g.StrokeRound(sw, 10, WithAlpha(pal.textFaint, 1 - on), 1.2f);
    float kr = 5.f + 1.2f * h + 0.8f * on;
    g.FillEllipse(Lerp(sw.x + 10, sw.r() - 10, on), sw.y + 10, kr, kr, LerpColor(pal.textDim, pal.onAccent, on));
    if (focused) FocusRing(sw, 10);
    return clicked;
}

bool Ui::Segmented(Id id, const RectF& r, const std::vector<std::wstring>& items, int& sel) {
    int n = (int)items.size();
    if (n == 0) return false;
    g.FillRound(r, 9, WithAlpha(pal.text, 0.055f));
    float w = r.w / n;
    if (sel >= 0 && sel < n) {
        float x = r.x + w * Anim(id, (float)sel, 18.f);
        g.FillRound({ x + 3, r.y + 3, w - 6, r.h - 6 }, 7, LerpColor(Rgba(0xFFFFFF, 1.f), Rgba(0xFFFFFF, 0.13f), dark));
    }
    bool changed = false;
    for (int i = 0; i < n; ++i) {
        RectF c{ r.x + w * i, r.y, w, r.h };
        Id cid = id + 31 * (i + 1);
        bool hov = Hover(c);
        if (hov) wantHand = true;
        if (hov && pressed) active_ = cid;
        AccAdd(cid, AccRole::Tab, items[i], c).selected = sel == i;
        bool focused = Focusable(cid, c);
        if ((hov && released && active_ == cid) || FocusActivated(cid)) { if (sel != i) { sel = i; changed = true; } }
        g.Text(items[i], c.inset(4), 12.5f, sel == i ? pal.text : pal.textDim, sel == i ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL, Align::Center);
        if (focused) FocusRing(c.inset(4), 6);
    }
    return changed;
}

static void SetClip(HWND w, const std::wstring& s) {
    if (!OpenClipboard(w)) return;
    EmptyClipboard();
    if (HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, (s.size() + 1) * 2)) {
        memcpy(GlobalLock(h), s.c_str(), (s.size() + 1) * 2);
        GlobalUnlock(h);
        if (!SetClipboardData(CF_UNICODETEXT, h)) GlobalFree(h);
    }
    CloseClipboard();
}

bool Ui::TextBox(Id id, const RectF& r, std::wstring& text, const std::wstring& placeholder, wchar_t icon) {
    const float fs = 13.5f;
    bool hov = Hover(r), enter = false;
    float x0 = r.x + (icon ? 36.f : 12.f);
    RectF tr{ x0, r.y, r.r() - x0 - 10, r.h };
    if (hov) wantIBeam = true;
    if (hov && pressed) active_ = id;
    if (textId_ == id) { text = textNew_; caret_ = (int)text.size(); anchor_ = -1; }
    AccAdd(id, AccRole::Edit, placeholder, r).text = text;
    bool kb = Focusable(id, r);
    if (focus_ == id && keyActivate && textFocus_ != id) FocusText(id, true);
    int n = (int)text.size();
    // Character index under the pointer.
    auto at = [&](float px) {
        float want = px - tr.x + textScroll_, prev = 0;
        for (int i = 1; i <= (int)text.size(); ++i) {
            float w = g.MeasureText(text.substr(0, i), fs);
            if (want < (w + prev) / 2) return i - 1;
            prev = w;
        }
        return (int)text.size();
    };
    if (hov && pressed) {
        if (textFocus_ != id) { textScroll_ = 0; textFocus_ = id; focus_ = id; }
        if (dblClick) { anchor_ = 0; caret_ = n; }
        else { caret_ = at(mx); anchor_ = caret_; }
        caretTime_ = time;
    } else if (pressed && textFocus_ == id && !hov) textFocus_ = 0;
    bool focused = textFocus_ == id;
    if (focused) {
        if (caret_ < 0 || caret_ > n) caret_ = n;
        if (anchor_ > n) anchor_ = n;
        if (active_ == id && mouseDown && !pressed) caret_ = at(mx);
        auto hasSel = [&] { return anchor_ >= 0 && anchor_ != caret_; };
        auto erase = [&] {
            if (!hasSel()) return false;
            int a = std::min(anchor_, caret_), b = std::max(anchor_, caret_);
            text.erase(a, b - a); caret_ = a; anchor_ = -1;
            return true;
        };
        auto move = [&](int to) {
            if (shift) { if (anchor_ < 0) anchor_ = caret_; } else anchor_ = -1;
            caret_ = std::clamp(to, 0, (int)text.size());
        };
        auto word = [&](int d) {
            int i = caret_, m = (int)text.size();
            if (d < 0) { while (i > 0 && text[i - 1] == L' ') --i; while (i > 0 && text[i - 1] != L' ') --i; }
            else { while (i < m && text[i] != L' ') ++i; while (i < m && text[i] == L' ') ++i; }
            return i;
        };
        if (kSelAll) { anchor_ = 0; caret_ = n; }
        if ((kCopy || kCut) && hasSel()) { SetClip(hwnd, text.substr(std::min(anchor_, caret_), abs(anchor_ - caret_))); if (kCut) erase(); }
        if (!chars.empty()) { erase(); text.insert(caret_, chars); caret_ += (int)chars.size(); anchor_ = -1; }
        if (kBack && !erase() && caret_ > 0) { int to = ctrl ? word(-1) : caret_ - 1; text.erase(to, caret_ - to); caret_ = to; }
        if (kDel && !erase() && caret_ < (int)text.size()) text.erase(caret_, (ctrl ? word(1) : caret_ + 1) - caret_);
        if (kLeft) move(!shift && hasSel() ? std::min(anchor_, caret_) : ctrl ? word(-1) : caret_ - 1);
        if (kRight) move(!shift && hasSel() ? std::max(anchor_, caret_) : ctrl ? word(1) : caret_ + 1);
        if (kHome) move(0);
        if (kEnd) move((int)text.size());
        if (kEnter) enter = true;
        if (kEsc) { textFocus_ = 0; focused = false; }
        if (!chars.empty() || kBack || kDel || kLeft || kRight || kHome || kEnd) caretTime_ = time;
        animating_ = true;   // caret blink
    }
    float f = Anim(id, focused ? 1.f : 0.f, 18.f), h = Anim(id + 1, hov ? 1.f : 0.f, 18.f);
    g.FillRound(r, 9, LerpColor(WithAlpha(pal.text, 0.05f), WithAlpha(pal.text, 0.085f), std::max(h, f)));
    g.StrokeRound(r, 9, LerpColor(pal.stroke, pal.accentText, f), 1.f + 0.5f * f);
    if (icon) g.Icon(icon, { r.x + 10, r.y, 18, r.h }, 14.f, pal.textFaint);
    g.PushClip(tr);
    float cw = 0;
    if (focused) {
        cw = g.MeasureText(text.substr(0, caret_), fs);
        if (cw - textScroll_ > tr.w - 3) textScroll_ = cw - tr.w + 3;
        if (cw - textScroll_ < 0) textScroll_ = cw;
        if (textScroll_ > 0 && g.MeasureText(text, fs) < tr.w) textScroll_ = 0;
    }
    float sc = focused ? textScroll_ : 0;
    if (text.empty()) g.Text(placeholder, tr, fs, pal.textFaint);
    else {
        if (focused && anchor_ >= 0 && anchor_ != caret_) {
            float a = g.MeasureText(text.substr(0, anchor_), fs);
            g.FillRound({ tr.x - sc + std::min(a, cw), r.y + 7, fabsf(a - cw), r.h - 14 }, 3, WithAlpha(pal.accent, 0.40f));
        }
        g.Text(text, { tr.x - sc, tr.y, focused ? g.MeasureText(text, fs) + 20 : tr.w, tr.h }, fs, pal.text);
    }
    if (focused && fmod(time - caretTime_, 1.06) < 0.53) g.Line(tr.x - sc + cw + 0.5f, r.y + 9, tr.x - sc + cw + 0.5f, r.b() - 9, pal.text, 1.3f);
    g.PopClip();
    if (kb && !focused) FocusRing(r, 9);
    return enter;
}

void Ui::Tooltip(const Tip& tip) {
    float t = Anim(tip.id, tip.show ? 1.f : 0.f, 16.f);
    if (t <= 0.01f) return;
    const float pad = 9.f, fs = 12.5f;
    float th = 0, tw = g.MeasureText(tip.text, fs, DWRITE_FONT_WEIGHT_NORMAL, 380.f, &th);
    float w = tw + pad * 2 + 2, h = th + pad * 1.6f;
    D2D1_SIZE_F sz = g.dc()->GetSize();
    float x = std::clamp(tip.anchor.x + tip.anchor.w / 2 - w / 2, 8.f, std::max(8.f, sz.width - w - 8.f));
    float y = tip.anchor.b() + 8.f + 4.f * (1 - t);
    if (y + h > sz.height - 8) y = tip.anchor.y - 8.f - h - 4.f * (1 - t);
    RectF r{ x, y, w, h };
    float o = g.Opacity();
    g.SetOpacity(t);
    g.SoftShadow(r, 8, pal.shadow, 9);
    g.FillRound(r, 8, pal.popup);
    g.StrokeRound(r, 8, pal.stroke);
    g.Text(tip.text, { r.x + pad, r.y + pad * 0.8f, tw + 2, th + 2 }, fs, pal.text, DWRITE_FONT_WEIGHT_NORMAL, Align::Left, false, true);
    g.SetOpacity(o);
}

void Ui::Indeterminate(const RectF& r, D2D1_COLOR_F c) {
    animating_ = true;
    g.FillRound(r, r.h / 2, WithAlpha(c, 0.18f));
    g.PushClip(r);
    float ph = (float)fmod(time * 0.7, 1.0), e = ph * ph * (3 - 2 * ph), w = r.w * 0.32f;
    g.FillRound({ r.x - w + (r.w + w) * e, r.y, w, r.h }, r.h / 2, c);
    g.PopClip();
}

void Ui::ProgressBar(const RectF& r, float frac, D2D1_COLOR_F c) {
    g.FillRound(r, r.h / 2, WithAlpha(pal.text, 0.14f));
    frac = Clamp01(frac);
    if (frac > 0) g.FillRound({ r.x, r.y, std::max(r.h, r.w * frac), r.h }, r.h / 2, c);
}

void Ui::Spinner(float cx, float cy, float rad, D2D1_COLOR_F c, float w) {
    animating_ = true;
    float t = (float)time;
    g.StrokeEllipse(cx, cy, rad, rad, WithAlpha(c, 0.15f), w);
    g.Arc(cx, cy, rad, fmodf(t * 300.f, 360.f), 60.f + 200.f * (0.5f + 0.5f * sinf(t * 2.6f)), c, w);
}

void Ui::Card(const RectF& r, float rad, float hover) {
    g.FillRound(r, rad, LerpColor(pal.surface, pal.surfaceHi, hover));
    g.StrokeRound(r, rad, pal.stroke);
}

void Ui::Pill(const RectF& r, const std::wstring& text, D2D1_COLOR_F c) {
    g.FillRound(r, r.h / 2, WithAlpha(c, 0.15f));
    g.Text(text, r, 11.5f, c, DWRITE_FONT_WEIGHT_SEMI_BOLD, Align::Center);
}
