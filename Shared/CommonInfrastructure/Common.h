#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <d3d11.h>
#include <dxgi1_3.h>
#include <d2d1_1.h>
#include <d2d1_1helper.h>
#include <dwrite.h>
#include <dcomp.h>

#include <string>
#include <string_view>
#include <vector>
#include <functional>
#include <memory>
#include <mutex>
#include <atomic>
#include <thread>
#include <cmath>
#include <cstdint>
#include <algorithm>
#include <deque>
#include <condition_variable>

using Microsoft::WRL::ComPtr;

// Private window messages.
constexpr UINT WM_APP_UITASK = WM_APP + 1;   // run queued closures on the UI thread

// Identity of each product. Every executable defines its own `kApp`.
struct AppInfo {
    const wchar_t* id;            // no spaces: window class, mutex, AppUserModelID
    const wchar_t* name;
    const wchar_t* version;
    uint32_t accentDark, accentLight;
    float w, h, minW, minH;       // initial and minimum size (DIPs)
    bool overlay;                 // draws above a child video window (needs real blur)
    const wchar_t* channel = L""; // "beta" while it is not a stable version
};
extern const AppInfo kApp;

struct RectF {
    float x = 0, y = 0, w = 0, h = 0;
    float r() const { return x + w; }
    float b() const { return y + h; }
    bool contains(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; }
    RectF inset(float d) const { return { x + d, y + d, w - 2 * d, h - 2 * d }; }
    D2D1_RECT_F d2d() const { return D2D1::RectF(x, y, x + w, y + h); }
};

inline float Clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }
inline float Lerp(float a, float b, float t) { return a + (b - a) * t; }
inline D2D1_COLOR_F Rgba(uint32_t rgb, float a = 1.f) {
    return D2D1::ColorF(((rgb >> 16) & 255) / 255.f, ((rgb >> 8) & 255) / 255.f, (rgb & 255) / 255.f, a);
}
inline D2D1_COLOR_F LerpColor(const D2D1_COLOR_F& a, const D2D1_COLOR_F& b, float t) {
    return { Lerp(a.r, b.r, t), Lerp(a.g, b.g, t), Lerp(a.b, b.b, t), Lerp(a.a, b.a, t) };
}
inline D2D1_COLOR_F WithAlpha(D2D1_COLOR_F c, float a) { c.a *= a; return c; }

std::wstring FormatBytes(uint64_t bytes);
std::wstring FormatTime(int64_t ms);                 // 1:05, 12:34, 1:02:03
std::wstring Utf8ToWide(const std::string& s);
std::string WideToUtf8(const std::wstring& s);
std::wstring ToLower(std::wstring s);
std::wstring FileNameOf(const std::wstring& path);    // without folder
std::wstring StemOf(const std::wstring& path);        // without folder and extension
std::wstring ExtOf(const std::wstring& path);         // lower case, without dot
std::wstring FileUrlToPath(const std::wstring& url);  // empty if not a file:// URL
std::wstring KnownFolder(const GUID& id);
std::wstring AppDataDir();                            // %LOCALAPPDATA%\<product> (created), or --data-dir
void SetAppDataDir(const std::wstring& dir);            // tests and portable use
bool IsDirectory(const std::wstring& path);
bool FileExists(const std::wstring& path);
int CompareNatural(const std::wstring& a, const std::wstring& b);   // "2" before "10", like Explorer
std::wstring ExeDir();
bool MachineWide(const std::wstring& path);           // inside Program Files: for everyone on this computer
bool IsElevated();                                     // running with administrator rights
DWORD WindowsBuild();

// Runs closures on the UI thread (implemented by the window).
namespace Host {
    void Post(std::function<void()> fn);
    void Invalidate();
    HWND Window();
}
