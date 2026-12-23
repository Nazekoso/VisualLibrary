#pragma once
#include "Gfx.h"
#include "Theme.h"
#include <unordered_map>

using Id = uint64_t;
inline Id MakeId(const char* s, uint64_t salt = 0) {
    uint64_t h = 1469598103934665603ull ^ (salt * 0x9E3779B97F4A7C15ull);
    for (; *s; ++s) { h ^= (uint8_t)*s; h *= 1099511628211ull; }
    return h;
}
inline Id MakeId(const std::wstring& s, uint64_t salt = 0) {
    uint64_t h = 1469598103934665603ull ^ (salt * 0x9E3779B97F4A7C15ull);
    for (wchar_t c : s) { h ^= (uint16_t)c; h *= 1099511628211ull; }
    return h;
}

// Segoe Fluent Icons / MDL2 glyphs (present in both fonts).
namespace Glyph {
    constexpr wchar_t Delete = 0xE74D, Check = 0xE73E, Error = 0xEA39, Warning = 0xE7BA, Sun = 0xE706, Moon = 0xE708,
        Refresh = 0xE72C, Folder = 0xE8B7, Minimize = 0xE921, Maximize = 0xE922, Restore = 0xE923, Close = 0xE8BB,
        Gear = 0xE713, Info = 0xE946, Cancel = 0xE711, Play = 0xF5B0, Pause = 0xF8AE, Stop = 0xE71A, Prev = 0xF8AC,
        Next = 0xF8AD, Volume0 = 0xE992, Volume1 = 0xE993, Volume2 = 0xE994, Volume3 = 0xE995, Mute = 0xE74F,
        FullScreen = 0xE740, ExitFullScreen = 0xE73F, Subtitles = 0xE7F0, Audio = 0xE8D6, Speed = 0xEC4A, Video = 0xE714,
        Library = 0xE8F1, OpenFile = 0xE8E5, Globe = 0xE774, Home = 0xE80F, Back = 0xE72B, ChevronRight = 0xE76C,
        ChevronLeft = 0xE76B, ChevronDown = 0xE70D, ChevronUp = 0xE70E, Add = 0xE710, Remove = 0xE738, Shuffle = 0xE8B1,
        RepeatAll = 0xE8EE, RepeatOne = 0xE8ED, List = 0xE8FD, Search = 0xE721, Sort = 0xE8CB, More = 0xE712, Up = 0xE74A,
        Down = 0xE74B, Picture = 0xE91B, Equalizer = 0xE9E9, Sync = 0xE895, Undo = 0xE7A7, Redo = 0xE7A6, Crop = 0xE7A8, Perspective = 0xE809, Sparkle = 0xF4A5, Eye = 0xE7B3, ZoomIn = 0xE8A3, ZoomOut = 0xE71F, Rotate = 0xE7AD,
        RotateLeft = 0xE80C, History = 0xE81C, Album = 0xE93C, Playlist = 0xE90B, Rewind = 0xEB9E, Forward = 0xEB9D,
        Language = 0xF2B7, Speaker = 0xE7F5, Link = 0xE71B, Aspect = 0xE799, Clear = 0xE894, Edit = 0xE70F, Save = 0xE74E,
        Download = 0xE896, Color = 0xE790, Shield = 0xEA18, Heart = 0xEB51, HeartFill = 0xEB52, Person = 0xE77B, Tag = 0xE8EC,
        Calendar = 0xE787, Copy = 0xE8C8, Grid = 0xF0E2, Repair = 0xE90F, Queue = 0xE8FD, Mini = 0xE9A6,
        Slideshow = 0xE786, OpenIn = 0xE8A7, Pin = 0xE718, Film = 0xE8B2, Music = 0xE8D6, Clock = 0xE823, Fit = 0xE9A6, Lyrics = 0xE720;
}

enum class BtnStyle { Primary, Secondary, Subtle, Danger };

// Accessibility description of one widget, rebuilt every frame and exposed to UI Automation by Access.cpp.
enum class AccRole { Button, CheckBox, Text, Tab, Edit, Slider };
struct AccNode {
    Id id = 0;
    AccRole role = AccRole::Text;
    std::wstring name, help, text;      // text: readable value (edits and sliders)
    RectF rect;
    float value = 0, vmin = 0, vmax = 0;
    bool enabled = true, focusable = false, toggled = false, selected = false, offscreen = false;
};

