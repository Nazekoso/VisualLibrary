#include "Common.h"
#include <shlobj.h>
#include <shlwapi.h>
#include <cwctype>

std::wstring FormatBytes(uint64_t b) {
    const wchar_t* u[] = { L"B", L"KB", L"MB", L"GB", L"TB" };
    double v = (double)b; int i = 0;
    while (v >= 1024 && i < 4) { v /= 1024; ++i; }
    wchar_t buf[32];
    swprintf_s(buf, i == 0 ? L"%.0f %s" : L"%.1f %s", v, u[i]);
    wchar_t sep[4] = L"."; GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_SDECIMAL, sep, 4);   // the same mark Windows uses in its own sizes
    if (wchar_t* dot = wcschr(buf, L'.')) *dot = sep[0];
    return buf;
}

std::wstring FormatTime(int64_t ms) {
    if (ms < 0) ms = 0;
    int64_t s = ms / 1000, h = s / 3600, m = (s / 60) % 60;
    s %= 60;
    wchar_t buf[32];
    if (h > 0) swprintf_s(buf, L"%lld:%02lld:%02lld", h, m, s);
    else swprintf_s(buf, L"%lld:%02lld", m, s);
    return buf;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring ToLower(std::wstring s) {
    if (!s.empty()) CharLowerBuffW(s.data(), (DWORD)s.size());
    return s;
}

std::wstring FileNameOf(const std::wstring& p) {
    size_t i = p.find_last_of(L"\\/");
    return i == std::wstring::npos ? p : p.substr(i + 1);
}

std::wstring StemOf(const std::wstring& p) {
    std::wstring n = FileNameOf(p);
    size_t d = n.find_last_of(L'.');
    return d == std::wstring::npos || d == 0 ? n : n.substr(0, d);
}

std::wstring ExtOf(const std::wstring& p) {
    std::wstring n = FileNameOf(p);
    size_t d = n.find_last_of(L'.');
    return d == std::wstring::npos ? L"" : ToLower(n.substr(d + 1));
}

std::wstring FileUrlToPath(const std::wstring& url) {
    if (_wcsnicmp(url.c_str(), L"file://", 7) != 0) return {};
    wchar_t buf[4096]; DWORD n = 4096;
    if (SUCCEEDED(PathCreateFromUrlW(url.c_str(), buf, &n, 0))) return buf;
    return {};
}

bool MachineWide(const std::wstring& path) {
    std::wstring p = ToLower(path) + L"\\";
    for (auto& f : { FOLDERID_ProgramFiles, FOLDERID_ProgramFilesX86 }) {
        std::wstring d = ToLower(KnownFolder(f)) + L"\\";
        if (d.size() > 1 && p.compare(0, d.size(), d) == 0) return true;
    }
    return false;
}
bool IsElevated() {
    HANDLE t = nullptr; TOKEN_ELEVATION e{}; DWORD n = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &t)) return false;
    bool r = GetTokenInformation(t, TokenElevation, &e, sizeof(e), &n) && e.TokenIsElevated;
    CloseHandle(t); return r;
}
std::wstring KnownFolder(const GUID& id) {
    PWSTR p = nullptr;
    std::wstring r;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &p))) r = p;
    CoTaskMemFree(p);
    return r;
}

static std::wstring g_dataDir;
void SetAppDataDir(const std::wstring& dir) { g_dataDir = dir; SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr); }

std::wstring AppDataDir() {
    if (g_dataDir.empty()) {
        std::wstring d = KnownFolder(FOLDERID_LocalAppData);
        if (!d.empty()) SetAppDataDir(d + L"\\" + kApp.name);
    }
    return g_dataDir;
}

bool IsDirectory(const std::wstring& p) { DWORD a = GetFileAttributesW(p.c_str()); return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY); }
bool FileExists(const std::wstring& p) { DWORD a = GetFileAttributesW(p.c_str()); return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY); }
int CompareNatural(const std::wstring& a, const std::wstring& b) { return StrCmpLogicalW(a.c_str(), b.c_str()); }

std::wstring ExeDir() {
    wchar_t b[32768]; DWORD n = GetModuleFileNameW(nullptr, b, 32768);
    std::wstring s(b, n);
    return s.substr(0, s.find_last_of(L'\\'));
}

DWORD WindowsBuild() {
    using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
    static DWORD build = [] {
        OSVERSIONINFOW vi{ sizeof(vi) };
        auto fn = (RtlGetVersionFn)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
        if (fn && fn(&vi) == 0) return vi.dwBuildNumber;
        return 0ul;
    }();
    return build;
}
