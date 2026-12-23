#include "Widgets.h"

// ---- Menus -----------------------------------------------------------------

constexpr float kItemH = 34, kSepH = 9, kMenuPad = 6;

static float MenuHeight(const std::vector<MenuItem>& v) {
    float h = kMenuPad * 2;
    for (auto& i : v) h += i.IsSep() ? kSepH : kItemH;
    return h;
}

void Shell::Menu(float x, float y, std::vector<MenuItem> items, float minW, bool above) {
    menu_.clear();
    MenuLevel l{ x, y, minW, std::move(items) };
    l.above = above; l.born = ui.time;
    if (ui.FocusVisible()) l.hot = 0;
    menu_.push_back(std::move(l));
    ui.AnimSet(MakeId("menu", 0), 0);
    needFrame = true;
}

void Shell::CloseMenu() { if (!menu_.empty()) { menu_.clear(); needFrame = true; } }

void Shell::DrawMenus(const RectF& w) {
    if (menu_.empty()) return;
    ui.BeginOverlay(); ui.Modal(); ui.InModal(true);
    ui.BlockRect(w);   // the click that closes a menu does nothing else
    bool any = false, justOpened = menu_[0].born == ui.time, close = false;
    std::function<void()> run;
    if (ui.kEsc || (ui.kLeft && menu_.size() > 1)) {
        menu_.pop_back();
        if (menu_.empty()) { ui.EndOverlay(); needFrame = true; return; }
        menu_.back().opened = -1;
    }
    {   // the keyboard acts on the deepest level
        MenuLevel& top = menu_.back();
        int n = (int)top.items.size(), d = ui.kDown ? 1 : ui.kUp ? -1 : 0;
        for (int k = 0, i = top.hot; d && k < n; ++k) {
            i = i < 0 ? (d > 0 ? 0 : n - 1) : (i + d + n) % n;
            if (!top.items[i].IsSep() && top.items[i].enabled) { top.hot = i; break; }
        }
    }
    for (size_t li = 0; li < menu_.size() && li < 4; ++li) {
        MenuLevel& l = menu_[li];
        float tw = 0;
        for (auto& i : l.items) tw = std::max(tw, ui.g.MeasureText(i.text, 13.f) + (i.hint.empty() ? 0 : ui.g.MeasureText(i.hint, 12.f) + 24));
        float full = MenuHeight(l.items), W = std::max(l.minW, std::min(tw + 72, 420.f)), H = std::min(full, w.h - 16), over = full - H;
        float x = l.x, y = l.above ? l.y - H : l.y;
        if (li > 0 && x + W > w.r() - 8) x = menu_[li - 1].x - W + 6;
        x = std::clamp(x, 8.f, std::max(8.f, w.r() - W - 8)); y = std::clamp(y, 8.f, std::max(8.f, w.b() - H - 8));
        l.x = x; if (!l.above) l.y = y;
        float t = ui.Anim(MakeId("menu", li), 1.f, 22.f);
        RectF r{ x, y + (l.above ? 6 : -6) * (1 - t), W, H };
        ui.g.SetOpacity(t);
        ui.g.SoftShadow(r, 12, ui.pal.shadow, 16);
        ui.g.Glass(r, 12, WithAlpha(ui.pal.popup, 0.72f), ui.pal.popup);
        ui.g.StrokeRound(r, 12, ui.pal.stroke);
        bool inside = r.contains(ui.mx, ui.my), broke = false;
        any |= inside;
        if (inside && over > 0) l.scroll = std::clamp(l.scroll - ui.wheel * 60, 0.f, over);   // long track or device lists
        ui.g.PushClip(r);
        float cy = r.y + kMenuPad - l.scroll;
        for (int i = 0; i < (int)l.items.size(); ++i) {
            MenuItem& it = l.items[i];
            if (it.IsSep()) { ui.g.Line(r.x + 12, cy + kSepH / 2, r.r() - 12, cy + kSepH / 2, ui.pal.stroke); cy += kSepH; continue; }
            RectF row{ r.x + 5, cy, r.w - 10, kItemH };
            cy += kItemH;
            bool hov = inside && row.contains(ui.mx, ui.my);
            if (hov && it.enabled && ui.time - lastMove < 0.05) l.hot = i;
            Id id = MakeId("mi", li * 1000 + i);
            AccNode& n = ui.AccAdd(id, it.checked ? AccRole::CheckBox : AccRole::Button, it.text, row, it.enabled);
            n.toggled = it.checked;
            bool hot = l.hot == i;
            if (hot) ui.g.FillRound(row, 7, WithAlpha(ui.pal.text, 0.09f));
            D2D1_COLOR_F c = it.enabled ? ui.pal.text : WithAlpha(ui.pal.textFaint, 0.6f);
            if (it.checked) ui.g.Icon(Glyph::Check, { row.x + 6, row.y, 22, row.h }, 12, ui.pal.accentText);
            else if (it.icon) ui.g.Icon(it.icon, { row.x + 6, row.y, 22, row.h }, 14, WithAlpha(c, 0.85f));
            ui.g.Text(it.text, { row.x + 36, row.y, row.w - 60, row.h }, 13.f, c);
            if (!it.sub.empty()) ui.g.Icon(Glyph::ChevronRight, { row.r() - 24, row.y, 18, row.h }, 10, ui.pal.textFaint);
            else if (!it.hint.empty()) ui.g.Text(it.hint, { row.x, row.y, row.w - 12, row.h }, 12.f, ui.pal.textFaint, DWRITE_FONT_WEIGHT_NORMAL, Align::Right);
            bool key = hot && li + 1 == menu_.size() && (ui.kEnter || (ui.kRight && !it.sub.empty()));
            bool act = it.enabled && ((hov && ui.released && !justOpened) || key || ui.FocusActivated(id));
            bool rested = hov && ui.time - lastMove > 0.12;
            if (!it.sub.empty() && it.enabled) {
                if (hov && l.opened != i && !rested) WakeIn(0.13);
                if ((act || rested) && l.opened != i) {
                    MenuLevel s{ r.r() - 4, row.y - kMenuPad, 0, it.sub };
                    s.born = ui.time;
                    if (!hov) s.hot = 0;
                    l.opened = i;
                    menu_.resize(li + 1);
                    menu_.push_back(std::move(s));
                    ui.AnimSet(MakeId("menu", li + 1), 0);
                    needFrame = broke = true;
                }
            } else if (act) { run = it.fn; close = true; }
            else if (rested && l.opened >= 0 && l.opened != i) { l.opened = -1; menu_.resize(li + 1); needFrame = broke = true; }
            if (broke) break;   // `l` may have moved
        }
        ui.g.PopClip();
        ui.g.SetOpacity(1);
        if (broke) break;
    }
    if (!any && (ui.pressed || ui.rightPressed) && !justOpened) close = true;
    ui.EndOverlay();
    if (close) { CloseMenu(); if (run) run(); }
}

