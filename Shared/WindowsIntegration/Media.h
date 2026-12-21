#pragma once
#include "../CommonInfrastructure/Common.h"

// Windows media integration shared by the two players: system media controls (flyout, lock screen, media keys),
// taskbar buttons with progress, and the notification-area icon.
struct MediaState {
    bool any = false, playing = false, video = false, canNext = false, canPrev = false;
    std::wstring title, artist, album;
    int64_t posMs = 0, lenMs = 0;
    std::shared_ptr<std::vector<uint8_t>> cover;   // encoded picture, optional
};
struct MediaActions { std::function<void()> play, pause, stop, next, prev; std::function<void(int64_t)> seek; };

namespace MediaKeys {
    void Init(HWND h, MediaActions a);
    void Update(const MediaState& s);
    bool Message(UINT m, WPARAM w);        // forward window messages (taskbar buttons); true if handled
    void Shutdown();
}

namespace Tray {
    void Show(HWND h, const std::wstring& tip, bool on);
    void Notify(const std::wstring& title, const std::wstring& text, HBITMAP cover);   // takes ownership of `cover`
    constexpr UINT kMessage = WM_APP + 20; // lParam low word: WM_LBUTTONUP, WM_CONTEXTMENU...
}
