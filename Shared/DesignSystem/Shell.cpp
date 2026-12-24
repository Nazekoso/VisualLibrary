// Window, frame loop, caption, input routing and single instance shared by the four products.
#include "Shell.h"
#include <dwmapi.h>
#include <windowsx.h>
#include <shellapi.h>
#include <dbt.h>
#include <dispatcherqueue.h>
#include <shellscalingapi.h>

Shell shell;
static std::vector<std::wstring> g_opened; static ULONGLONG g_openAt = 0;   // the last files opened from outside

namespace {
constexpr ULONG_PTR kCopyDataOpen = 0x564C4231;   // 'VLB1'
constexpr UINT_PTR kWakeTimer = 1;
std::mutex g_qMutex;
std::deque<std::function<void()>> g_posted;
}

namespace Host {
void Post(std::function<void()> fn) {
    { std::lock_guard l(g_qMutex); g_posted.push_back(std::move(fn)); }
    if (shell.hwnd) PostMessageW(shell.hwnd, WM_APP_UITASK, 0, 0);
}
void Invalidate() { shell.needFrame = true; }
HWND Window() { return shell.hwnd; }
}

void Shell::MarkInput() { lastInput = ui.time; needFrame = true; }

RectF Shell::Client() const {
    RECT rc; GetClientRect(hwnd, &rc);
    return { 0, 0, D(rc.right), D(rc.bottom) };
}

void Shell::SetTitle(const std::wstring& t) { SetWindowTextW(hwnd, t.empty() ? kApp.name : (t + L" - " + kApp.name).c_str()); }

void Shell::WakeIn(double s) {
    double at = ui.time + s;
    if (wakeAt_ > ui.time && wakeAt_ <= at) return;
    wakeAt_ = at;
    SetTimer(hwnd, kWakeTimer, (UINT)std::max(10.0, s * 1000 + 5), nullptr);
}

uint32_t Shell::AccentRgb() const {
    if (accentOverride) return accentOverride;
    std::wstring a = Settings::Get(L"accent", L"app");
    if (a == L"windows") return SystemAccentRgb();
    if (a.size() == 7 && a[0] == L'#') return (uint32_t)wcstoul(a.c_str() + 1, nullptr, 16) & 0xFFFFFF;
    return darkTarget || forceDark ? kApp.accentDark : kApp.accentLight;
}

void Shell::ApplyBackdrop() {
    BOOL dark = darkTarget || forceDark;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    DWORD build = WindowsBuild();
    if (build >= 22000) {
        int corner = fullscreen ? 1 : 2;
        DwmSetWindowAttribute(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &corner, sizeof(corner));
    }
    bool want = Settings::GetBool(L"transparency", true) && !fullscreen;
    backdrop = false;
    if (build >= 22621) {
        int type = want ? 3 : 1;   // acrylic / none
        if (SUCCEEDED(DwmSetWindowAttribute(hwnd, 38 /* DWMWA_SYSTEMBACKDROP_TYPE */, &type, sizeof(type)))) backdrop = want;
    }
    MARGINS m{ 0, 0, 0, 0 };
    if (backdrop && !gfx.Overlay()) {   // with video the frame stays closed, or black areas would show the desktop
        RECT rc; GetClientRect(hwnd, &rc);
        int strip = (int)(kCap * dpi / 96.f);   // no glass under the caption: DWM would draw its own buttons there
        m = MARGINS{ 0, 0, 0, std::max(1, (int)(rc.bottom - strip)) };
    }
    DwmExtendFrameIntoClientArea(hwnd, &m);
    needFrame = true;
}

void Shell::SetTheme(const std::wstring& mode) {
    Settings::Set(L"theme", mode);
    darkTarget = mode == L"dark" || (mode != L"light" && SystemPrefersDark());
    ApplyBackdrop();
}

void Shell::SetLanguage(const std::wstring& code) {
    Settings::Set(L"language", code);
    I18n::Load(code);
    gfx.SetLocale(I18n::Current());
    app->LanguageChanged();
    needFrame = true;
}

void Shell::SetVideoOverlay(bool on) {
    if (!overlay) return;
    if (on != gfx.Overlay()) {
        gfx.SetOverlay(on);
        ApplyBackdrop();
        needFrame = true;
    }
    SyncOverlay();
}

void Shell::SyncOverlay() {
    if (!overlay) return;
    bool show = gfx.Overlay() && IsWindowVisible(hwnd) && !IsIconic(hwnd);
    if (!show) { ShowWindow(overlay, SW_HIDE); return; }
    RECT rc; GetClientRect(hwnd, &rc);
    POINT p{ 0, 0 }; ClientToScreen(hwnd, &p);
    // Changes of full screen can leave the owner above its own popup: put it back right on top of the window.
    HWND above = GetWindow(hwnd, GW_HWNDPREV);
    while (above && above != overlay && !IsWindowVisible(above)) above = GetWindow(above, GW_HWNDPREV);
    UINT z = above == overlay ? SWP_NOZORDER : 0;
    if (!above) above = GetWindowLongW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST ? HWND_TOPMOST : HWND_TOP;
    SetWindowPos(overlay, above, p.x, p.y, rc.right, rc.bottom, SWP_NOACTIVATE | z | SWP_SHOWWINDOW | SWP_NOOWNERZORDER);
}