// ---- Dialogs ---------------------------------------------------------------

void Shell::Dialog(DialogSpec d) {
    CloseMenu();
    dlg_ = std::move(d);
    dlgOpen_ = true;
    ui.AnimSet(MakeId("dlg"), 0);
    ui.ClearFocus();
    ui.BlurText();
    needFrame = true;
    Access::Announce(dlg_.title + L". " + dlg_.body);
}

void Shell::Confirm(const std::wstring& title, const std::wstring& body, const std::wstring& ok, bool danger, std::function<void()> fn) {
    DialogSpec d;
    d.title = title; d.body = body;
    d.buttons = { { T("cancel"), BtnStyle::Secondary, nullptr }, { ok, danger ? BtnStyle::Danger : BtnStyle::Primary, std::move(fn) } };
    Dialog(std::move(d));
}

void Shell::Prompt(const std::wstring& title, const std::wstring& initial, const std::wstring& ok, std::function<void(std::wstring)> fn) {
    prompt_ = initial;
    DialogSpec d;
    d.title = title; d.contentH = 40;
    d.content = [this, title](const RectF& r) { if (ui.TextBox(MakeId("prompt"), { r.x, r.y, r.w, 38 }, prompt_, title)) ui.kEnter = true; };
    d.buttons = { { T("cancel"), BtnStyle::Secondary, nullptr }, { ok, BtnStyle::Primary, [this, fn] { if (!prompt_.empty()) fn(prompt_); } } };
    Dialog(std::move(d));
    ui.FocusText(MakeId("prompt"), true);
}

