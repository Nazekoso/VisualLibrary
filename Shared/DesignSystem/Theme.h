#pragma once
#include "../CommonInfrastructure/Common.h"

// One palette per theme; the UI lerps between them so theme switches animate.
struct Palette {
    D2D1_COLOR_F base;        // window tint over the system backdrop
    D2D1_COLOR_F baseOpaque;  // used when no system backdrop is available
    D2D1_COLOR_F surface;     // cards and controls
    D2D1_COLOR_F surfaceHi;   // hovered
    D2D1_COLOR_F stroke;      // hairline borders
    D2D1_COLOR_F text, textDim, textFaint;
    D2D1_COLOR_F accent;      // fills
    D2D1_COLOR_F accentText;  // accent used as text or thin lines: always readable on the base
    D2D1_COLOR_F onAccent;
    D2D1_COLOR_F ok, warn, err;
    D2D1_COLOR_F shadow;
    D2D1_COLOR_F popup;       // menus, dialogs, tooltips
};

inline Palette DarkPalette() {
    Palette p{};
    p.base = Rgba(0x111214, 0.78f);
    p.baseOpaque = Rgba(0x17181B);
    p.surface = Rgba(0xFFFFFF, 0.055f);
    p.surfaceHi = Rgba(0xFFFFFF, 0.10f);
    p.stroke = Rgba(0xFFFFFF, 0.085f);
    p.text = Rgba(0xF5F5F6);
    p.textDim = Rgba(0xC4C6CB);
    p.textFaint = Rgba(0x9A9DA6);
    p.ok = Rgba(0x5DD39E); p.warn = Rgba(0xF2BD5B); p.err = Rgba(0xFF7A7A);
    p.shadow = Rgba(0x000000, 0.42f);
    p.popup = Rgba(0x242529, 0.985f);
    return p;
}

inline Palette LightPalette() {
    Palette p{};
    p.base = Rgba(0xF7F7F8, 0.80f);
    p.baseOpaque = Rgba(0xF4F4F5);
    p.surface = Rgba(0xFFFFFF, 0.70f);
    p.surfaceHi = Rgba(0xFFFFFF, 0.98f);
    p.stroke = Rgba(0x15161A, 0.10f);
    p.text = Rgba(0x17181B);
    p.textDim = Rgba(0x43464D);
    p.textFaint = Rgba(0x63666F);
    p.ok = Rgba(0x0F7B4B); p.warn = Rgba(0x8F5B00); p.err = Rgba(0xC02B34);
    p.shadow = Rgba(0x17181B, 0.14f);
    p.popup = Rgba(0xFCFCFD, 0.99f);
    return p;
}

inline Palette LerpPalette(const Palette& a, const Palette& b, float t) {
    Palette p{};
    const D2D1_COLOR_F* pa = &a.base; const D2D1_COLOR_F* pb = &b.base; D2D1_COLOR_F* pp = &p.base;
    for (size_t i = 0; i < sizeof(Palette) / sizeof(D2D1_COLOR_F); ++i) pp[i] = LerpColor(pa[i], pb[i], t);
    return p;
}

// WCAG relative luminance and contrast ratio.
inline float Luminance(const D2D1_COLOR_F& c) {
    auto f = [](float v) { return v <= 0.04045f ? v / 12.92f : powf((v + 0.055f) / 1.055f, 2.4f); };
    return 0.2126f * f(c.r) + 0.7152f * f(c.g) + 0.0722f * f(c.b);
}
inline float Contrast(const D2D1_COLOR_F& a, const D2D1_COLOR_F& b) {
    float x = Luminance(a), y = Luminance(b);
    return (std::max(x, y) + 0.05f) / (std::min(x, y) + 0.05f);
}
// Moves `c` towards white or black until it reaches `ratio` against `bg`.
inline D2D1_COLOR_F Readable(D2D1_COLOR_F c, const D2D1_COLOR_F& bg, float ratio) {
    D2D1_COLOR_F to = Luminance(bg) < 0.18f ? Rgba(0xFFFFFF) : Rgba(0x000000), o = c;
    for (int i = 1; i <= 20 && Contrast(c, bg) < ratio; ++i) c = LerpColor(o, to, i / 20.f);
    return c;
}

// Fills any accent so that its text and the controls painted on it stay legible.
inline void ApplyAccent(Palette& p, uint32_t rgb) {
    D2D1_COLOR_F a = Rgba(rgb), bg = p.baseOpaque;
    p.accent = Readable(a, bg, 2.4f);
    p.accentText = Readable(a, bg, 4.5f);
    p.onAccent = Contrast(p.accent, Rgba(0xFFFFFF)) >= 3.6f ? Rgba(0xFFFFFF) : Rgba(0x101114);
}

// Read-only queries of the user's Windows preferences.
inline bool SystemPrefersDark() {
    DWORD v = 1, sz = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &sz) == ERROR_SUCCESS)
        return v == 0;
    return false;
}
inline uint32_t SystemAccentRgb() {
    DWORD v = 0, sz = sizeof(v);   // stored as 0xAABBGGRR
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent", L"AccentColorMenu",
                     RRF_RT_REG_DWORD, nullptr, &v, &sz) == ERROR_SUCCESS)
        return ((v & 0xFF) << 16) | (v & 0xFF00) | ((v >> 16) & 0xFF);
    return 0x0078D4;
}