// Immediate-mode UI: widgets are drawn and hit-tested in one pass; animation state lives in a map keyed by Id.
class Ui {
public:
    explicit Ui(Gfx& g) : g(g) {}
    Gfx& g;
    Palette pal{};
    float dark = 1.f;               // 0 light .. 1 dark (animated)
    float dt = 0.016f;
    double time = 0;
    HWND hwnd = nullptr;            // clipboard owner

    // Input (DIPs), filled by the window.
    float mx = -1, my = -1;
    bool mouseDown = false, pressed = false, released = false, dblClick = false, midPressed = false;
    float wheel = 0;
    bool keyTab = false, keyShiftTab = false, keyActivate = false;
    bool wantHand = false, wantIBeam = false;
    bool rightPressed = false;      // right button released this frame (context menus)
    bool shift = false, ctrl = false;
    std::wstring chars;
    bool kBack = false, kDel = false, kLeft = false, kRight = false, kHome = false, kEnd = false, kEnter = false,
         kEsc = false, kSelAll = false, kUp = false, kDown = false, kCopy = false, kCut = false;
    float motion = 1.f;             // 0 = no animations (snap)

    void BeginFrame();
    void EndFrame();                // draws tooltips; consumes one-frame input
    bool Animating() const { return animating_; }
    void KeepAnimating() { animating_ = true; }

    float Anim(Id id, float target, float speed = 14.f);   // approaches target; snaps on first use
    void AnimSet(Id id, float v) { anims_[id] = v; }
    // 0..1 progress that starts at 0 the first time it is asked for after AnimSet(id, 0); for entrances.
    float Appear(Id id, float speed = 12.f) { if (!anims_.count(id)) anims_[id] = 0; return Anim(id, 1.f, speed); }
    float Peek(Id id) const { auto it = anims_.find(id); return it == anims_.end() ? 1.f : it->second; }   // without advancing it
    // Entrance of the k-th thing on a page, from the page's Appear progress: each one a moment after the one before.
    static float Stagger(float in, int k) { float d = 0.05f * (float)std::min(k, 12); float e = std::clamp((in - d) / (1 - d), 0.f, 1.f); return e * e * (3 - 2 * e); }

    bool Hover(const RectF& r) const { return r.contains(mx, my) && hitClip_.contains(mx, my) && !Blocked(); }
    // Overlays register their rect; next frame, widgets outside an overlay do not see the pointer there.
    void BlockRect(const RectF& r) { blockNext_.push_back(r); }
    void BeginOverlay() { overlay_ = true; }
    void EndOverlay() { overlay_ = false; }
    bool PointerInBlock() const { for (auto& b : block_) if (b.contains(mx, my)) return true; return false; }
    // A modal (dialog, menu) blocks even other overlays, such as an app's floating player bar.
    bool Blocked() const { return PointerInBlock() && (!overlay_ || (modal_ && !inModal_)); }
    void Modal() { modalNext_ = true; }
    void InModal(bool on) { inModal_ = on; }
    void SetHitClip(const RectF& r) { hitClip_ = r; }
    void ClearHitClip() { hitClip_ = { -1e6f, -1e6f, 2e6f, 2e6f }; }

    // Widgets. Return true when activated this frame.
    bool Button(Id id, const RectF& r, const std::wstring& label, BtnStyle st = BtnStyle::Secondary, bool enabled = true, wchar_t icon = 0);
    bool IconButton(Id id, const RectF& r, wchar_t icon, D2D1_COLOR_F color, bool enabled = true, const std::wstring& tip = L"", float size = 15.f, bool on = false);
    bool RoundPrimary(Id id, float cx, float cy, float rad, wchar_t icon, const std::wstring& tip, float size = 18.f);
    // Hit area without drawing: hover 0..1 in *h, right click in *ctx, double click in *dbl.
    bool Area(Id id, const RectF& r, const std::wstring& name, float* h = nullptr, bool* ctx = nullptr, bool* dbl = nullptr, AccRole role = AccRole::Button, bool focusable = true);
    void Indeterminate(const RectF& r, D2D1_COLOR_F c);
    void ProgressBar(const RectF& r, float frac, D2D1_COLOR_F c);   // real progress only
    void Spinner(float cx, float cy, float rad, D2D1_COLOR_F c, float w = 2.5f);
    void Card(const RectF& r, float rad = 12.f, float hover = 0.f);
    void Pill(const RectF& r, const std::wstring& text, D2D1_COLOR_F c);
    // Returns true while the value changes. `hoverFrac` receives the pointer position (0..1) or -1. `text` is its spoken value.
    bool Slider(Id id, const RectF& r, float& v, float vmin, float vmax, const std::wstring& name, float* hoverFrac = nullptr,
                float keyStep = 0.05f, float trackH = 4.f, const std::wstring& text = L"");
    bool VSlider(Id id, const RectF& r, float& v, float vmin, float vmax, const std::wstring& name, const std::wstring& text);
    // Fine control: a scale that slides under a fixed mark. `units` turns the value into the number shown. Drag, wheel, arrows; double click for zero.
    bool Dial(Id id, const RectF& r, float& v, float vmin, float vmax, float units, const std::wstring& name, const std::wstring& unit);
    bool Dragging(Id id) const { return active_ == id && mouseDown; }
    bool Toggle(Id id, const RectF& r, bool& v, const std::wstring& name);
    bool Segmented(Id id, const RectF& r, const std::vector<std::wstring>& items, int& sel);
    bool TextBox(Id id, const RectF& r, std::wstring& text, const std::wstring& placeholder, wchar_t icon = 0);   // true on Enter
    bool TextFocused() const { return textFocus_ != 0; }
    bool TextFocused(Id id) const { return textFocus_ == id; }
    void FocusText(Id id, bool selectAll = false) { textFocus_ = id; focus_ = id; caret_ = -1; anchor_ = selectAll ? 0 : -1; }
    void BlurText() { textFocus_ = 0; }