void Shell::ToggleFullscreen() {
    HWND h = hwnd;
    CloseMenu();
    if (!fullscreen) {
        GetWindowPlacement(h, &placement_);
        MONITORINFO mi{ sizeof(mi) };
        GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi);
        fullscreen = true;
        SetWindowLongW(h, GWL_STYLE, (GetWindowLongW(h, GWL_STYLE) & ~WS_OVERLAPPEDWINDOW) | WS_POPUP);
        SetWindowPos(h, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    } else {
        fullscreen = false;
        SetWindowLongW(h, GWL_STYLE, (GetWindowLongW(h, GWL_STYLE) & ~WS_POPUP) | WS_OVERLAPPEDWINDOW);
        SetWindowPlacement(h, &placement_);
        SetWindowPos(h, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
    ApplyBackdrop();
    app->Resized();
    SyncOverlay();
    MarkInput();
}

void Shell::Quit() { PostMessageW(hwnd, WM_CLOSE, kCloseForReal, 0); }

void Shell::SetMini(bool on, float w, float h) {
    if (on == mini) return;
    CloseMenu();
    if (on) {
        if (fullscreen) ToggleFullscreen();
        GetWindowPlacement(hwnd, &miniPlacement_);
        if (IsZoomed(hwnd)) ShowWindow(hwnd, SW_RESTORE);
        MONITORINFO mi{ sizeof(mi) };
        GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi);
        int W = (int)(w * dpi / 96), H = (int)(h * dpi / 96), m = (int)(20 * dpi / 96);
        mini = true;
        SetWindowPos(hwnd, HWND_TOPMOST, mi.rcWork.right - W - m, mi.rcWork.bottom - H - m, W, H, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    } else {
        mini = false;
        SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOOWNERZORDER);
        SetWindowPlacement(hwnd, &miniPlacement_);
    }
    app->Resized();
    SyncOverlay();
    MarkInput();
    needFrame = true;
}

void Shell::ShowFromTray() {
    ShowWindow(hwnd, IsIconic(hwnd) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(hwnd);
    needFrame = true;
}

// ---- Frame -----------------------------------------------------------------

void Shell::DrawCaption(const RectF& w) {
    if (fullscreen || mini || !kApp.minW) { capMin_ = capMax_ = capClose_ = {}; return; }
    D2D1_COLOR_F fg = app->DarkCaption() ? Rgba(0xFFFFFF) : ui.pal.text;
    if (!active) fg = WithAlpha(fg, 0.55f);
    ui.g.SetOpacity(captionAlpha);
    float bw = 46, bh = 32;
    capClose_ = { w.r() - bw, 0, bw, bh };
    capMax_ = { w.r() - 2 * bw, 0, bw, bh };
    capMin_ = { w.r() - 3 * bw, 0, bw, bh };
    auto cap = [&](const char* id, const RectF& r, wchar_t glyph, bool hovOverride, bool isClose, const std::wstring& name) {
        bool hov = hovOverride || ui.Hover(r);
        ui.AccAdd(MakeId(id), AccRole::Button, name, r);
        bool focused = ui.Focusable(MakeId(id), r);
        float h = ui.Anim(MakeId(id), hov || focused ? 1.f : 0.f, 22.f);
        ui.g.FillRect(r, isClose ? Rgba(0xC42B1C, h) : WithAlpha(fg, 0.12f * h));
        ui.g.Icon(glyph, r, 10.f, isClose ? LerpColor(fg, Rgba(0xFFFFFF), h) : fg);
        return (hov && ui.released) || ui.FocusActivated(MakeId(id));
    };
    if (cap("capmin", capMin_, Glyph::Minimize, false, false, T("window.minimize"))) PostMessageW(hwnd, WM_SYSCOMMAND, SC_MINIMIZE, 0);
    bool zoomed = IsZoomed(hwnd);
    // Mouse clicks on maximize arrive as WM_NCLBUTTONUP (HTMAXBUTTON, for Snap Layouts); this path is keyboard and Narrator.
    if (cap("capmax", capMax_, zoomed ? Glyph::Restore : Glyph::Maximize, maxHover_, false, T(zoomed ? "window.restore" : "window.maximize")) && !ui.released)
        ShowWindow(hwnd, zoomed ? SW_RESTORE : SW_MAXIMIZE);
    if (cap("capclose", capClose_, Glyph::Close, false, true, T("window.close"))) PostMessageW(hwnd, WM_CLOSE, 0, 0);
    ui.g.SetOpacity(1);
}

void Shell::Frame() {
    if (inFrame_) return;
    inFrame_ = true;
    LARGE_INTEGER now; QueryPerformanceCounter(&now);
    double real = (double)(now.QuadPart - qpcLast_.QuadPart) / qpcFreq_.QuadPart;
    qpcLast_ = now;
    ui.dt = std::clamp((float)real, 0.001f, 0.05f);
    ui.time = (double)now.QuadPart / qpcFreq_.QuadPart;
    if (!gfx.Begin(dpi)) { inFrame_ = false; return; }
    needFrame = false;   // anything drawn below may ask for another frame
    ui.shift = GetKeyState(VK_SHIFT) < 0;
    ui.ctrl = GetKeyState(VK_CONTROL) < 0;
    ui.BeginFrame();
    holes_.swap(holesNext_);
    holesNext_.clear();
    std::wstring motion = Settings::Get(L"motion", L"auto");
    BOOL sys = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &sys, 0);
    ui.motion = motion == L"off" || (motion == L"auto" && !sys) ? 0.f : 1.f;
    ui.dark = ui.Anim(MakeId("theme-t"), darkTarget || forceDark ? 1.f : 0.f, 9.f);
    ui.pal = LerpPalette(LightPalette(), DarkPalette(), ui.dark);
    // The accent also fades, so a change of theme, song or preference never flashes.
    uint32_t a = AccentRgb();
    float ar = ui.Anim(MakeId("acc-r"), ((a >> 16) & 255) / 255.f, 7.f), ag = ui.Anim(MakeId("acc-g"), ((a >> 8) & 255) / 255.f, 7.f),
          ab = ui.Anim(MakeId("acc-b"), (a & 255) / 255.f, 7.f);
    ApplyAccent(ui.pal, ((uint32_t)(ar * 255 + .5f) << 16) | ((uint32_t)(ag * 255 + .5f) << 8) | (uint32_t)(ab * 255 + .5f));

    D2D1_SIZE_F sz = gfx.dc()->GetSize();
    RectF w{ 0, 0, sz.width, sz.height };
    if (app->OwnBackground() || gfx.Overlay()) gfx.Clear(D2D1::ColorF(0, 0, 0, 0));
    else if (!backdrop) gfx.Clear(ui.pal.baseOpaque);
    else {
        gfx.Clear(D2D1::ColorF(0, 0, 0, 0));
        gfx.FillRect({ 0, kCap, w.w, w.h - kCap }, ui.pal.base);
        gfx.FillRect({ 0, 0, w.w, kCap }, ui.pal.baseOpaque);
        gfx.FillRoundGradient({ 0, kCap, w.w, 40 }, 0, WithAlpha(ui.pal.baseOpaque, 0.8f), WithAlpha(ui.pal.baseOpaque, 0.f), false);
    }
    app->Draw(w);
    if (onDraw && !fullscreen && !app->NoNotices()) onDraw(w);
    DrawCaption(w);
    DrawToast(w);
    DrawOsd(w);
    DrawDialog(w);
    DrawMenus(w);
    ui.EndFrame();
    activatingClick = false;
    gfx.End();
    Access::AfterFrame();
    inFrame_ = false;
}

// ---- Window ----------------------------------------------------------------

LRESULT Shell::HitTest(POINT p) {
    ScreenToClient(hwnd, &p);
    RectF c = Client();
    float x = D(p.x), y = D(p.y);
    if (fullscreen) return HTCLIENT;
    if (!IsZoomed(hwnd) && kApp.minW) {
        const float b = 6;
        bool l = x < b, r = x >= c.w - b, t = y < b, bt = y >= c.h - b;
        if (t && l) return HTTOPLEFT;
        if (t && r) return HTTOPRIGHT;
        if (bt && l) return HTBOTTOMLEFT;
        if (bt && r) return HTBOTTOMRIGHT;
        if (l) return HTLEFT;
        if (r) return HTRIGHT;
        if (t) return HTTOP;
        if (bt) return HTBOTTOM;
    }
    if (capMax_.contains(x, y)) return HTMAXBUTTON;   // Windows 11 snap layouts
    if (capMin_.contains(x, y) || capClose_.contains(x, y)) return HTCLIENT;
    if (dlgOpen_ || !menu_.empty()) return HTCLIENT;
    if (y < kCap) {
        for (auto& h : holes_) if (h.contains(x, y)) return HTCLIENT;
        return HTCAPTION;
    }
    return HTCLIENT;
}

static std::vector<std::wstring> DroppedFiles(HDROP d) {
    std::vector<std::wstring> v;
    UINT n = DragQueryFileW(d, 0xFFFFFFFF, nullptr, 0);
    for (UINT i = 0; i < n; ++i) {
        std::wstring s(DragQueryFileW(d, i, nullptr, 0), L'\0');
        DragQueryFileW(d, i, s.data(), (UINT)s.size() + 1);
        v.push_back(s);
    }
    DragFinish(d);
    return v;
}

static void PasteText(HWND hwnd, std::wstring& out) {
    if (!OpenClipboard(hwnd)) return;
    if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
        if (auto* p = (const wchar_t*)GlobalLock(h)) {
            std::wstring s(p, wcsnlen(p, GlobalSize(h) / 2));
            GlobalUnlock(h);
            for (auto& c : s) if (c == L'\r' || c == L'\n' || c == L'\t') c = L' ';
            out += s.substr(0, 4096);
        }
    }
    CloseClipboard();
}

