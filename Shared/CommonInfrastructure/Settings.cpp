#include "Settings.h"

namespace {
std::wstring g_dir;
std::map<std::wstring, std::wstring> g_kv;
std::mutex g_mx;

std::wstring Trim(const std::wstring& s) {
    size_t a = s.find_first_not_of(L" \t\r\n"), b = s.find_last_not_of(L" \t\r\n");
    return a == std::wstring::npos ? L"" : s.substr(a, b - a + 1);
}

void Save() {
    std::wstring out;
    for (auto& [k, v] : g_kv) out += k + L"=" + v + L"\n";
    Settings::WriteTextAtomic(g_dir + L"\\settings.ini", out);
}
}

namespace Settings {

std::wstring ReadText(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {};
    std::string data;
    LARGE_INTEGER sz{};
    if (GetFileSizeEx(h, &sz) && sz.QuadPart > 0 && sz.QuadPart < (64 << 20)) {
        data.resize((size_t)sz.QuadPart);
        DWORD rd = 0;
        if (!ReadFile(h, data.data(), (DWORD)data.size(), &rd, nullptr)) rd = 0;
        data.resize(rd);
    }
    CloseHandle(h);
    if (data.size() >= 3 && (uint8_t)data[0] == 0xEF && (uint8_t)data[1] == 0xBB && (uint8_t)data[2] == 0xBF) data.erase(0, 3);
    return Utf8ToWide(data);
}

bool WriteTextAtomic(const std::wstring& path, const std::wstring& text) {
    std::string utf8 = WideToUtf8(text);
    std::wstring tmp = path + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wr = 0;
    BOOL ok = WriteFile(h, utf8.data(), (DWORD)utf8.size(), &wr, nullptr) && wr == utf8.size() && FlushFileBuffers(h);
    CloseHandle(h);
    // Replace in one step so a crash never leaves a half-written file.
    if (!ok || !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

void Load(const std::wstring& dirOverride) {
    std::lock_guard l(g_mx);
    g_dir = dirOverride.empty() ? AppDataDir() : dirOverride;
    CreateDirectoryW(g_dir.c_str(), nullptr);
    g_kv.clear();
    std::wstring txt = ReadText(g_dir + L"\\settings.ini");
    size_t pos = 0;
    while (pos < txt.size()) {
        size_t e = txt.find(L'\n', pos);
        if (e == std::wstring::npos) e = txt.size();
        std::wstring line = txt.substr(pos, e - pos);
        pos = e + 1;
        size_t eq = line.find(L'=');
        if (eq == std::wstring::npos || line[0] == L'#' || line[0] == L';') continue;
        g_kv[Trim(line.substr(0, eq))] = Trim(line.substr(eq + 1));
    }
}

std::wstring Dir() { return g_dir; }

std::wstring Get(const std::wstring& key, const std::wstring& def) {
    std::lock_guard l(g_mx);
    auto it = g_kv.find(key);
    return it == g_kv.end() ? def : it->second;
}
int GetInt(const std::wstring& key, int def) {
    std::wstring v = Get(key);
    return v.empty() ? def : _wtoi(v.c_str());
}
float GetFloat(const std::wstring& key, float def) {
    std::wstring v = Get(key);
    return v.empty() ? def : (float)_wtof(v.c_str());
}
bool GetBool(const std::wstring& key, bool def) {
    std::wstring v = Get(key);
    return v.empty() ? def : v == L"1";
}

void Set(const std::wstring& key, const std::wstring& value) {
    std::lock_guard l(g_mx);
    auto it = g_kv.find(key);
    if (it != g_kv.end() && it->second == value) return;
    // Values are single-line by construction; strip anything that would break the format.
    std::wstring v = value;
    v.erase(std::remove_if(v.begin(), v.end(), [](wchar_t c) { return c == L'\r' || c == L'\n'; }), v.end());
    g_kv[key] = v;
    Save();
}
void SetInt(const std::wstring& key, int v) { Set(key, std::to_wstring(v)); }
void SetFloat(const std::wstring& key, float v) { wchar_t b[32]; swprintf_s(b, L"%.3f", v); Set(key, b); }
void SetBool(const std::wstring& key, bool v) { Set(key, v ? L"1" : L"0"); }

void ResetAll() {
    std::lock_guard l(g_mx);
    g_kv.clear();
    Save();
}
}