void Shell::DrawDialog(const RectF& w) {
    float t = ui.Anim(MakeId("dlg"), dlgOpen_ ? 1.f : 0.f, 18.f);
    if (t <= 0.01f) { if (!dlgOpen_ && !dlg_.title.empty()) dlg_ = {}; return; }
    ui.BeginOverlay();
    ui.InModal(true);
    if (dlgOpen_) { ui.BlockRect(w); ui.Modal(); ui.acc.clear(); }   // a modal dialog hides the rest from screen readers
    ui.g.SetOpacity(t);
    ui.g.FillRect(w, Rgba(0x000000, 0.42f));
    float W = std::min(dlg_.width, w.w - 32), bh = 0;
    if (!dlg_.body.empty()) ui.g.MeasureText(dlg_.body, 13.5f, DWRITE_FONT_WEIGHT_NORMAL, W - 48, &bh);
    float H = 24 + 28 + (bh > 0 ? 8 + bh : 0) + (dlg_.contentH > 0 ? 16 + dlg_.contentH : 0) + 22 + 36 + 22;
    RectF r{ (w.w - W) / 2, (w.h - H) / 2 + 10 * (1 - t), W, H };
    ui.g.SoftShadow(r, 16, ui.pal.shadow, 26);
    ui.g.Glass(r, 16, WithAlpha(ui.pal.popup, 0.80f), ui.pal.popup);
    ui.g.StrokeRound(r, 16, ui.pal.stroke);
    float y = r.y + 24;
    ui.Label("dlg-title", dlg_.title, { r.x + 24, y, W - 48, 28 }, 19, ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    y += 28;
    if (bh > 0) { ui.Label("dlg-body", dlg_.body, { r.x + 24, y + 8, W - 48, bh + 2 }, 13.5f, ui.pal.textDim, DWRITE_FONT_WEIGHT_NORMAL, Align::Left, true); y += 8 + bh; }
    if (dlg_.contentH > 0 && dlg_.content) { dlg_.content({ r.x + 24, y + 16, W - 48, dlg_.contentH }); y += 16 + dlg_.contentH; }
    y += 22;
    float x = r.r() - 24;
    int hit = -1, n = (int)dlg_.buttons.size();
    std::vector<RectF> br(n);
    for (int i = n - 1; i >= 0; --i) {
        float bw = std::max(92.f, ui.g.MeasureText(dlg_.buttons[i].text, 13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD) + 34);
        x -= bw; br[i] = { x, y, bw, 36 }; x -= 10;
    }
    for (int i = 0; i < n; ++i)
        if (ui.Button(MakeId("dlgb", i), br[i], dlg_.buttons[i].text, dlg_.buttons[i].style)) hit = i;
    if (dlgOpen_ && menu_.empty()) {
        // Enter never confirms something destructive by itself.
        if (ui.kEnter && n && dlg_.buttons.back().style != BtnStyle::Danger) hit = n - 1;
        if (ui.kEsc && !ui.TextFocused()) { dlgOpen_ = false; if (auto fn = dlg_.onDismiss) fn(); }
        else if (hit >= 0) { auto fn = dlg_.buttons[hit].fn; dlgOpen_ = false; ui.BlurText(); if (fn) fn(); }
        if (!dlgOpen_) needFrame = true;
    }
    ui.g.SetOpacity(1);
    ui.EndOverlay();
}

// ---- Messages --------------------------------------------------------------

void Shell::Toast(const std::wstring& text, wchar_t icon, const std::wstring& action, std::function<void()> fn, double secs) {
    toast_.text = text; toast_.icon = icon; toast_.action = action; toast_.fn = std::move(fn);
    toast_.until = ui.time + secs;
    WakeIn(secs);
    needFrame = true;
    Access::Announce(text);
}

void Shell::DrawToast(const RectF& w) {
    bool on = ui.time < toast_.until;
    float t = ui.Anim(MakeId("toast"), on ? 1.f : 0.f, 14.f);
    if (on) WakeIn(toast_.until - ui.time);
    if (t <= 0.01f || toast_.text.empty()) return;
    float aw = toast_.action.empty() ? 0 : ui.g.MeasureText(toast_.action, 13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD) + 28;
    float maxT = w.w - 80 - aw, th = 0;
    float tw = std::min(ui.g.MeasureText(toast_.text, 13.f, DWRITE_FONT_WEIGHT_NORMAL, std::min(maxT, 460.f), &th), maxT);
    float ic = toast_.icon ? 28.f : 0.f, W = tw + ic + 34 + aw, H = std::max(42.f, th + 24);
    RectF r{ (w.w - W) / 2, w.b() - toastBottom - H + 14 * (1 - t), W, H };
    ui.BeginOverlay();
    if (on) ui.BlockRect(r);
    ui.g.SetOpacity(t);
    ui.g.SoftShadow(r, 12, ui.pal.shadow, 14);
    ui.g.Glass(r, 12, WithAlpha(ui.pal.popup, 0.70f), ui.pal.popup);
    ui.g.StrokeRound(r, 12, ui.pal.stroke);
    if (toast_.icon) ui.g.Icon(toast_.icon, { r.x + 14, r.y, 20, r.h }, 15, ui.pal.accentText);
    ui.g.Text(toast_.text, { r.x + 17 + ic, r.y + (r.h - th) / 2, tw + 4, th + 2 }, 13.f, ui.pal.text, DWRITE_FONT_WEIGHT_NORMAL, Align::Left, false, true);
    ui.AccText(MakeId("toast"), r, toast_.text);
    if (aw > 0 && ui.Button(MakeId("toast-a"), { r.r() - aw - 6, r.y + (r.h - 30) / 2, aw, 30 }, toast_.action, BtnStyle::Subtle)) {
        toast_.until = 0;
        if (auto f = toast_.fn) f();
    }
    ui.g.SetOpacity(1);
    ui.EndOverlay();
}

void Shell::Osd(const std::wstring& text, wchar_t icon, float level) {
    osd_.text = text; osd_.icon = icon; osd_.level = level; osd_.until = ui.time + 0.9;
    WakeIn(0.9);
    needFrame = true;
}

void Shell::DrawOsd(const RectF& w) {
    bool on = ui.time < osd_.until;
    float t = ui.Anim(MakeId("osd"), on ? 1.f : 0.f, 16.f);
    if (on) WakeIn(osd_.until - ui.time);
    if (t <= 0.01f) return;
    float tw = ui.g.MeasureText(osd_.text, 15.f, DWRITE_FONT_WEIGHT_SEMI_BOLD), lv = osd_.level >= 0 ? 110.f : 0.f;
    float W = tw + (osd_.icon ? 30 : 0) + (lv > 0 ? lv + 12 : 0) + 36;
    RectF r{ (w.w - W) / 2, 56 - 8 * (1 - t), W, 42 };
    ui.g.SetOpacity(t);
    ui.g.Glass(r, 21, Rgba(0x18191C, 0.50f), Rgba(0x202125, 0.92f));
    float x = r.x + 18;
    if (osd_.icon) { ui.g.Icon(osd_.icon, { x, r.y, 20, r.h }, 16, Rgba(0xFFFFFF)); x += 30; }
    if (lv > 0) {
        ui.g.FillRound({ x, r.y + 19, lv, 4 }, 2, Rgba(0xFFFFFF, 0.25f));
        ui.g.FillRound({ x, r.y + 19, std::max(4.f, lv * Clamp01(osd_.level)), 4 }, 2, Rgba(0xFFFFFF));
        x += lv + 12;
    }
    ui.g.Text(osd_.text, { x, r.y, tw + 6, r.h }, 15.f, Rgba(0xFFFFFF), DWRITE_FONT_WEIGHT_SEMI_BOLD);
    ui.g.SetOpacity(1);
}

// ---- Scroll ----------------------------------------------------------------

float ScrollArea::Begin(Id id, const RectF& r) {
    Ui& ui = shell.ui;
    id_ = id; view = r;
    float maxS = std::max(0.f, content - r.h);
    if (ui.Hover(r) && ui.wheel != 0) { target -= ui.wheel * 96; ui.wheel = 0; }
    RectF bar{ r.r() - 12, r.y, 12, r.h };
    float th = content > 0 ? std::max(36.f, r.h * r.h / content) : 0;
    if (!ui.mouseDown) grab_ = -1;
    if (maxS > 0) {
        float ty = r.y + (r.h - th) * (cur_ / maxS);
        if (ui.Hover(bar) && ui.pressed) grab_ = ui.my >= ty && ui.my < ty + th ? ui.my - ty : th / 2;
        if (grab_ >= 0) target = (ui.my - grab_ - r.y) / std::max(1.f, r.h - th) * maxS;
    }
    target = std::clamp(target, 0.f, maxS);
    if (grab_ >= 0) ui.AnimSet(id, target);
    cur_ = ui.Anim(id, target, 18.f);
    if (fabsf(cur_ - target) < 0.4f) { cur_ = target; ui.AnimSet(id, target); }
    ui.g.PushClip(r);
    ui.SetHitClip(grab_ >= 0 ? RectF{ r.x, r.y, 0, r.h } : r);   // dragging the bar must not touch the content
    return cur_;
}

void ScrollArea::End(float contentH) {
    Ui& ui = shell.ui;
    content = contentH;
    if (ui.keyTab || ui.keyShiftTab)
        if (const RectF* f = ui.FocusRect(); f && f->x >= view.x && f->r() <= view.r() + 1 && f->h < view.h)
            ScrollTo(f->y - view.y + cur_ - 12, f->b() - view.y + cur_ + 12);
    ui.ClearHitClip();
    ui.g.PopClip();
    float maxS = content - view.h;
    if (maxS > 1) {
        RectF bar{ view.r() - 12, view.y, 12, view.h };
        float h = ui.Anim(id_ ^ 0x77, ui.Hover(bar) || grab_ >= 0 ? 1.f : ui.Hover(view) ? 0.45f : 0.f, 12.f);
        float th = std::max(36.f, view.h * view.h / content), bw = 3 + 3 * h;
        if (h > 0) ui.g.FillRound({ view.r() - bw - 3, view.y + (view.h - th) * std::clamp(cur_ / maxS, 0.f, 1.f), bw, th }, bw / 2, WithAlpha(ui.pal.text, 0.12f + 0.30f * h));
    }
    if (target > std::max(0.f, maxS)) shell.needFrame = true;
}

void ScrollArea::ScrollTo(float y0, float y1) {
    if (y0 < target) target = y0;
    else if (y1 > target + view.h) target = y1 - view.h;
    shell.needFrame = true;
}

// ---- Forms -----------------------------------------------------------------

void Form::Title(const std::wstring& t) {
    shell.ui.Label("form", t, { x + 2, y, w, 24 }, 14.f, shell.ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    y += 32;
}
void Form::Begin(int rows, float rowH) {
    rowH_ = rowH; i_ = 0;
    shell.ui.Card({ x, y, w, rows * rowH }, 12);
}
RectF Form::Row(const std::wstring& title, const std::wstring& desc, float cw, wchar_t icon) {
    Ui& ui = shell.ui;
    if (i_++ > 0) ui.g.Line(x + 16, y, x + w - 16, y, ui.pal.stroke);
    float tx = x + 18;
    if (icon) { ui.g.Icon(icon, { tx, y, 20, rowH_ }, 16, ui.pal.textDim); tx += 34; }
    cw = std::min(cw, w * 0.62f);
    float tw = x + w - 18 - cw - 14 - tx;
    if (desc.empty()) ui.g.Text(title, { tx, y, tw, rowH_ }, 13.5f, ui.pal.text);
    else {
        ui.g.Text(title, { tx, y + rowH_ / 2 - 19, tw, 19 }, 13.5f, ui.pal.text);
        ui.g.Text(desc, { tx, y + rowH_ / 2 + 1, tw, 17 }, 12.f, ui.pal.textFaint);
    }
    ui.AccText(MakeId(title, 77), { tx, y, tw, rowH_ }, desc.empty() ? title : title + L". " + desc);
    RectF c{ x + w - 18 - cw, y + (rowH_ - 34) / 2, cw, 34 };
    y += rowH_;
    return c;
}
void Form::Text(const std::wstring& t) {
    float h = 0;
    shell.ui.g.MeasureText(t, 12.5f, DWRITE_FONT_WEIGHT_NORMAL, w - 4, &h);
    shell.ui.Label("form-t", t, { x + 2, y, w - 4, h + 2 }, 12.5f, shell.ui.pal.textFaint, DWRITE_FONT_WEIGHT_NORMAL, Align::Left, true);
    y += h + 14;
}

static uint32_t HsvRgb(float h, float s, float v) {
    auto f = [&](float n) { float k = fmodf(n + h / 60.f, 6.f); return v - v * s * std::max(0.f, std::min({ k, 4 - k, 1.f })); };
    return ((uint32_t)(f(5) * 255 + .5f) << 16) | ((uint32_t)(f(3) * 255 + .5f) << 8) | (uint32_t)(f(1) * 255 + .5f);
}

static void PickAccent() {
    static float hue, sat;
    uint32_t c = shell.AccentRgb();
    float r = ((c >> 16) & 255) / 255.f, g = ((c >> 8) & 255) / 255.f, b = (c & 255) / 255.f, mx = std::max({ r, g, b }), d = mx - std::min({ r, g, b });
    hue = d <= 0 ? 0 : mx == r ? 60 * fmodf((g - b) / d + 6, 6) : mx == g ? 60 * ((b - r) / d + 2) : 60 * ((r - g) / d + 4);
    sat = mx > 0 ? d / mx : 0;
    std::wstring before = Settings::Get(L"accent", L"app");
    DialogSpec s;
    s.title = T("accent.custom"); s.contentH = 96; s.width = 400;
    s.content = [](const RectF& q) {
        Ui& ui = shell.ui;
        const int n = 48;
        for (int i = 0; i < n; ++i) ui.g.FillRect({ q.x + q.w * i / n, q.y + 4, q.w / n + 0.6f, 12 }, Rgba(HsvRgb(360.f * i / n, 0.75f, 0.95f)));
        bool ch = ui.Slider(MakeId("hue"), { q.x, q.y + 18, q.w, 22 }, hue, 0, 359, T("accent.hue"), nullptr, 0.02f);
        ui.g.FillRoundGradient({ q.x, q.y + 56, q.w, 12 }, 0, Rgba(HsvRgb(hue, 0, 0.95f)), Rgba(HsvRgb(hue, 1, 0.95f)));
        ch |= ui.Slider(MakeId("sat"), { q.x, q.y + 70, q.w, 22 }, sat, 0, 1, T("accent.sat"), nullptr, 0.05f);
        if (ch) { wchar_t h[10]; swprintf_s(h, L"#%06X", HsvRgb(hue, sat, 0.95f)); Settings::Set(L"accent", h); }
    };
    auto undo = [before] { Settings::Set(L"accent", before); };
    s.buttons = { { T("cancel"), BtnStyle::Secondary, undo }, { T("ok"), BtnStyle::Primary, nullptr } };
    s.onDismiss = undo;
    shell.Dialog(std::move(s));
}

void AppearanceForm(Form& f) {
    Ui& ui = shell.ui;
    f.Title(T("settings.appearance"));
    f.Begin(5);
    {
        RectF c = f.Row(T("settings.theme"), L"", 300, Glyph::Moon);
        std::wstring m = Settings::Get(L"theme", L"auto");
        int sel = m == L"light" ? 1 : m == L"dark" ? 2 : 0;
        if (ui.Segmented(MakeId("theme"), c, { T("settings.theme.auto"), T("settings.theme.light"), T("settings.theme.dark") }, sel))
            shell.SetTheme(sel == 1 ? L"light" : sel == 2 ? L"dark" : L"auto");
    }
    {   // product colour, Windows colour, four fixed ones and a free choice
        struct Sw { const wchar_t* v; uint32_t c; const char* name; };
        const Sw sw[] = { { L"app", shell.darkTarget ? kApp.accentDark : kApp.accentLight, "accent.app" }, { L"windows", SystemAccentRgb(), "accent.windows" },
            { L"#3B82F6", 0x3B82F6, "accent.blue" }, { L"#10B981", 0x10B981, "accent.green" }, { L"#F43F5E", 0xF43F5E, "accent.red" }, { L"#8B8D98", 0x8B8D98, "accent.grey" } };
        std::wstring cur = Settings::Get(L"accent", L"app");
        RectF c = f.Row(T("settings.accent"), L"", 238, Glyph::Color);
        bool found = false;
        for (int i = 0; i < 7; ++i) {
            RectF q{ c.x + i * 34, c.y + 3, 28, 28 };
            bool custom = i == 6, on = custom ? !found : cur == sw[i].v;
            found |= on;
            float h = 0;
            Id id = MakeId("sw", i);
            const std::wstring& name = custom ? T("accent.custom") : T(sw[i].name);
            bool hit = ui.Area(id, q, name, &h, nullptr, nullptr, AccRole::Tab);
            ui.acc.back().selected = on;
            if (ui.Hover(q)) { ui.wantHand = true; ui.ShowTip(id, q, name); }
            float cx = q.x + 14, cy = q.y + 14;
            if (custom) {
                for (int k = 0; k < 24; ++k) ui.g.Arc(cx, cy, 8.5f, k * 15.f, 15.5f, Rgba(HsvRgb(k * 15.f, 0.75f, 0.95f)), 4);
                if (on) ui.g.FillEllipse(cx, cy, 5, 5, Rgba(shell.AccentRgb()));
            } else ui.g.FillEllipse(cx, cy, 10 + h, 10 + h, Rgba(sw[i].c));
            if (on) ui.g.StrokeEllipse(cx, cy, 13.5f, 13.5f, ui.pal.text, 1.6f);
            if (ui.FocusVisible() && ui.Focused() == id) ui.FocusRing(q, 14);
            if (hit) { if (custom) PickAccent(); else Settings::Set(L"accent", sw[i].v); }
        }
    }
    {
        RectF c = f.Row(T("settings.language"), L"", 180, Glyph::Language);
        static const std::vector<I18n::Language> langs = I18n::Available();
        std::wstring cur = Settings::Get(L"language", L"auto"), label = T("settings.language.auto");
        for (auto& l : langs) if (l.code == cur) label = l.name;
        if (ui.Button(MakeId("lang"), c, label, BtnStyle::Secondary, true, Glyph::ChevronDown)) {
            std::vector<MenuItem> v;
            v.push_back({ T("settings.language.auto"), L"", 0, [] { shell.SetLanguage(L"auto"); }, cur == L"auto" });
            for (auto& l : langs) v.push_back({ l.name, L"", 0, [code = l.code] { shell.SetLanguage(code); }, cur == l.code });
            shell.Menu(c.x, c.b() + 4, v, c.w);
        }
    }
    {
        RectF c = f.Row(T("settings.motion"), L"", 300, Glyph::Speed);
        std::wstring m = Settings::Get(L"motion", L"auto");
        int sel = m == L"on" ? 1 : m == L"off" ? 2 : 0;
        if (ui.Segmented(MakeId("motion"), c, { T("settings.motion.auto"), T("settings.motion.on"), T("settings.motion.off") }, sel))
            Settings::Set(L"motion", sel == 1 ? L"on" : sel == 2 ? L"off" : L"auto");
    }
    {
        RectF c = f.Row(T("settings.transparency"), T("settings.transparency.d"), 48, Glyph::Aspect);
        bool v = Settings::GetBool(L"transparency", true);
        if (ui.Toggle(MakeId("transp"), c, v, T("settings.transparency"))) { Settings::SetBool(L"transparency", v); shell.ApplyBackdrop(); }
    }
    f.End();
}

void AboutForm(Form& f, const std::vector<Notice>& notices) {
    Ui& ui = shell.ui;
    auto open = [](const std::wstring& p) { ShellExecuteW(nullptr, L"open", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL); };
    f.Title(T("settings.about"));
    f.Begin(2);
    RectF c = f.Row(std::wstring(kApp.name) + L" " + kApp.version + (*kApp.channel ? L" " : L"") + kApp.channel, T("about.line"), 150);
    if (ui.Button(MakeId("data"), c, T("about.data"))) open(AppDataDir());
    c = f.Row(T("keys.title"), T("keys.hint"), 150);
    if (ui.Button(MakeId("keys"), c, T("keys.show"))) shell.ShowShortcuts();
    f.End();
    if (notices.empty()) return;
    f.Title(T("about.licences"));
    f.Begin((int)notices.size() + 1, 44);
    for (auto& n : notices) {
        RectF r = f.Row(n.name + L"  " + n.version, L"", 240);
        ui.g.Text(n.licence, r, 12.5f, ui.pal.textDim, DWRITE_FONT_WEIGHT_NORMAL, Align::Right);
    }
    RectF r = f.Row(T("about.fulltexts"), L"", 150);
    std::wstring dir = ExeDir() + L"\\licences";
    if (ui.Button(MakeId("lic"), r.inset(1), T("open"), BtnStyle::Secondary, IsDirectory(dir))) open(dir);
    f.End();
}

int EmptyState(const RectF& r, wchar_t icon, const std::wstring& title, const std::wstring& body, const std::wstring& b1, const std::wstring& b2) {
    Ui& ui = shell.ui;
    float W = std::min(r.w - 40, 460.f), bh = 0;
    ui.g.MeasureText(body, 14.f, DWRITE_FONT_WEIGHT_NORMAL, W, &bh);
    float H = 64 + 20 + 32 + 8 + bh + (b1.empty() ? 0 : 24 + 40), y = r.y + std::max(0.f, (r.h - H) / 2), cx = r.x + r.w / 2;
    ui.g.FillEllipse(cx, y + 32, 32, 32, WithAlpha(ui.pal.accent, 0.16f));
    ui.g.Icon(icon, { cx - 32, y, 64, 64 }, 26, ui.pal.accentText);
    y += 84;
    ui.Label("es-t", title, { cx - W / 2, y, W, 32 }, 22, ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD, Align::Center);
    y += 40;
    ui.Label("es-b", body, { cx - W / 2, y, W, bh + 2 }, 14.f, ui.pal.textDim, DWRITE_FONT_WEIGHT_NORMAL, Align::Center, true);
    y += bh + 24;
    if (b1.empty()) return 0;
    int res = 0;
    float w1 = ui.g.MeasureText(b1, 13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD) + 40, w2 = b2.empty() ? 0 : ui.g.MeasureText(b2, 13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD) + 40;
    float x = cx - (w1 + (w2 > 0 ? w2 + 10 : 0)) / 2;
    if (ui.Button(MakeId("es-1"), { x, y, w1, 40 }, b1, BtnStyle::Primary)) res = 1;
    if (w2 > 0 && ui.Button(MakeId("es-2"), { x + w1 + 10, y, w2, 40 }, b2)) res = 2;
    return res;
}

// ---- Folder browsing -------------------------------------------------------

bool FolderPath(float x, float y, float W, float size, const std::wstring& top, const std::vector<std::wstring>& roots, std::wstring& at, bool button) {
    Ui& ui = shell.ui; Gfx& g = ui.g;
    const auto wt = DWRITE_FONT_WEIGHT_SEMI_BOLD;
    const float H = size * 1.5f, sep = 26;
    struct Crumb { std::wstring name, path; };
    std::vector<Crumb> c;
    for (std::wstring p = at; !FolderTop(roots, p); p = FolderUp(roots, p)) c.insert(c.begin(), { FileNameOf(p), p });
    c.insert(c.begin(), { top, L"" });
    std::wstring go; bool hit = false;
    if (button && c.size() > 1) {
        if (ui.IconButton(MakeId("fp-up"), { x - 6, y + (H - 32) / 2, 34, 32 }, Glyph::Back, ui.pal.text, true, T("back"), 14)) { go = c[c.size() - 2].path; hit = true; }
        x += 36; W -= 36;
    }
    auto width = [&] { float w = sep * (c.size() - 1); for (auto& q : c) w += g.MeasureText(q.name, size, wt); return w; };
    // Too long: the folders in the middle become "…", which goes to the deepest of them.
    for (bool dots = false; c.size() > (dots ? 3u : 2u) && width() > W; dots = true) {
        if (dots) c.erase(c.begin() + 1);
        c[1].name = L"…";
    }
    for (size_t i = 0; i < c.size(); ++i) {
        bool last = i + 1 == c.size();
        float w = std::min(g.MeasureText(c[i].name, size, wt) + 2, std::max(20.f, W));
        RectF r{ x, y, w, H };
        if (last) ui.Label("fp-at", c[i].name, r, size, ui.pal.text, wt);
        else {
            float h = 0; Id id = MakeId("fp", i);
            if (ui.Area(id, r, c[i].name, &h)) { go = c[i].path; hit = true; }
            if (ui.Hover(r)) ui.wantHand = true;
            g.Text(c[i].name, r, size, LerpColor(ui.pal.textFaint, ui.pal.text, h), wt);
            if (ui.FocusVisible() && ui.Focused() == id) ui.FocusRing(r, 6);
            g.Icon(Glyph::ChevronRight, { r.r(), y + 1, sep, H }, size * 0.5f, ui.pal.textFaint);
        }
        x += w + sep; W -= w + sep;
    }
    if (hit) at = go;
    return hit;
}

float FolderGrid(const std::vector<SubFolder>& v, float x, float y, float W, const RectF& clip, const FolderGridLook& k,
                 const std::function<ID2D1Bitmap*(size_t, bool*)>& cover, const std::function<std::wstring(size_t)>& count, std::wstring& open, int& menu) {
    Ui& ui = shell.ui; Gfx& g = ui.g;
    int cols = std::max(2, (int)((W + k.gap) / (k.minW + k.gap))), rows = ((int)v.size() + cols - 1) / cols;
    float cw = (W - k.gap * (cols - 1)) / cols, ch = cw * k.aspect, rowH = ch + 62;
    int first = std::max(0, (int)((clip.y - y) / rowH)), last = std::min(rows, (int)((clip.b() - y) / rowH) + 1);
    for (int i = first * cols; i < std::min((int)v.size(), last * cols); ++i) {
        const SubFolder& f = v[i];
        RectF c{ x + (i % cols) * (cw + k.gap), y + (i / cols) * rowH, cw, ch }, all{ c.x, c.y, c.w, c.h + 46 };
        std::wstring n = count(f.files.size());
        float h = 0; bool ctx = false; Id id = MakeId(f.path, 21);
        if (ui.Area(id, all, f.name + L", " + n, &h, &ctx)) open = f.path;
        if (ctx) menu = i;
        if (ui.Hover(all)) ui.wantHand = true;
        // A folder: tab and back in a tint of the accent, with its first item in front.
        D2D1_COLOR_F back = LerpColor(ui.pal.surfaceHi, ui.pal.accent, 0.30f + 0.25f * h);
        g.FillRound({ c.x, c.y, c.w * 0.42f, 30 }, 9, back);
        g.FillRound({ c.x, c.y + 9, c.w, c.h - 9 }, 12, back);
        RectF p{ c.x, c.y + 18 + 5 * h, c.w, c.h - 18 - 5 * h };
        g.FillRound(p, 12, ui.pal.surfaceHi);
        bool failed = f.files.empty();
        ID2D1Bitmap* b = failed ? nullptr : cover(f.cover, &failed);
        if (b) g.DrawBitmap(b, p, ui.Appear(MakeId(f.path, 22)), true, 12);
        else if (failed) g.Icon(k.icon, p, 26, ui.pal.textFaint);
        RectF t{ c.x + 8, c.b() - 38, 34, 30 };
        g.FillRound(t, 8, Rgba(0x000000, 0.62f));
        g.Icon(Glyph::Folder, t, 15, Rgba(0xFFFFFF));
        if (ui.FocusVisible() && ui.Focused() == id) ui.FocusRing(c, 12);
        g.Text(f.name, { c.x + 2, c.b() + 8, c.w - 4, 20 }, 13.5f, ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        g.Text(n, { c.x + 2, c.b() + 28, c.w - 4, 18 }, 12.f, ui.pal.textFaint);
    }
    return y + rows * rowH;
}

void FoldersMenu(float x, float y, const std::vector<std::wstring>& folders, std::function<void()> add, std::function<void()> rescan, std::function<void(std::wstring)> remove) {
    std::vector<MenuItem> v{ { T("folder.add"), L"", Glyph::Add, add }, { T("folder.rescan"), L"F5", Glyph::Refresh, rescan, false, !folders.empty() } };
    if (!folders.empty()) v.push_back(MenuItem::Sep());
    for (auto& f : folders) {
        MenuItem m{ f, L"", Glyph::Folder };
        m.sub = { { T("open"), L"", Glyph::OpenIn, [f] { ShellExecuteW(nullptr, L"open", f.c_str(), nullptr, nullptr, SW_SHOWNORMAL); } }, { T("remove"), L"", Glyph::Delete, [remove, f] { remove(f); } } };
        v.push_back(m);
    }
    shell.Menu(x, y, v, 240);
}

// ---- Side menu -------------------------------------------------------------

SideBar::SideBar(ScrollArea& s, const RectF& r) : s_(s), r_(r), wide_(r.w > 100) {
    Ui& ui = shell.ui; Gfx& g = ui.g;
    g.FillRect(r, WithAlpha(ui.pal.surface, 0.55f)); g.FillRect({ r.r() - 1, 0, 1, r.h }, ui.pal.stroke);
    if (wide_) g.Text(kApp.name, { 20, 0, 180, kCap }, 13.5f, ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    RectF v{ r.x, kCap + 4, r.w, r.h - kCap - 4 };
    y0_ = y_ = v.y - s.Begin(MakeId("side"), v);
}

// The selected item's highlight glides to it, and its accent line stretches on the way.
void SideBar::End(float pad) {
    Ui& ui = shell.ui; Gfx& g = ui.g;
    float shown = ui.Anim(MakeId("side-sel-a"), sel_ >= 0 ? 1.f : 0.f, 14.f);
    if (sel_ >= 0 && shown < 0.02f) ui.AnimSet(MakeId("side-sel-y"), sel_);   // appear in place, not from elsewhere
    float y = ui.Anim(MakeId("side-sel-y"), sel_ >= 0 ? sel_ : ui.Peek(MakeId("side-sel-y")), 15.f);
    if (shown > 0.01f) {
        RectF q{ 8, y, r_.w - 17, 36 };
        float stretch = std::min(18.f, std::abs((sel_ >= 0 ? sel_ : y) - y) * 0.35f);
        g.FillRound(q, 8, WithAlpha(ui.pal.text, 0.07f * shown));
        g.FillRound({ q.x, q.y + 10 - stretch / 2, 3, (16 + stretch) * shown }, 1.5f, ui.pal.accent);
    }
    s_.End(y_ - y0_ + pad);
}

bool SideBar::Item(uint64_t salt, const std::wstring& label, wchar_t icon, bool on, bool* ctx, const std::wstring& count) {
    Ui& ui = shell.ui; Gfx& g = ui.g;
    RectF q{ 8, y_, r_.w - 17, 36 }; float h = 0; Id id = MakeId(label, 77 + salt);
    bool hit = ui.Area(id, q, label, &h, ctx, nullptr, AccRole::Tab);
    ui.acc.back().selected = on;
    if (ui.Hover(q)) { ui.wantHand = true; if (!wide_) ui.ShowTip(id, q, label); }
    float a = ui.Anim(id + 9, on ? 1.f : 0.f, 16.f);
    if (on) sel_ = q.y;
    g.FillRound(q, 8, WithAlpha(ui.pal.text, 0.07f * h * (1 - a)));
    g.Icon(icon, { q.x + (wide_ ? 8.f : 0.f), q.y, wide_ ? 28.f : q.w, q.h }, 15.5f, LerpColor(ui.pal.textDim, ui.pal.accentText, a));
    float cw = count.empty() ? 0 : g.MeasureText(count, 12) + 14;
    if (wide_) g.Text(label, { q.x + 44, q.y, q.w - 50 - cw, q.h }, 13.5f, LerpColor(ui.pal.textDim, ui.pal.text, std::max(a, h)), on ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
    if (wide_ && cw) g.Text(count, { q.r() - cw - 4, q.y, cw, q.h }, 12, ui.pal.textFaint, DWRITE_FONT_WEIGHT_NORMAL, Align::Center);
    if (ui.FocusVisible() && ui.Focused() == id) ui.FocusRing(q, 8);
    y_ += 38;
    return hit;
}

bool SideBar::Head(const char* key, const char* addTip) {
    Ui& ui = shell.ui;
    y_ += 10;
    if (wide_) ui.Label(key, T(key), { 20, y_, r_.w - 60, 24 }, 11.5f, ui.pal.textFaint, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    else ui.g.FillRect({ 18, y_ + 10, r_.w - 37, 1 }, ui.pal.stroke);
    y_ += 26;
    if (!addTip) return false;
    if (wide_) return ui.IconButton(MakeId(key, 3), { r_.w - 44, y_ - 28, 30, 28 }, Glyph::Add, ui.pal.text, true, T(addTip), 12);
    return Item(990, T(addTip), Glyph::Add, false);
}

void SideBar::Note(const std::wstring& t) {
    if (!wide_) return;
    Ui& ui = shell.ui;
    float h = 0, w = r_.w - 34;
    ui.g.MeasureText(t, 12.5f, DWRITE_FONT_WEIGHT_NORMAL, w, &h);
    ui.g.Text(t, { 20, y_, w, h + 2 }, 12.5f, ui.pal.textFaint, DWRITE_FONT_WEIGHT_NORMAL, Align::Left, false, true);
    y_ += h + 8;
}

// ---- Collections -----------------------------------------------------------

void NewCollection(Collections& c, std::vector<std::wstring> paths, const std::wstring& name, std::function<void(int)> done) {
    shell.Prompt(T("coll.name"), name.empty() ? T("coll.default") : name, T("coll.create"), [&c, paths, done](std::wstring n) { done(c.Create(n, paths)); });
}

MenuItem AddToCollectionMenu(Collections& c, std::vector<std::wstring> paths, std::function<void(int)> done) {
    MenuItem m{ T("coll.add"), L"", Glyph::Library };
    m.sub.push_back({ T("coll.new"), L"", Glyph::Add, [&c, paths, done] { NewCollection(c, paths, paths.size() == 1 && IsDirectory(paths[0]) ? FileNameOf(paths[0]) : L"", done); } });
    if (c.all.size() > 1) m.sub.push_back(MenuItem::Sep());
    for (auto& k : c.all) if (k.id != Collections::kFav) m.sub.push_back({ k.name, L"", 0, [&c, paths, done, id = k.id] {
        auto* q = c.Find(id);
        if (!q) return;
        size_t n = c.Add(id, paths);
        shell.Toast(TF(n ? "coll.added" : "coll.already", { c.Find(id)->name }), Glyph::Library);
        if (n) done(id);
    } });
    return m;
}

std::vector<MenuItem> CollectionMenu(Collections& c, int id, std::function<void()> gone) {
    return { { T("coll.rename"), L"", Glyph::Edit, [&c, id] { if (auto* k = c.Find(id)) shell.Prompt(T("coll.name"), k->name, T("save"), [&c, id](std::wstring n) { c.Rename(id, n); }); } }, MenuItem::Sep(),
        { T("coll.delete"), L"", Glyph::Delete, [&c, id, gone] { if (auto* k = c.Find(id)) shell.Confirm(TF("coll.delete.t", { k->name }), T("coll.delete.d"), T("delete"), true, [&c, id, gone] { c.Delete(id); gone(); }); } } };
}

void CollectionItems(SideBar& b, Collections& c, int on, std::function<void(int)> go, std::function<void()> gone) {
    if (b.Head("coll.head", "coll.new")) NewCollection(c, {}, L"", go);
    int to = 0;
    for (auto& k : c.all) if (k.id != Collections::kFav) {
        bool ctx = false;
        if (b.Item(1000 + k.id, k.name, Glyph::Library, on == k.id, &ctx)) to = k.id;
        if (ctx) shell.Menu(shell.ui.mx, shell.ui.my, CollectionMenu(c, k.id, gone), 200);
    }
    if (c.all.size() < 2) b.Note(T("coll.none"));
    if (to) go(to);
}

float CollectionTools(Collections& c, int id, float right, float y, const Files::Filter& files, std::function<void()> changed, std::function<void()> gone) {
    Ui& ui = shell.ui;
    if (id != Collections::kFav) {
        right -= 36;
        if (ui.IconButton(MakeId("coll-more"), { right, y, 36, 34 }, Glyph::More, ui.pal.text, true, T("coll.more"), 15)) shell.Menu(right - 160, y + 38, CollectionMenu(c, id, gone), 200);
        right -= 8;
    }
    std::wstring l = T("coll.fill");
    float w = ui.g.MeasureText(l, 13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD) + 52;
    RectF r{ right - w, y, w, 34 };
    if (ui.Button(MakeId("coll-add"), r, l, BtnStyle::Primary, true, Glyph::Add)) shell.Menu(r.r() - 220, r.b() + 4, {
        { T("coll.files"), L"", Glyph::OpenFile, [&c, id, files, changed] { auto v = Files::PickFiles({ files }); if (c.Add(id, v)) changed(); } },
        { T("coll.folder"), L"", Glyph::Folder, [&c, id, changed] { auto d = Files::PickFolder(T("coll.folder")); if (!d.empty() && c.Add(id, { d })) changed(); } } }, 220);
    return r.x;
}

float MissingNote(Collections& c, int id, const std::vector<std::wstring>& missing, float x, float y, float W, std::function<void()> changed) {
    if (missing.empty()) return y;
    Ui& ui = shell.ui;
    ui.Card({ x, y, W, 56 }, 12);
    ui.Label("coll.missing", TN("coll.missing", missing.size()), { x + 18, y + 10, W - 160, 42 }, 13, ui.pal.textDim, DWRITE_FONT_WEIGHT_NORMAL, Align::Left, true);
    if (ui.Button(MakeId("coll-miss"), { x + W - 122, y + 11, 110, 34 }, T("coll.missing.remove"), BtnStyle::Secondary)) { c.Remove(id, missing); changed(); }
    return y + 72;
}

bool HeartBadge(Collections& c, const std::wstring& path, const RectF& card, float hover) {
    bool fav = c.Has(Collections::kFav, path);
    Ui& ui = shell.ui;
    Id id = MakeId(path, 41);
    float a = std::max(ui.Anim(id, fav ? 1.f : 0.f, 16.f), hover);
    if (a < 0.02f) return false;
    RectF r{ card.r() - 36, card.y + 6, 30, 30 };
    ui.g.FillEllipse(r.x + 15, r.y + 15, 14, 14, Rgba(0x000000, 0.5f * a));
    ui.g.Icon(fav ? Glyph::HeartFill : Glyph::Heart, r, 14, fav ? Rgba(0xFF5C7A, a) : Rgba(0xFFFFFF, a));
    // Outside the Tab order: the keyboard has the same command in the card's menu.
    if (!ui.Area(id + 1, r, T(fav ? "fav.remove" : "fav.add"), nullptr, nullptr, nullptr, AccRole::Button, false)) return false;
    if (fav) c.Remove(Collections::kFav, { path }); else c.Add(Collections::kFav, { path });
    return true;
}
