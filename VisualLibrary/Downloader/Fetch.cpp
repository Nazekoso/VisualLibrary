#include "../Installer/Core.h"
#include <winhttp.h>
#include <bcrypt.h>

namespace vl {
namespace {
struct Net { HINTERNET h = nullptr; ~Net() { if (h) WinHttpCloseHandle(h); } operator HINTERNET() const { return h; } };
struct File { HANDLE h = INVALID_HANDLE_VALUE; ~File() { if (ok()) CloseHandle(h); } operator HANDLE() const { return h; } bool ok() const { return h != INVALID_HANDLE_VALUE; } };

bool IsUrl(const std::wstring& s) { std::wstring l = ToLower(s); return l.compare(0, 8, L"https://") == 0 || l.compare(0, 7, L"http://") == 0; }
bool Local(const std::wstring& host) { return host == L"127.0.0.1" || host == L"localhost"; }
void WaitPause(Control& c) { while (c.pause && !c.cancel) Sleep(40); }
bool Nap(Control& c, int ms) { for (int t = 0; t < ms && !c.cancel; t += 40) Sleep(40); return !c.cancel; }
std::wstring Join(const std::wstring& s, const std::wstring& n) { return !s.empty() && (s.back() == L'/' || s.back() == L'\\') ? s + n : s + (IsUrl(s) ? L'/' : L'\\') + n; }

// One request. `start(from)` says where the data that follows begins (0 when the server ignored the range); `sink` returns false to stop.
Result Get(const std::wstring& url, uint64_t from, Control& c, const std::function<bool(uint64_t)>& start, const std::function<bool(const void*, DWORD)>& sink) {
    URL_COMPONENTS u{ sizeof(u) }; wchar_t host[256]{}, path[2048]{}, extra[1024]{};
    u.lpszHostName = host; u.dwHostNameLength = 256; u.lpszUrlPath = path; u.dwUrlPathLength = 2048; u.lpszExtraInfo = extra; u.dwExtraInfoLength = 1024;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &u)) return { Err::NoSource, (long)GetLastError() };
    bool tls = u.nScheme == INTERNET_SCHEME_HTTPS;
    if (!tls && !Local(host)) return { Err::NoSource };
    Net s{ WinHttpOpen((std::wstring(L"VisualLibrary/") + kApp.version).c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0) };
    if (!s) return { Err::Offline, (long)GetLastError() };
    // shortcut: a cancelled download may take up to the receive timeout to stop on a dead connection; use the async API if that bothers.
    WinHttpSetTimeouts(s, 10000, 10000, 10000, 15000);
    Net con{ WinHttpConnect(s, host, u.nPort, 0) };
    Net r{ con ? WinHttpOpenRequest(con, L"GET", (std::wstring(path) + extra).c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, tls ? WINHTTP_FLAG_SECURE : 0) : nullptr };
    std::wstring range = from ? L"Range: bytes=" + std::to_wstring(from) + L"-" : L"";
    if (!r || !WinHttpSendRequest(r, range.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : range.c_str(), (DWORD)-1, nullptr, 0, 0, 0) || !WinHttpReceiveResponse(r, nullptr)) return { Err::Offline, (long)GetLastError() };
    DWORD code = 0, n = sizeof(code);
    WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &code, &n, nullptr);
    if (code == 404 || code == 410) return { Err::Missing, (long)code };
    if (code != 200 && code != 206) return { Err::Server, (long)code };
    if (code == 206) {
        wchar_t cr[128]{}; n = sizeof(cr);     // "bytes 100-199/200": it must begin exactly where asked
        if (!WinHttpQueryHeaders(r, WINHTTP_QUERY_CONTENT_RANGE, nullptr, cr, &n, nullptr) || _wcsnicmp(cr, L"bytes ", 6) != 0 || _wcstoui64(cr + 6, nullptr, 10) != from) return { Err::Server, (long)code };
    }
    if (!start(code == 206 ? from : 0)) return { Err::Disk, (long)GetLastError() };
    std::vector<char> b(64 * 1024);
    for (;;) {
        WaitPause(c);
        if (c.cancel) return { Err::Cancelled };
        DWORD got = 0;
        if (!WinHttpReadData(r, b.data(), (DWORD)b.size(), &got)) return { Err::Offline, (long)GetLastError() };
        if (!got) return {};
        if (!sink(b.data(), got)) return { Err::Disk, (long)GetLastError() };
    }
}
}

bool ValidSource(const std::wstring& s) {
    if (!IsUrl(s)) return !s.empty() && IsDirectory(s);
    URL_COMPONENTS u{ sizeof(u) }; wchar_t host[256]{}; u.lpszHostName = host; u.dwHostNameLength = 256; u.dwUrlPathLength = (DWORD)-1; u.dwExtraInfoLength = (DWORD)-1;
    return WinHttpCrackUrl(s.c_str(), 0, 0, &u) && host[0] && !u.dwExtraInfoLength && (u.nScheme == INTERNET_SCHEME_HTTPS || Local(host));
}

