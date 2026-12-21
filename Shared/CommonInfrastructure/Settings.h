#pragma once
#include "Common.h"
#include <map>

// User preferences in the product's own data folder, settings.ini (key=value, UTF-8).
// The installer never touches this folder, so updates keep every preference.
namespace Settings {
    void Load(const std::wstring& dirOverride = L"");   // override for tests
    std::wstring Dir();
    std::wstring Get(const std::wstring& key, const std::wstring& def = L"");
    int GetInt(const std::wstring& key, int def);
    float GetFloat(const std::wstring& key, float def);
    bool GetBool(const std::wstring& key, bool def);
    void Set(const std::wstring& key, const std::wstring& value);   // saved immediately (atomic replace)
    void SetInt(const std::wstring& key, int v);
    void SetFloat(const std::wstring& key, float v);
    void SetBool(const std::wstring& key, bool v);
    void ResetAll();                                  // preferences only; library, history and playlists stay

    // Shared helpers for the other data files in the same folder.
    std::wstring ReadText(const std::wstring& path);
    bool WriteTextAtomic(const std::wstring& path, const std::wstring& text);
}