LRESULT CALLBACK ShellWndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (!shell.hwnd || h != shell.hwnd) return DefWindowProcW(h, m, w, l);
    return shell.Proc(m, w, l);
}

LRESULT Shell::Proc(UINT msg, WPARAM wp, LPARAM lp) {
    LRESULT custom = 0;
    if (app->Message(msg, wp, lp, custom)) return custom;
    auto mouse = [&] { ui.mx = D(GET_X_LPARAM(lp)); ui.my = D(GET_Y_LPARAM(lp)); };
    switch (msg) {
    case WM_NCCALCSIZE:
        if (wp) {
            if (IsZoomed(hwnd) && !fullscreen) {
                auto* p = (NCCALCSIZE_PARAMS*)lp;
                UINT d = GetDpiForWindow(hwnd);
                int f = GetSystemMetricsForDpi(SM_CXFRAME, d) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, d);
                int fy = GetSystemMetricsForDpi(SM_CYFRAME, d) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, d);
                p->rgrc[0].left += f; p->rgrc[0].right -= f; p->rgrc[0].top += fy; p->rgrc[0].bottom -= fy;
            }
            return 0;
        }
        break;
    case WM_NCHITTEST: return HitTest({ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) });
    case WM_MOUSEACTIVATE:
        if (LOWORD(lp) == HTCLIENT && GetForegroundWindow() != hwnd) activatingClick = true;
        break;
    case WM_NCMOUSEMOVE: {
        bool h = wp == HTMAXBUTTON;
        if (h != maxHover_) { maxHover_ = h; needFrame = true; }
        if (!trackNc_) { TRACKMOUSEEVENT t{ sizeof(t), TME_LEAVE | TME_NONCLIENT, hwnd, 0 }; TrackMouseEvent(&t); trackNc_ = true; }
        ui.mx = ui.my = -1;
        lastMove = ui.time;
        MarkInput();
        break;
    }
    case WM_NCMOUSELEAVE:
        trackNc_ = false;
        if (maxHover_) { maxHover_ = false; needFrame = true; }
        break;
    case WM_NCLBUTTONDOWN:
        if (wp == HTMAXBUTTON) { maxDown_ = true; return 0; }
        break;
    case WM_NCLBUTTONUP:
        if (wp == HTMAXBUTTON && maxDown_) { maxDown_ = false; ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE); return 0; }
        maxDown_ = false;
        break;
    case WM_MOUSEMOVE: {
        float ox = ui.mx, oy = ui.my;
        mouse();
        maxHover_ = false;
        if (!trackCl_) { TRACKMOUSEEVENT t{ sizeof(t), TME_LEAVE, hwnd, 0 }; TrackMouseEvent(&t); trackCl_ = true; }
        if (fabsf(ox - ui.mx) + fabsf(oy - ui.my) > 0.5f) { lastMove = ui.time; MarkInput(); }   // ignore synthetic same-position moves
        return 0;
    }
    case WM_MOUSELEAVE:
        trackCl_ = false;
        ui.mx = ui.my = -1;
        needFrame = true;
        return 0;
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK:
        mouse(); SetCapture(hwnd); SetFocus(hwnd);
        ui.mouseDown = true; ui.pressed = true; ui.dblClick = msg == WM_LBUTTONDBLCLK;
        MarkInput();
        Frame();             // a fast click must not merge press and release into one frame
        return 0;
    case WM_LBUTTONUP:
        mouse();
        ui.released = ui.mouseDown;
        ui.mouseDown = false;
        ReleaseCapture();
        MarkInput();
        return 0;
    case WM_CAPTURECHANGED: ui.mouseDown = false; needFrame = true; return 0;
    case WM_MBUTTONDOWN: mouse(); ui.midPressed = true; MarkInput(); return 0;
    case WM_RBUTTONUP: mouse(); ui.rightPressed = true; MarkInput(); return 0;
    case WM_XBUTTONUP:
        app->Key(HIWORD(wp) == XBUTTON1 ? VK_BROWSER_BACK : VK_BROWSER_FORWARD, false, false, false);
        MarkInput();
        return TRUE;
    case WM_MOUSEWHEEL: ui.wheel += GET_WHEEL_DELTA_WPARAM(wp) / (float)WHEEL_DELTA; MarkInput(); return 0;
    case WM_CHAR:
        if (ui.TextFocused() && wp >= 32 && wp != 127) { ui.chars.push_back((wchar_t)wp); needFrame = true; }
        else if (wp == L'?' && !dlgOpen_ && kApp.minW) ShowShortcuts();
        return 0;
    case WM_SYSKEYDOWN:
        if (wp == VK_RETURN || wp == VK_LEFT || wp == VK_RIGHT || wp == VK_UP || wp == VK_DOWN) { app->Key((UINT)wp, false, false, true); MarkInput(); return 0; }
        break;
    case WM_SYSCHAR: if (wp == VK_SPACE) break; return 0;
    case WM_KEYDOWN: {
        bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
        MarkInput();
        if (ui.TextFocused()) {
            switch (wp) {
            case VK_BACK: ui.kBack = true; break;
            case VK_DELETE: ui.kDel = true; break;
            case VK_LEFT: ui.kLeft = true; break;
            case VK_RIGHT: ui.kRight = true; break;
            case VK_UP: ui.kUp = true; break;
            case VK_DOWN: ui.kDown = true; break;
            case VK_HOME: ui.kHome = true; break;
            case VK_END: ui.kEnd = true; break;
            case VK_RETURN: ui.kEnter = true; break;
            case VK_ESCAPE: ui.kEsc = true; break;
            case VK_TAB: (shift ? ui.keyShiftTab : ui.keyTab) = true; ui.BlurText(); break;
            case 'A': if (ctrl) ui.kSelAll = true; break;
            case 'C': if (ctrl) ui.kCopy = true; break;
            case 'X': if (ctrl) ui.kCut = true; break;
            case 'V': if (ctrl) PasteText(hwnd, ui.chars); break;
            default: return 0;   // the character arrives as WM_CHAR
            }
            Frame();   // one editing key per frame, so fast typing keeps its order
            return 0;
        }
        if (wp == VK_TAB && !ctrl) { (shift ? ui.keyShiftTab : ui.keyTab) = true; Frame(); return 0; }
        if (!menu_.empty()) {
            switch (wp) {
            case VK_UP: ui.kUp = true; break;
            case VK_DOWN: ui.kDown = true; break;
            case VK_LEFT: ui.kLeft = true; break;
            case VK_RIGHT: ui.kRight = true; break;
            case VK_RETURN: case VK_SPACE: ui.kEnter = true; break;
            case VK_ESCAPE: ui.kEsc = true; break;
            }
            Frame();
            return 0;
        }
        if (ui.FocusVisible()) {
            if (wp == VK_RETURN || wp == VK_SPACE) { ui.keyActivate = true; Frame(); return 0; }
            const AccNode* n = nullptr;
            for (auto& a : ui.acc) if (a.id == ui.Focused()) n = &a;
            if (n && n->role == AccRole::Slider) {
                bool* k = wp == VK_LEFT ? &ui.kLeft : wp == VK_RIGHT ? &ui.kRight : wp == VK_UP ? &ui.kUp : wp == VK_DOWN ? &ui.kDown : nullptr;
                if (k) { *k = true; Frame(); return 0; }
            }
        }
        if (dlgOpen_) {
            if (wp == VK_ESCAPE) ui.kEsc = true;
            if (wp == VK_RETURN) ui.kEnter = true;
            Frame();
            return 0;
        }
        if (wp == VK_F1 && kApp.minW) { if (!dlgOpen_) ShowShortcuts(); return 0; }
        app->Key((UINT)wp, ctrl, shift, false);
        return 0;
    }
    case WM_APPCOMMAND: if (app->Command(GET_APPCOMMAND_LPARAM(lp))) return TRUE; break;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            SetCursor(cursorHidden ? nullptr : LoadCursorW(nullptr, ui.wantHand ? IDC_HAND : ui.wantIBeam ? IDC_IBEAM : IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_ACTIVATE: active = LOWORD(wp) != WA_INACTIVE; if (!active) CloseMenu(); needFrame = true; break;
    case WM_WINDOWPOSCHANGED: { LRESULT r = DefWindowProcW(hwnd, msg, wp, lp); SyncOverlay(); return r; }
    case WM_SHOWWINDOW: needFrame = true; break;
    case WM_SIZE:
        if (wp != SIZE_MINIMIZED) {
            ApplyBackdrop();
            gfx.Resize(LOWORD(lp), HIWORD(lp));
            app->Resized();
            SyncOverlay();
            Frame();   // repaint immediately for smooth live resizing
        }
        return 0;
    case WM_SIZING: if (app->Sizing(wp, (RECT*)lp)) return TRUE; break;
    case WM_GETMINMAXINFO: {
        auto* mm = (MINMAXINFO*)lp;
        mm->ptMinTrackSize = mini ? POINT{ (LONG)(240 * dpi / 96), (LONG)(96 * dpi / 96) } : POINT{ (LONG)(kApp.minW * dpi / 96), (LONG)(kApp.minH * dpi / 96) };
        return 0;
    }
    case WM_DPICHANGED: {
        dpi = (float)HIWORD(wp);
        RECT* r = (RECT*)lp;
        SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        needFrame = true;
        return 0;
    }
    case WM_DISPLAYCHANGE: needFrame = true; break;
    case WM_SETTINGCHANGE: case WM_THEMECHANGED:
        if (Settings::Get(L"theme", L"auto") == L"auto") { bool d = SystemPrefersDark(); if (d != darkTarget) { darkTarget = d; ApplyBackdrop(); } }
        needFrame = true;
        break;
    case WM_DEVICECHANGE: if (wp == DBT_DEVNODES_CHANGED) app->DevicesChanged(); return TRUE;
    case WM_POWERBROADCAST:
        if (wp == PBT_APMSUSPEND) app->Suspend(true);
        else if (wp == PBT_APMRESUMEAUTOMATIC) { app->Suspend(false); needFrame = true; }
        return TRUE;
    case WM_DROPFILES: {
        auto files = DroppedFiles((HDROP)wp);
        SetForegroundWindow(hwnd);
        app->Open(files, GetKeyState(VK_SHIFT) < 0); Assoc::AddRecent(files);
        needFrame = true;
        return 0;
    }
    case WM_COPYDATA: {
        auto* cd = (COPYDATASTRUCT*)lp;
        if (cd->dwData != kCopyDataOpen || (cd->cbData && !cd->lpData) || cd->cbData > (16u << 20)) return FALSE;
        std::wstring all((const wchar_t*)cd->lpData, cd->cbData / sizeof(wchar_t));
        std::vector<std::wstring> v;
        bool enqueue = false;
        for (size_t p = 0; p < all.size();) {
            size_t e = all.find(L'\n', p); if (e == std::wstring::npos) e = all.size();
            std::wstring s = all.substr(p, e - p); p = e + 1;
            if (s == L"--enqueue") enqueue = true; else if (!s.empty() && s.compare(0, 2, L"--") != 0) v.push_back(s);
        }
        // Several files chosen in Explorer arrive one program at a time: what comes within a moment joins the previous ones.
        if (!enqueue && !v.empty()) {
            if (GetTickCount64() - g_openAt < 900) { g_opened.insert(g_opened.end(), v.begin(), v.end()); v = g_opened; } else g_opened = v;
            g_openAt = GetTickCount64();
        }
        Host::Post([this, v, enqueue] { if (!v.empty()) { app->Open(v, enqueue); Assoc::AddRecent(v); } });
        ShowFromTray();
        return TRUE;
    }
    case WM_PAINT: ValidateRect(hwnd, nullptr); needFrame = true; return 0;
    case WM_ERASEBKGND: return 1;
    case WM_TIMER:
        if (wp == kWakeTimer) { KillTimer(hwnd, wp); wakeAt_ = 0; needFrame = true; return 0; }
        break;
    case WM_APP_UITASK: {
        std::deque<std::function<void()>> q;
        { std::lock_guard l(g_qMutex); q.swap(g_posted); }
        for (auto& f : q) f();
        return 0;
    }
    case WM_ENDSESSION: if (wp) app->Shutdown(); return 0;
    case WM_CLOSE:
        quitting = wp == kCloseForReal;
        if (!app->CanClose()) return 0;
        if (!fullscreen && !mini && kApp.minW) {
            WINDOWPLACEMENT p{ sizeof(p) }; GetWindowPlacement(hwnd, &p);
            Settings::SetBool(L"win.max", IsZoomed(hwnd));
            if (!IsZoomed(hwnd) && !IsIconic(hwnd)) {
                RECT r; GetWindowRect(hwnd, &r);
                Settings::SetInt(L"win.x", r.left); Settings::SetInt(L"win.y", r.top);
                Settings::SetInt(L"win.w", r.right - r.left); Settings::SetInt(L"win.h", r.bottom - r.top);
            }
        }
        ShowWindow(hwnd, SW_HIDE);
        if (overlay) ShowWindow(overlay, SW_HIDE);
        DestroyWindow(hwnd);
        return 0;
    case WM_GETOBJECT: { LRESULT r; if (Access::OnGetObject(wp, lp, r)) return r; break; }
    case WM_DESTROY:
        app->Shutdown();
        Access::Shutdown();
        if (onExit) onExit();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// Hands the arguments to a running instance; true if it took them.
static bool ForwardToRunningInstance(const std::wstring& cls, const std::vector<std::wstring>& args) {
    HWND other = nullptr;
    for (int i = 0; i < 20 && !other; ++i) { other = FindWindowW(cls.c_str(), nullptr); if (!other) Sleep(50); }   // it may still be starting
    if (!other) return false;
    std::wstring payload;
    for (auto& a : args) payload += a + L"\n";
    COPYDATASTRUCT cd{ kCopyDataOpen, (DWORD)(payload.size() * sizeof(wchar_t)), payload.data() };
    DWORD pid = 0; GetWindowThreadProcessId(other, &pid);
    AllowSetForegroundWindow(pid);
    DWORD_PTR res = 0;
    return SendMessageTimeoutW(other, WM_COPYDATA, 0, (LPARAM)&cd, SMTO_ABORTIFHUNG, 3000, &res) && res;
}

int Shell::Run(HINSTANCE inst, int show, AppBase* a) {
    app = a;
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    SetErrorMode(SEM_FAILCRITICALERRORS);
    std::vector<std::wstring> files, flags;
    bool enqueue = false;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring dataDir;
    for (int i = 1; argv && i < argc; ++i) {
        std::wstring s = argv[i];
        if (s.compare(0, 11, L"--data-dir=") == 0) dataDir = s.substr(11);
        else if (s == L"--enqueue") enqueue = true;
        else if (s.compare(0, 2, L"--") == 0) flags.push_back(s);
        else {
            std::wstring full(32768, L'\0');
            DWORD n = GetFullPathNameW(s.c_str(), 32768, full.data(), nullptr);
            files.push_back(n ? full.substr(0, n) : s);
        }
    }
    LocalFree(argv);
    if (!dataDir.empty()) SetAppDataDir(dataDir);
    Settings::Load();
    I18n::Load(Settings::Get(L"language", L"auto"));
    SetCurrentProcessExplicitAppUserModelID((std::wstring(L"VisualLibrary.") + kApp.id).c_str());
    // "Open with": Visual Library asks for it right after installing; a copy installed before this existed does it when it opens.
    // A copy that runs without installing does it too when no installed copy is registered. A test profile (--data-dir) leaves Windows alone.
    // In Program Files only an administrator can (Visual Library and the updater do it then).
    {
        bool reg = std::find(flags.begin(), flags.end(), L"--register") != flags.end();
        std::wstring self(32768, 0); self.resize(GetModuleFileNameW(nullptr, self.data(), 32768));
        bool installed = FileExists(ExeDir() + L"\\install.txt");
        if (reg || (dataDir.empty() && (!MachineWide(self) || IsElevated()) && Assoc::NeedsRegister(self) && (installed || !Assoc::Registered()))) {
            Assoc::Types t = app->FileTypes();
            bool ok = t.exts.empty() || Assoc::Register(self, t);
            if (!ok) Log("windows", "file types not registered", (long)GetLastError());
            if (reg) return ok ? 0 : 1;
        }
    }

    // A different data folder is a different instance.
    std::wstring cls = std::wstring(kApp.id) + L"Wnd" + (dataDir.empty() ? L"" : std::to_wstring(MakeId(ToLower(dataDir)) & 0xFFFFFF));
    HANDLE mutex = CreateMutexW(nullptr, FALSE, (L"Local\\" + cls).c_str());
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        std::vector<std::wstring> all = files;
        if (enqueue) all.push_back(L"--enqueue");
        if (ForwardToRunningInstance(cls, all)) return 0;
    }

    std::wstring theme = Settings::Get(L"theme", L"auto");
    darkTarget = theme == L"dark" || (theme != L"light" && SystemPrefersDark());

    WNDCLASSEXW wc{ sizeof(wc) };
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = ShellWndProc;
    wc.hInstance = inst;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.hIconSm = wc.hIcon;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = cls.c_str();
    RegisterClassExW(&wc);

    // Opens where it was last time, if that place still exists; otherwise centred on the pointer's monitor.
    // Without a minimum size it is a small fixed window that remembers nothing (the updater).
    int sw = kApp.minW ? Settings::GetInt(L"win.w", 0) : 0, sh = Settings::GetInt(L"win.h", 0);
    RECT saved{ Settings::GetInt(L"win.x", 0), Settings::GetInt(L"win.y", 0), 0, 0 };
    saved.right = saved.left + sw; saved.bottom = saved.top + sh;
    int X, Y, W, H;
    if (sw > 0 && sh > 0 && MonitorFromRect(&saved, MONITOR_DEFAULTTONULL)) { X = saved.left; Y = saved.top; W = sw; H = sh; }
    else {
        POINT cur; GetCursorPos(&cur);
        HMONITOR mon = MonitorFromPoint(cur, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO mi{ sizeof(mi) }; GetMonitorInfoW(mon, &mi);
        UINT mdx = 96, mdy = 96; GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &mdx, &mdy);
        RECT wa = mi.rcWork;
        W = std::min<int>((int)(kApp.w * mdx / 96), wa.right - wa.left); H = std::min<int>((int)(kApp.h * mdx / 96), wa.bottom - wa.top);
        X = wa.left + (wa.right - wa.left - W) / 2; Y = wa.top + (wa.bottom - wa.top - H) / 2;
    }

    HWND h = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_ACCEPTFILES, cls.c_str(), kApp.name,
                             (kApp.minW ? WS_OVERLAPPEDWINDOW : WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX) | WS_CLIPCHILDREN, X, Y, W, H, nullptr, nullptr, inst, nullptr);
    if (!h) return 1;
    dpi = (float)GetDpiForWindow(h);
    ComPtr<ABI::Windows::System::IDispatcherQueueController> queue;
    if (kApp.overlay) {
        // Windows.UI.Composition needs a dispatcher queue on this thread.
        DispatcherQueueOptions o{ sizeof(o), DQTYPE_THREAD_CURRENT, DQTAT_COM_NONE };
        CreateDispatcherQueueController(o, &queue);
        overlay = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TRANSPARENT,
                                  L"Static", L"", WS_POPUP, 0, 0, 1, 1, h, nullptr, inst, nullptr);
        SetLayeredWindowAttributes(overlay, 0, 255, LWA_ALPHA);
    }
    if (!gfx.Init(h, overlay)) {
        Log("gfx", "Direct2D/DirectComposition init failed");
        MessageBoxW(h, T("error.graphics").c_str(), kApp.name, MB_ICONERROR);
        return 2;
    }
    gfx.SetLocale(I18n::Current());
    hwnd = h;
    ui.hwnd = h;
    QueryPerformanceFrequency(&qpcFreq_);
    QueryPerformanceCounter(&qpcLast_);
    ui.time = (double)qpcLast_.QuadPart / qpcFreq_.QuadPart;
    lastInput = lastMove = ui.time;
    Access::Init(hwnd, &ui, &dpi);
    ApplyBackdrop();
    for (UINT m : { (UINT)WM_COPYDATA, (UINT)WM_DROPFILES, 0x0049u /* WM_COPYGLOBALDATA */ }) ChangeWindowMessageFilterEx(hwnd, m, MSGFLT_ALLOW, nullptr);
    if (!app->Init()) { DestroyWindow(hwnd); return 3; }
    app->Args(flags);
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    RECT rc; GetClientRect(hwnd, &rc);
    gfx.Resize(rc.right, rc.bottom);
    if (!files.empty()) { app->Open(files, enqueue); Assoc::AddRecent(files); if (!enqueue) { g_opened = files; g_openAt = GetTickCount64(); } }
    ShowWindow(hwnd, kApp.minW && Settings::GetBool(L"win.max", false) && show == SW_SHOWNORMAL ? SW_SHOWMAXIMIZED : show);
    Frame();

    // Render only while something changes or animates; otherwise block in GetMessage (0 % CPU when idle).
    MSG m{};
    for (;;) {
        bool visible = !IsIconic(hwnd) && IsWindowVisible(hwnd);
        if (visible && (needFrame || ui.Animating())) {
            bool quit = false;
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
                if (m.message == WM_QUIT) { quit = true; break; }
                TranslateMessage(&m); DispatchMessageW(&m);
            }
            if (quit) break;
            Frame();   // Present(1) paces this loop to the display refresh rate
        } else {
            if (GetMessageW(&m, nullptr, 0, 0) <= 0) break;
            TranslateMessage(&m); DispatchMessageW(&m);
        }
    }
    if (mutex) CloseHandle(mutex);
    return (int)m.wParam;
}

