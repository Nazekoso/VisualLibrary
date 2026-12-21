#include <unknwn.h>
#include "Media.h"
#include "../Localization/I18n.h"
#include <systemmediatransportcontrolsinterop.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.h>
#include <winrt/Windows.Storage.Streams.h>

using namespace winrt::Windows::Media;
namespace wf = winrt::Windows::Foundation;

namespace {
SystemMediaTransportControls g_smtc{ nullptr };
winrt::event_token g_btn{}, g_pos{};
MediaActions g_act;
MediaState g_last;
bool g_first = true;

ComPtr<ITaskbarList3> g_tb;
HWND g_hwnd = nullptr;
UINT g_created = 0;
HICON g_icons[4] = {};    // prev, play, pause, next
bool g_added = false;
int g_key = -1;
enum { kPrev = 40001, kPlay = 40002, kNext = 40003 };

// White, alpha-masked icon from a Segoe Fluent / MDL2 glyph.
HICON GlyphIcon(wchar_t glyph, int px) {
    BITMAPINFO bi{};
    bi.bmiHeader = { sizeof(BITMAPINFOHEADER), px, -px, 1, 32, BI_RGB };
    void* bits = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP color = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!color) { DeleteDC(dc); return nullptr; }
    HGDIOBJ old = SelectObject(dc, color);
    HFONT f = CreateFontW(-px * 3 / 4, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, WindowsBuild() >= 22000 ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets");
    HGDIOBJ oldF = SelectObject(dc, f);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    RECT rc{ 0, 0, px, px };
    DrawTextW(dc, &glyph, 1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    GdiFlush();
    auto* p = (uint32_t*)bits;
    for (int i = 0; i < px * px; ++i) { uint32_t a = p[i] & 0xFF; p[i] = a * 0x01010101u; }   // coverage -> premultiplied white
    SelectObject(dc, oldF); DeleteObject(f);
    SelectObject(dc, old); DeleteDC(dc);
    HBITMAP mask = CreateBitmap(px, px, 1, 1, nullptr);
    ICONINFO ii{ TRUE, 0, 0, mask, color };
    HICON ic = CreateIconIndirect(&ii);
    DeleteObject(mask); DeleteObject(color);
    return ic;
}

void Buttons(const MediaState& s, bool add) {
    THUMBBUTTON b[3]{};
    const char* tips[] = { "media.prev", s.playing ? "media.pause" : "media.play", "media.next" };
    HICON ic[] = { g_icons[0], s.playing ? g_icons[2] : g_icons[1], g_icons[3] };
    bool on[] = { s.any && s.canPrev, s.any, s.any && s.canNext };
    for (int i = 0; i < 3; ++i) {
        b[i].dwMask = THB_ICON | THB_TOOLTIP | THB_FLAGS;
        b[i].iId = kPrev + i; b[i].hIcon = ic[i];
        wcsncpy_s(b[i].szTip, T(tips[i]).c_str(), _TRUNCATE);
        b[i].dwFlags = on[i] ? THBF_ENABLED : THBF_DISABLED;
    }
    if (add) g_added = SUCCEEDED(g_tb->ThumbBarAddButtons(g_hwnd, 3, b));
    else g_tb->ThumbBarUpdateButtons(g_hwnd, 3, b);
}

void InitTaskbar() {
    if (!g_tb && FAILED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&g_tb)))) return;
    if (FAILED(g_tb->HrInit())) { g_tb.Reset(); return; }
    int px = GetSystemMetricsForDpi(SM_CXSMICON, GetDpiForWindow(g_hwnd));
    const wchar_t gl[4] = { 0xE892, 0xE768, 0xE769, 0xE893 };
    for (int i = 0; i < 4; ++i) { if (g_icons[i]) DestroyIcon(g_icons[i]); g_icons[i] = GlyphIcon(gl[i], px); }
    Buttons(g_last, true);
    g_key = -1;
}
void Call(const std::function<void()>& f) { if (f) f(); }
}