Result FetchSmall(const std::wstring& source, const std::wstring& name, size_t maxBytes, std::string& out, Control& c) {
    if (!ValidSource(source)) return { Err::NoSource };
    out.clear();
    if (!IsUrl(source)) {
        File f{ CreateFileW(Join(source, name).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr) };
        LARGE_INTEGER n{};
        if (!f.ok() || !GetFileSizeEx(f, &n)) return { Err::Missing, (long)GetLastError() };
        if (n.QuadPart > (LONGLONG)maxBytes) return { Err::Package };
        out.resize((size_t)n.QuadPart); DWORD got = 0;
        return ReadFile(f, out.data(), (DWORD)out.size(), &got, nullptr) && got == out.size() ? Result{} : Result{ Err::Disk, (long)GetLastError() };
    }
    Result r;
    for (int i = 0; i < 3; ++i) {
        bool big = false;
        r = Get(Join(source, name), 0, c, [&](uint64_t) { out.clear(); return true; }, [&](const void* p, DWORD n) { if (out.size() + n > maxBytes) { big = true; return false; } out.append((const char*)p, n); return true; });
        if (big) return { Err::Package };
        if (r || r.e == Err::Cancelled || r.e == Err::Missing || !Nap(c, 400 << i)) break;
    }
    return r;
}

Result FetchFile(const std::wstring& source, const std::wstring& name, const std::wstring& file, uint64_t size, Control& c, const std::function<void(uint64_t)>& at) {
    if (!ValidSource(source)) return { Err::NoSource };
    File f{ CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, 0, nullptr) };
    if (!f.ok()) return { Err::Access, (long)GetLastError() };
    LARGE_INTEGER n{}; GetFileSizeEx(f, &n);
    uint64_t pos = (uint64_t)n.QuadPart > size ? 0 : (uint64_t)n.QuadPart;
    auto seek = [&](uint64_t p) { LARGE_INTEGER l; l.QuadPart = (LONGLONG)p; pos = p; return SetFilePointerEx(f, l, nullptr, FILE_BEGIN) && SetEndOfFile(f); };
    auto disk = [](long code) { return Result{ code == ERROR_INVALID_DATA ? Err::Hash : code == ERROR_DISK_FULL ? Err::Space : Err::Disk, code }; };
    if (!seek(pos)) return disk((long)GetLastError());
    at(pos);
    auto sink = [&](const void* p, DWORD k) { DWORD w = 0; if (pos + k > size) { SetLastError(ERROR_INVALID_DATA); return false; } if (!WriteFile(f, p, k, &w, nullptr) || w != k) return false; pos += k; at(pos); return true; };
    if (!IsUrl(source)) {
        File in{ CreateFileW(Join(source, name).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr) };
        if (!in.ok()) return { Err::Missing, (long)GetLastError() };
        LARGE_INTEGER l; l.QuadPart = (LONGLONG)pos; SetFilePointerEx(in, l, nullptr, FILE_BEGIN);
        std::vector<char> b(256 * 1024); DWORD got = 0;
        while (pos < size) {
            WaitPause(c); if (c.cancel) return { Err::Cancelled };
            if (!ReadFile(in, b.data(), (DWORD)b.size(), &got, nullptr)) return { Err::Disk, (long)GetLastError() };
            if (!got) return { Err::Hash };                 // shorter than the catalogue says
            if (!sink(b.data(), got)) return disk((long)GetLastError());
        }
        return {};
    }
    Result r;
    for (int fails = 0; pos < size;) {
        uint64_t before = pos;
        r = Get(Join(source, name), pos, c, seek, sink);
        if (r.e == Err::Cancelled || r.e == Err::Missing || r.e == Err::NoSource) return r;
        if (r.e == Err::Disk) return disk(r.code);
        if (pos >= size) break;
        if (r) r = { Err::Offline };                       // closed early without an error
        if (r.e == Err::Server && r.code == 416) seek(0);  // the file changed on the server
        fails = pos > before ? 1 : fails + 1;              // only failures in a row count
        if (fails > 4) return r;
        if (!Nap(c, 500 << fails)) return { Err::Cancelled };
    }
    return {};
}

bool Sha256File(const std::wstring& file, Control& c, std::wstring& hex, const std::function<void(uint64_t)>& at) {
    File f{ CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr) };
    BCRYPT_HASH_HANDLE h = nullptr;
    if (!f.ok() || BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &h, nullptr, 0, nullptr, 0, 0) < 0) return false;
    std::vector<UCHAR> b(1 << 20); DWORD got = 0; uint64_t pos = 0; bool ok = true;
    while (ok) {
        WaitPause(c);
        ok = !c.cancel && ReadFile(f, b.data(), (DWORD)b.size(), &got, nullptr);
        if (!ok || !got) break;
        BCryptHashData(h, b.data(), got, 0); at(pos += got);
    }
    UCHAR d[32]; BCryptFinishHash(h, d, 32, 0); BCryptDestroyHash(h);
    hex.clear(); for (UCHAR x : d) { wchar_t t[3]; swprintf_s(t, L"%02x", x); hex += t; }
    return ok;
}
}