void Shell::ShowShortcuts() {
    auto keys = app->Shortcuts();
    if (keys.empty()) return;
    keys.push_back({ L"F1  ?", "keys.this" });
    float rowH = 30, h = (float)((keys.size() + 1) / 2) * rowH;
    DialogSpec d{ T("keys.title"), L"", { { T("close"), BtnStyle::Primary, nullptr } } };
    d.width = 720; d.contentH = h;
    d.content = [this, keys, rowH](const RectF& r) {
        size_t half = (keys.size() + 1) / 2;
        for (size_t i = 0; i < keys.size(); ++i) {
            float x = r.x + (i < half ? 0 : r.w / 2 + 10), y = r.y + (i % half) * rowH, w = r.w / 2 - 10;
            // Each key in its own small cap, as printed on the keyboard.
            float kx = x; const std::wstring& k = keys[i].first; size_t p = 0;
            while (p < k.size()) {
                size_t e = k.find(L"  ", p); if (e == std::wstring::npos) e = k.size();
                std::wstring cap = k.substr(p, e - p);
                float cw = std::max(26.f, gfx.MeasureText(cap, 12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD) + 14);
                RectF c{ kx, y + 3, cw, rowH - 8 };
                gfx.FillRound(c, 6, ui.pal.surfaceHi); gfx.StrokeRound(c, 6, ui.pal.stroke);
                gfx.Text(cap, c, 12.f, ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD, Align::Center);
                kx += cw + 5; p = e + 2;
            }
            gfx.Text(T(keys[i].second), { std::max(x + 120, kx + 8), y, w - std::max(120.f, kx - x + 8), rowH - 2 }, 13.f, ui.pal.textDim);
        }
    };
    Dialog(d);
}
