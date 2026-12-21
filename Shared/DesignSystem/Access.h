#pragma once
#include "Ui.h"

// UI Automation provider (Narrator, other screen readers) for the immediate-mode UI.
// Elements are the AccNodes the Ui records each frame; all calls run on the UI thread.
namespace Access {
    void Init(HWND hwnd, Ui* ui, const float* dpi);
    // WM_GETOBJECT handler; returns true and sets `result` when it answered.
    bool OnGetObject(WPARAM wp, LPARAM lp, LRESULT& result);
    void AfterFrame();                          // raises focus / toggle / structure events
    void Announce(const std::wstring& text);    // spoken status message (Windows 10 1709+)
    void Shutdown();
}