    // Keyboard focus: widgets register in draw order; Tab cycles.
    bool Focusable(Id id, const RectF& r);   // true if this widget shows keyboard focus
    bool FocusActivated(Id id) { return (focus_ == id && keyActivate) || invoke_ == id; }
    void FocusRing(const RectF& r, float rad);
    Id Focused() const { return focus_; }
    bool FocusVisible() const { return focusVisible_ && focus_ != 0; }
    const RectF* FocusRect() const { return focusRectValid_ ? &focusRect_ : nullptr; }
    void SetFocus(Id id, bool visible) { focus_ = id; if (visible) focusVisible_ = true; }
    void ClearFocus() { focus_ = 0; focusVisible_ = false; }
    void RequestInvoke(Id id) { invoke_ = id; }
    void RequestValue(Id id, float v) { valueId_ = id; valueNew_ = v; }
    void RequestText(Id id, const std::wstring& s) { textId_ = id; textNew_ = s; }

    std::vector<AccNode> acc;                // accessibility tree of the current frame
    AccNode& AccAdd(Id id, AccRole role, const std::wstring& name, const RectF& r, bool enabled = true);
    void AccHelp(const std::wstring& help) { if (!acc.empty()) acc.back().help = help; }
    void AccText(Id id, const RectF& r, const std::wstring& text) { AccAdd(id, AccRole::Text, text, r); }
    // Drawn and announced text in one call.
    void Label(const char* id, const std::wstring& s, const RectF& r, float size, D2D1_COLOR_F c, DWRITE_FONT_WEIGHT w = DWRITE_FONT_WEIGHT_NORMAL,
               Align a = Align::Left, bool wrap = false) { g.Text(s, r, size, c, w, a, !wrap, wrap); AccText(MakeId(id, MakeId(s)), r, s); }

    void ShowTip(Id id, const RectF& anchor, const std::wstring& text) { tips_.push_back({ id ^ 0x3131, anchor, text }); }

private:
    struct Tip { Id id; RectF anchor; std::wstring text; bool show = true; };
    void Tooltip(const Tip& t);
    std::vector<Tip> tips_;
    std::unordered_map<Id, Tip> tipState_;
    RectF focusRect_{};
    std::vector<RectF> block_, blockNext_;
    bool overlay_ = false, modal_ = false, modalNext_ = false, inModal_ = false;
    Id textFocus_ = 0;
    int caret_ = 0, anchor_ = -1;            // selection = [anchor_, caret_] when anchor_ >= 0
    float textScroll_ = 0, dialX_ = 0;
    double caretTime_ = 0;
    bool focusRectValid_ = false;
    Id invoke_ = 0, valueId_ = 0, textId_ = 0;
    float valueNew_ = 0;
    std::wstring textNew_;
    std::unordered_map<Id, float> anims_;
    std::unordered_map<Id, double> ripples_;   // when each button was last pressed
    float Ripple(Id id, bool start);           // 0..1 progress of the press wave, -1 when none
    bool animating_ = false;
    RectF hitClip_{ -1e6f, -1e6f, 2e6f, 2e6f };
    Id active_ = 0, focus_ = 0;
    std::vector<Id> focusOrder_, lastFocusOrder_;
    bool focusVisible_ = false;
};
