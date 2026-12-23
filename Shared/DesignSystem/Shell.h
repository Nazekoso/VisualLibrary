#pragma once
#include "Ui.h"
#include "Access.h"
#include "../Localization/I18n.h"
#include "../CommonInfrastructure/Settings.h"
#include "../CommonInfrastructure/Log.h"
#include "../WindowsIntegration/Assoc.h"

constexpr float kCap = 40.f;   // caption band height (DIPs)

// What each product implements. Everything runs on the UI thread.
struct AppBase {
    virtual ~AppBase() = default;
    virtual bool Init() { return true; }                 // window and renderer exist; false = exit
    virtual void Draw(const RectF& w) = 0;               // whole client area; the caption buttons go on top
    virtual void Key(UINT, bool /*ctrl*/, bool /*shift*/, bool /*alt*/) {}
    virtual void Open(const std::vector<std::wstring>&, bool /*enqueue*/) {}   // command line, drop, second instance
    virtual void Args(const std::vector<std::wstring>&) {}                     // "--flags"
    virtual void Resized() {}
    virtual bool Sizing(WPARAM, RECT*) { return false; }
    virtual bool Command(int /*appCommand*/) { return false; }                 // media keys
    virtual bool Message(UINT, WPARAM, LPARAM, LRESULT&) { return false; }
    virtual void DevicesChanged() {}
    virtual void Suspend(bool /*sleeping*/) {}
    virtual bool CanClose() { return true; }             // false keeps the window alive (tray, confirmation)
    virtual void Shutdown() {}
    virtual bool NoNotices() { return false; }           // the person is watching or editing: do not draw messages about updates
    virtual bool Working() { return NoNotices(); }       // do not close the window by itself now
    virtual bool DarkCaption() { return false; }         // white caption glyphs over a picture
    virtual bool OwnBackground() { return false; }       // Draw paints every pixel itself
    virtual void LanguageChanged() {}
    virtual Assoc::Types FileTypes() { return {}; }      // what Windows offers to open with it, once installed
    virtual std::vector<std::pair<std::wstring, const char*>> Shortcuts() { return {}; }   // keys and the text that says what they do (F1 or ?)
};

struct MenuItem {
    std::wstring text, hint;
    wchar_t icon = 0;
    std::function<void()> fn;
    bool checked = false, enabled = true;
    std::vector<MenuItem> sub;
    static MenuItem Sep() { return {}; }
    bool IsSep() const { return text.empty(); }
};

struct DialogSpec {
    std::wstring title, body;
    struct Btn { std::wstring text; BtnStyle style; std::function<void()> fn; };
    std::vector<Btn> buttons;                            // left to right; the last one answers Enter
    std::function<void(const RectF&)> content;           // optional custom area under the body
    float contentH = 0, width = 420;
    std::function<void()> onDismiss;                     // Esc
};

struct Shell {
    Shell() : ui(gfx) {}
    AppBase* app = nullptr;
    HWND hwnd = nullptr, overlay = nullptr;
    Gfx gfx;
    Ui ui;
    float dpi = 96.f;
    bool darkTarget = true, active = true, fullscreen = false, cursorHidden = false, needFrame = true;
    bool mini = false;                   // small window that stays above the others, in a corner
    bool backdrop = false;
    bool activatingClick = false;        // this press only brought the window to the front
    bool forceDark = false;              // the current view is always dark (over video or pictures)
    double lastInput = 0;                // ui.time of the last mouse or key activity
    double lastMove = 0;                 // ... of the last pointer movement
    float captionAlpha = 1;              // set each frame by views whose caption fades with their controls
    uint32_t accentOverride = 0;         // temporary accent (0 = the user's)

    void ToggleFullscreen();
    void SetMini(bool on, float w = 0, float h = 0);     // w x h DIPs, at the bottom right of the screen; off puts the window back
    void SetTheme(const std::wstring& mode);             // "auto", "light", "dark"
    void SetLanguage(const std::wstring& code);
    uint32_t AccentRgb() const;
    void ApplyBackdrop();
    void CaptionHole(const RectF& r) { holesNext_.push_back(r); }   // interactive area inside the caption band
    void WakeIn(double seconds);                         // one more frame after this delay
    void SetVideoOverlay(bool on);                       // draw on the overlay window (above the video)
    void SyncOverlay();
    RectF Client() const;
    void SetTitle(const std::wstring& t);
    void ShowFromTray();
    void Quit();                                         // really closes, also an app that hides in the notification area
    bool quitting = false;
    std::function<void(const RectF&)> onDraw;            // drawn above the app (Updates)
    std::function<void()> onExit;                        // the window is gone

    // Menus, dialogs, messages (Widgets.cpp)
    void Menu(float x, float y, std::vector<MenuItem> items, float minW = 0, bool above = false);
    bool MenuOpen() const { return !menu_.empty(); }
    void CloseMenu();
    void Dialog(DialogSpec d);
    void ShowShortcuts();                                // the app's keys, the same sheet in every app
    bool DialogOpen() const { return dlgOpen_; }
    void CloseDialog() { dlgOpen_ = false; needFrame = true; }
    void Confirm(const std::wstring& title, const std::wstring& body, const std::wstring& ok, bool danger, std::function<void()> fn);
    void Prompt(const std::wstring& title, const std::wstring& initial, const std::wstring& ok, std::function<void(std::wstring)> fn);
    void Toast(const std::wstring& text, wchar_t icon = 0, const std::wstring& action = L"", std::function<void()> fn = nullptr, double secs = 3.5);
    void Osd(const std::wstring& text, wchar_t icon = 0, float level = -1);
    float toastBottom = 24;                              // distance of messages from the bottom edge

    int Run(HINSTANCE inst, int show, AppBase* a);

private:
    friend LRESULT CALLBACK ShellWndProc(HWND, UINT, WPARAM, LPARAM);
    LRESULT Proc(UINT m, WPARAM w, LPARAM l);
    LRESULT HitTest(POINT sp);
    void Frame();
    void DrawCaption(const RectF& w);
    void DrawMenus(const RectF& w);
    void DrawDialog(const RectF& w);
    void DrawToast(const RectF& w);
    void DrawOsd(const RectF& w);
    void MarkInput();
    float D(int px) const { return px * 96.f / dpi; }

    struct MenuLevel { float x, y, minW; std::vector<MenuItem> items; int hot = -1, opened = -1; bool above = false; double born = 0; float scroll = 0; };
    std::vector<MenuLevel> menu_;
    bool dlgOpen_ = false;
    DialogSpec dlg_;
    std::wstring prompt_;
    struct { std::wstring text, action; wchar_t icon = 0; std::function<void()> fn; double until = 0; } toast_;
    struct { std::wstring text; wchar_t icon = 0; float level = -1; double until = 0; } osd_;
    std::vector<RectF> holes_, holesNext_;
    RectF capMin_, capMax_, capClose_;
    bool maxHover_ = false, maxDown_ = false, trackNc_ = false, trackCl_ = false;
    WINDOWPLACEMENT placement_{ sizeof(WINDOWPLACEMENT) }, miniPlacement_{ sizeof(WINDOWPLACEMENT) };
    LARGE_INTEGER qpcFreq_{}, qpcLast_{};
    double wakeAt_ = 0;
    bool inFrame_ = false;
};
constexpr WPARAM kCloseForReal = 0x564C;   // WM_CLOSE sent by the installer or the updater
extern Shell shell;