namespace MediaKeys {

void Init(HWND hwnd, MediaActions a) {
    g_hwnd = hwnd; g_act = std::move(a);
    g_created = RegisterWindowMessageW(L"TaskbarButtonCreated");
    ChangeWindowMessageFilterEx(hwnd, g_created, MSGFLT_ALLOW, nullptr);
    try {
        auto interop = winrt::get_activation_factory<SystemMediaTransportControls, ISystemMediaTransportControlsInterop>();
        winrt::check_hresult(interop->GetForWindow(hwnd, winrt::guid_of<SystemMediaTransportControls>(), winrt::put_abi(g_smtc)));
        g_smtc.IsPlayEnabled(true); g_smtc.IsPauseEnabled(true); g_smtc.IsStopEnabled(true);
        g_smtc.IsEnabled(false);
        g_btn = g_smtc.ButtonPressed([](auto&&, SystemMediaTransportControlsButtonPressedEventArgs const& e) {
            Host::Post([b = e.Button()] {   // raised on a worker thread
                switch (b) {
                case SystemMediaTransportControlsButton::Play: Call(g_act.play); break;
                case SystemMediaTransportControlsButton::Pause: Call(g_act.pause); break;
                case SystemMediaTransportControlsButton::Stop: Call(g_act.stop); break;
                case SystemMediaTransportControlsButton::Next: Call(g_act.next); break;
                case SystemMediaTransportControlsButton::Previous: Call(g_act.prev); break;
                default: break;
                }
            });
        });
        g_pos = g_smtc.PlaybackPositionChangeRequested([](auto&&, PlaybackPositionChangeRequestedEventArgs const& e) {
            int64_t ms = std::chrono::duration_cast<std::chrono::milliseconds>(e.RequestedPlaybackPosition()).count();
            Host::Post([ms] { if (g_act.seek) g_act.seek(ms); });
        });
    } catch (winrt::hresult_error const&) { g_smtc = nullptr; }   // media keys still arrive as WM_APPCOMMAND
}

void Update(const MediaState& s) {
    if (g_smtc) try {
        bool meta = g_first || s.any != g_last.any || s.title != g_last.title || s.artist != g_last.artist || s.album != g_last.album || s.cover != g_last.cover;
        g_smtc.IsEnabled(s.any);
        if (s.any) {
            g_smtc.IsNextEnabled(s.canNext); g_smtc.IsPreviousEnabled(s.canPrev);
            g_smtc.PlaybackStatus(s.playing ? MediaPlaybackStatus::Playing : MediaPlaybackStatus::Paused);
            if (meta) {
                auto u = g_smtc.DisplayUpdater();
                u.ClearAll();
                u.Type(s.video ? MediaPlaybackType::Video : MediaPlaybackType::Music);
                if (s.video) u.VideoProperties().Title(s.title);
                else { u.MusicProperties().Title(s.title); u.MusicProperties().Artist(s.artist); u.MusicProperties().AlbumTitle(s.album); }
                if (s.cover && !s.cover->empty()) {
                    namespace ss = winrt::Windows::Storage::Streams;
                    ss::InMemoryRandomAccessStream st;
                    ss::DataWriter w(st);
                    w.WriteBytes(winrt::array_view<const uint8_t>(s.cover->data(), s.cover->data() + s.cover->size()));
                    auto op = w.StoreAsync();
                    op.Completed([st, u, w](auto&&, auto&&) {   // never blocks the UI thread
                        try { w.DetachStream(); u.Thumbnail(ss::RandomAccessStreamReference::CreateFromStream(st)); u.Update(); } catch (winrt::hresult_error const&) {}
                    });
                }
                u.Update();
            }
            using namespace std::chrono;
            SystemMediaTransportControlsTimelineProperties tl;
            tl.StartTime(wf::TimeSpan{ 0 }); tl.MinSeekTime(wf::TimeSpan{ 0 });
            tl.EndTime(duration_cast<wf::TimeSpan>(milliseconds(std::max<int64_t>(0, s.lenMs)))); tl.MaxSeekTime(tl.EndTime());
            tl.Position(duration_cast<wf::TimeSpan>(milliseconds(std::max<int64_t>(0, s.posMs))));
            g_smtc.UpdateTimelineProperties(tl);
        }
    } catch (winrt::hresult_error const&) {}
    g_first = false;
    g_last = s;
    if (!g_tb || !g_added) return;
    int key = (s.any ? 1 : 0) | (s.playing ? 2 : 0) | (s.canNext ? 4 : 0) | (s.canPrev ? 8 : 0);
    if (key != g_key) { g_key = key; Buttons(s, false); }
    if (!s.any || s.lenMs <= 0) g_tb->SetProgressState(g_hwnd, TBPF_NOPROGRESS);
    else {
        g_tb->SetProgressState(g_hwnd, s.playing ? TBPF_NORMAL : TBPF_PAUSED);
        g_tb->SetProgressValue(g_hwnd, (ULONGLONG)std::clamp<int64_t>(s.posMs, 0, s.lenMs), (ULONGLONG)s.lenMs);
    }
}

bool Message(UINT m, WPARAM w) {
    if (g_created && m == g_created) { InitTaskbar(); return true; }
    if (m == WM_COMMAND && HIWORD(w) == THBN_CLICKED) {
        switch (LOWORD(w)) {
        case kPrev: Call(g_act.prev); return true;
        case kPlay: Call(g_last.playing ? g_act.pause : g_act.play); return true;
        case kNext: Call(g_act.next); return true;
        }
    }
    return false;
}

void Shutdown() {
    if (g_smtc) try { g_smtc.ButtonPressed(g_btn); g_smtc.PlaybackPositionChangeRequested(g_pos); g_smtc.IsEnabled(false); } catch (winrt::hresult_error const&) {}
    g_smtc = nullptr;
    g_tb.Reset();
    for (auto& i : g_icons) if (i) { DestroyIcon(i); i = nullptr; }
}
}

namespace Tray {
static NOTIFYICONDATAW g_nid{};
static bool g_on = false;

void Show(HWND h, const std::wstring& tip, bool on) {
    g_nid.cbSize = sizeof(g_nid); g_nid.hWnd = h; g_nid.uID = 1;
    if (!on) { if (g_on) Shell_NotifyIconW(NIM_DELETE, &g_nid); g_on = false; return; }
    g_nid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE | NIF_SHOWTIP;
    g_nid.uCallbackMessage = kMessage;
    g_nid.hIcon = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED);
    wcsncpy_s(g_nid.szTip, tip.c_str(), _TRUNCATE);
    Shell_NotifyIconW(g_on ? NIM_MODIFY : NIM_ADD, &g_nid);
    if (!g_on) { g_nid.uVersion = NOTIFYICON_VERSION_4; Shell_NotifyIconW(NIM_SETVERSION, &g_nid); }
    g_on = true;
}

void Notify(const std::wstring& title, const std::wstring& text, HBITMAP cover) {
    if (g_on) {
        NOTIFYICONDATAW n = g_nid;
        n.uFlags = NIF_INFO;
        wcsncpy_s(n.szInfoTitle, title.c_str(), _TRUNCATE);
        wcsncpy_s(n.szInfo, text.empty() ? L" " : text.c_str(), _TRUNCATE);
        n.dwInfoFlags = NIIF_NOSOUND | NIIF_RESPECT_QUIET_TIME;
        HICON ic = nullptr;
        if (cover) {
            HBITMAP mask = CreateBitmap(256, 256, 1, 1, nullptr);
            ICONINFO ii{ TRUE, 0, 0, mask, cover };
            ic = CreateIconIndirect(&ii);
            DeleteObject(mask);
            if (ic) { n.dwInfoFlags |= NIIF_USER | NIIF_LARGE_ICON; n.hBalloonIcon = ic; }
        }
        Shell_NotifyIconW(NIM_MODIFY, &n);
        if (ic) DestroyIcon(ic);
    }
    if (cover) DeleteObject(cover);
}
}
