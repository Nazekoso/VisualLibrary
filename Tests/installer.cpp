// Installer engine: signature, downloads with cuts and resume, atomic installs, rollback and uninstall.
// Everything happens inside the folder given as argument; nothing is written to the user's Windows profile.
#include <winsock2.h>
#include <ws2tcpip.h>
#include "../VisualLibrary/Installer/Core.h"
#include "../Shared/CommonInfrastructure/Settings.h"
#include <bcrypt.h>
#include <filesystem>
#include <cstdio>
#include <map>

const AppInfo kApp{ L"PackageTests", L"PackageTests", L"0", 0, 0, 0, 0, 0, 0, false };
namespace Host { void Post(std::function<void()> f) { f(); } void Invalidate() {} HWND Window() { return nullptr; } }
namespace fs = std::filesystem;
using namespace vl;

static int bad = 0;
#define CHECK(c, ...) do { bool ok_ = !!(c); if (!ok_) ++bad; printf(ok_ ? "ok    " : "FAIL  "); printf(__VA_ARGS__); puts(""); } while (0)

static std::wstring root, exe;
static void Put(const std::wstring& p, const std::string& s) { fs::create_directories(fs::path(p).parent_path()); FILE* f = _wfopen(p.c_str(), L"wb"); fwrite(s.data(), 1, s.size(), f); fclose(f); }
static std::string Read(const std::wstring& p) { std::string s; if (FILE* f = _wfopen(p.c_str(), L"rb")) { char b[65536]; size_t n; while ((n = fread(b, 1, sizeof b, f)) > 0) s.append(b, n); fclose(f); } return s; }
static std::string Noise(size_t n, unsigned seed) { std::string s(n, 0); unsigned x = seed * 2654435761u + 1; for (char& c : s) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; c = (char)x; } return s; }
static void Run(std::wstring cmd, const std::wstring& dir) { STARTUPINFOW si{ sizeof(si) }; PROCESS_INFORMATION pi{}; if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi)) { WaitForSingleObject(pi.hProcess, 60000); CloseHandle(pi.hProcess); CloseHandle(pi.hThread); } }

// Packs `files` (relative name -> content) into source\<package> and returns its entry for the catalogue.
static Release Pack(const std::wstring& source, const std::wstring& id, const std::wstring& ver, const std::map<std::wstring, std::string>& files) {
    std::wstring st = root + L"\\stage"; fs::remove_all(st); fs::create_directories(source);
    Release r; r.id = id; r.version = ver; r.package = id + L"-" + ver + L".cab"; r.exe = id + L".exe";
    std::string ddf = ".Set Cabinet=on\r\n.Set Compress=on\r\n.Set CompressionType=LZX\r\n.Set MaxDiskSize=0\r\n.Set DiskDirectoryTemplate=.\r\n.Set CabinetNameTemplate=" + WideToUtf8(r.package) + "\r\n.Set RptFileName=nul\r\n.Set InfFileName=nul\r\n";
    int i = 0;
    for (auto& [n, s] : files) { std::wstring t = L"f" + std::to_wstring(i++); Put(st + L"\\" + t, s); ddf += WideToUtf8(L"\"" + t + L"\" \"" + n + L"\"") + "\r\n"; r.installed += s.size(); }
    Put(st + L"\\p.ddf", ddf);
    Run(L"makecab.exe /F p.ddf", st);
    fs::copy_file(st + L"\\" + r.package, source + L"\\" + r.package, fs::copy_options::overwrite_existing);
    r.size = fs::file_size(source + L"\\" + r.package);
    Control c; Sha256File(source + L"\\" + r.package, c, r.sha256, [](uint64_t) {});
    return r;
}

// Minimal web server: ranges, cuts after `cut` bytes for the first `cuts` answers, and a list of what was asked.
struct Server {
    SOCKET s = INVALID_SOCKET; int port = 0; std::wstring dir; std::atomic<int> cuts{ 0 }, ranged{ 0 }; std::atomic<size_t> cut{ 0 }, slow{ 0 };
    std::vector<std::string> asked; std::pair<std::string, std::wstring> alias; std::mutex mx; std::thread t;
    explicit Server(const std::wstring& d) : dir(d) {
        WSADATA w; WSAStartup(MAKEWORD(2, 2), &w); s = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a{}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); bind(s, (sockaddr*)&a, sizeof a); listen(s, 8); int n = sizeof a; getsockname(s, (sockaddr*)&a, &n); port = ntohs(a.sin_port);
        t = std::thread([this] { for (;;) { SOCKET c = accept(s, nullptr, nullptr); if (c == INVALID_SOCKET) return; Serve(c); closesocket(c); } });
    }
    ~Server() { closesocket(s); t.join(); }
    std::wstring Url() const { return L"http://127.0.0.1:" + std::to_wstring(port); }
    void Serve(SOCKET c) {
        std::string q; char b[4096]; while (q.find("\r\n\r\n") == std::string::npos) { int n = recv(c, b, sizeof b, 0); if (n <= 0) return; q.append(b, n); }
        std::string name = q.substr(5, q.find(' ', 5) - 5); name = name.substr(0, name.find('?')); { std::lock_guard l(mx); asked.push_back(name); }
        std::string body = Read(dir + L"\\" + (name == alias.first && !name.empty() ? alias.second : Utf8ToWide(name))); size_t from = 0, r = q.find("Range: bytes=");
        if (r != std::string::npos) { from = strtoull(q.c_str() + r + 13, nullptr, 10); ++ranged; }
        std::string h = body.empty() ? "HTTP/1.1 404 No\r\nContent-Length: 0\r\n\r\n" : "HTTP/1.1 " + std::string(from ? "206 Partial" : "200 OK") + "\r\nContent-Length: " + std::to_string(body.size() - from) + (from ? "\r\nContent-Range: bytes " + std::to_string(from) + "-" + std::to_string(body.size() - 1) + "/" + std::to_string(body.size()) : "") + "\r\nConnection: close\r\n\r\n";
        send(c, h.data(), (int)h.size(), 0);
        size_t end = body.size(); if (cuts > 0 && end - from > cut) { --cuts; end = from + cut; }
        while (from < end) { int n = send(c, body.data() + from, (int)std::min<size_t>(end - from, 16384), 0); if (n <= 0) return; from += n; if (slow) Sleep((DWORD)slow); }
        shutdown(c, SD_SEND); while (recv(c, b, sizeof b, 0) > 0) {}
    }
};

static std::string HexOf(const UCHAR* p, size_t n) { std::string s; for (size_t i = 0; i < n; ++i) { char t[3]; sprintf_s(t, "%02x", p[i]); s += t; } return s; }

int wmain(int argc, wchar_t** argv) {
    if (argc > 1 && !wcscmp(argv[1], L"--wait")) { Sleep(20000); return 0; }      // stands for an app that is open
    if (argc < 2) return 2;
    setvbuf(stdout, nullptr, _IONBF, 0);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    wchar_t full[1024]; GetFullPathNameW(argv[1], 1024, full, nullptr); root = full; root += L"\\installer-test"; std::error_code busy; fs::remove_all(root, busy);
    if (busy) { printf("FAIL  the previous test folder cannot be emptied (error %d)\n", busy.value()); return 2; }
    fs::create_directories(root);
    SetAppDataDir(root + L"\\log");
    wchar_t me[1024]; GetModuleFileNameW(nullptr, me, 1024); exe = me; const std::string app = Read(exe);
    const std::wstring src = root + L"\\source"; Env env = FolderEnv(root + L"\\data"); fs::create_directories(env.data);
    const std::wstring dir = env.DefaultBase() + L"\\Lummy Visual", lnk = env.startMenu + L"\\Lummy Visual.lnk";
    Control c; Progress quiet = [](Phase, uint64_t, uint64_t) {};

    // ---- Signature and catalogue
    BCRYPT_KEY_HANDLE k; BCryptGenerateKeyPair(BCRYPT_ECDSA_P256_ALG_HANDLE, &k, 256, 0); BCryptFinalizeKeyPair(k, 0);
    UCHAR blob[256]; ULONG n = 0; BCryptExportKey(k, nullptr, BCRYPT_ECCPUBLIC_BLOB, blob, sizeof blob, &n, 0);
    std::string pub = HexOf(blob + 8, 64);
    auto sign = [&](const std::string& s) { UCHAR h[32], g[64]; ULONG m = 0; BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, (PUCHAR)s.data(), (ULONG)s.size(), h, 32); BCryptSignHash(k, nullptr, h, 32, g, 64, &m, 0); return HexOf(g, 64); };
    std::string big = Noise(3000000, 7), uni = "uninstaller";
    std::map<std::wstring, std::string> v1{ { L"LummyVisual.exe", app }, { L"Uninstall.exe", uni }, { L"plugins\\deep\\a.dll", big }, { L"plugins\\old.dll", "old" } };
    Release r1 = Pack(src, L"LummyVisual", L"1.0.0", v1), rs = Pack(src, L"SonataVisual", L"1.0.0", { { L"SonataVisual.exe", app }, { L"Uninstall.exe", uni } });
    auto entry = [](const Release& r) { return "{\"id\":\"" + WideToUtf8(r.id) + "\",\"version\":\"" + WideToUtf8(r.version) + "\",\"package\":\"" + WideToUtf8(r.package) + "\",\"exe\":\"" + WideToUtf8(r.exe) + "\",\"sha256\":\"" + WideToUtf8(r.sha256) + "\",\"size\":" + std::to_string(r.size) + ",\"installedSize\":" + std::to_string(r.installed) + ",\"notes\":{\"es\":\"Primera versión\"}}"; };
    std::string json = "{\"format\":1,\"apps\":[" + entry(r1) + "," + entry(rs) + ",{\"id\":\"Future\",\"version\":\"1\",\"package\":\"f.cab\",\"exe\":\"f.exe\",\"sha256\":\"\",\"size\":1,\"installedSize\":1}]}";
    Put(src + L"\\catalog.json", json); Put(src + L"\\catalog.sig", sign(json));
    std::vector<Release> cat;
    CHECK(LoadCatalog(src, pub, cat) && cat.size() == 2 && cat[0].sha256 == r1.sha256 && cat[0].notesEs == L"Primera versión", "signed catalogue is accepted, unknown products are ignored");
    std::string evil = json; evil[evil.find("1.0.0")] = '9';
    CHECK(!VerifySignature(evil, sign(json), pub) && !VerifySignature(json, "", pub) && !VerifySignature(json, sign(json), std::string(128, '1')), "changed catalogue, missing signature and other key are refused");
    Put(src + L"\\catalog.json", evil); CHECK(LoadCatalog(src, pub, cat).e == Err::Signature, "a tampered catalogue stops there"); Put(src + L"\\catalog.json", json);
    Release tr = r1; tr.package = L"..\\x.cab"; CHECK(!ParseCatalog("{\"format\":1,\"apps\":[" + entry(tr) + "]}", cat) && !ParseCatalog("{", cat) && !ParseCatalog("[]", cat), "odd names and broken files are refused");
    CHECK(CompareVersions(L"0.10.0", L"0.9.9") > 0 && CompareVersions(L"1.0", L"1.0.0") == 0 && CompareVersions(L"1.2.3", L"1.2.4") < 0, "versions compare by number");
    CHECK(!ValidSource(L"http://example.com/x") && ValidSource(L"https://example.com/x") && !ValidSource(L"") && !ValidSource(L"C:\\does-not-exist") && !ValidSource(L"ftp://x/y"), "only https or an existing folder is a valid source");

    // ---- Install over HTTP with cuts
    {
        Server s(src); s.cuts = 3; s.cut = r1.size / 5;
        std::vector<Phase> seen; uint64_t last = 0; bool back = false;
        Result e = Install(env, s.Url(), r1, {}, c, [&](Phase p, uint64_t d, uint64_t) { if (seen.empty() || seen.back() != p) { seen.push_back(p); last = 0; } if (d < last) back = true; last = d; });
        CHECK(e && Read(dir + L"\\plugins\\deep\\a.dll") == big && Read(dir + L"\\LummyVisual.exe") == app, "installs with three connection cuts (error %d, %ld)", (int)e.e, e.code);
        CHECK(s.ranged == 3 && s.asked.size() == 4 && !back, "each cut continues from the same byte (%d resumed)", (int)s.ranged);
        CHECK(seen == (std::vector<Phase>{ Phase::Prepare, Phase::Download, Phase::Verify, Phase::Install, Phase::Configure, Phase::Done }), "steps are reported in order");
        bool only = true; for (auto& a : s.asked) only = only && a == WideToUtf8(r1.package);
        CHECK(only && !Find(env, L"SonataVisual") && !FileExists(env.startMenu + L"\\Sonata Visual.lnk"), "only the chosen app is downloaded and installed");
        Release gone = r1; gone.package = L"nope.cab"; CHECK(Install(env, s.Url(), gone, {}, c, quiet).e == Err::Missing && Find(env, L"LummyVisual").version == L"1.0.0", "a package missing on the server changes nothing");
        s.slow = 3; Control cc; Release b = rs; std::thread th([&] { Sleep(60); cc.pause = true; Sleep(400); cc.pause = false; });
        CHECK(Install(env, s.Url(), b, {}, cc, quiet), "pause and continue"); th.join();
        CHECK(Uninstall(env, L"SonataVisual", env.DefaultBase() + L"\\Sonata Visual", false) && Find(env, L"LummyVisual"), "uninstalling one leaves the other");
    }
    CHECK(Install(env, L"http://127.0.0.1:9", rs, {}, c, quiet).e == Err::Offline && !Find(env, L"SonataVisual") && !IsDirectory(env.DefaultBase() + L"\\Sonata Visual"), "without a server: clear error and nothing left behind");
    Installed in = Find(env, L"LummyVisual");
    CHECK(in && in.version == L"1.0.0" && !in.damaged && in.size == r1.installed && FileExists(lnk) && !IsDirectory(env.data + L"\\downloads"), "installed state, start menu shortcut and no leftovers");

    // ---- Cancel and resume
    {
        fs::remove_all(env.data + L"\\downloads"); Control cc; uint64_t first = 0; Release r = r1;
        Result e = Install(env, src, r, {}, cc, [&](Phase p, uint64_t d, uint64_t) { if (p == Phase::Download && d > r.size / 3) cc.cancel = true; });
        uint64_t part = 0; for (auto& f : fs::directory_iterator(env.data + L"\\downloads")) part = f.file_size();
        CHECK(e.e == Err::Cancelled && part > 0 && Find(env, L"LummyVisual").version == L"1.0.0", "cancelling keeps the installed version");
        Control c2; e = Install(env, src, r, {}, c2, [&](Phase p, uint64_t d, uint64_t) { if (p == Phase::Download && d && !first) first = d; });
        CHECK(e && first >= part, "the next attempt uses what was already downloaded");
    }

    // ---- Update, foreign files, damaged package, rollback
    Put(dir + L"\\notas del usuario.txt", "mine"); DeleteFileW(lnk.c_str());
    Release r2 = Pack(src, L"LummyVisual", L"1.1.0", { { L"LummyVisual.exe", app + "2" }, { L"Uninstall.exe", uni }, { L"plugins\\new.dll", "new" } });
    {
        std::wstring p = src + L"\\" + r2.package; std::string good = Read(p), broken = good; broken[broken.size() / 2] ^= 1; Put(p, broken);
        CHECK(Install(env, src, r2, {}, c, quiet).e == Err::Hash && Read(dir + L"\\LummyVisual.exe") == app, "a package with one wrong bit is refused");
        Release lie = r2; Control cc; Sha256File(p, cc, lie.sha256, [](uint64_t) {});
        Result e = Install(env, src, lie, {}, c, quiet); CHECK(!e && Find(env, L"LummyVisual").version == L"1.0.0", "a package that cannot be unpacked is refused (error %d)", (int)e.e);
        Put(p, good);
        HANDLE h = CreateFileW((dir + L"\\plugins\\old.dll").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        e = Install(env, src, r2, {}, c, quiet); CHECK(e.e == Err::Access && Find(env, L"LummyVisual").version == L"1.0.0" && !Find(env, L"LummyVisual").damaged, "a file in use: the previous version stays whole");
        CloseHandle(h);
        std::wstring cmd = L"\"" + dir + L"\\LummyVisual.exe\" --wait"; STARTUPINFOW si{ sizeof(si) }; PROCESS_INFORMATION pi{}; CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
        CHECK(Install(env, src, r2, {}, c, quiet).e == Err::Running && Uninstall(env, L"LummyVisual", dir, false).e == Err::Running, "an open app is detected before changing anything");
        TerminateProcess(pi.hProcess, 0); WaitForSingleObject(pi.hProcess, 5000); CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
        e = Install(env, src, r2, {}, c, quiet); in = Find(env, L"LummyVisual");
        CHECK(e && in.version == L"1.1.0" && !FileExists(dir + L"\\plugins\\old.dll") && FileExists(dir + L"\\plugins\\new.dll") && Read(dir + L"\\notas del usuario.txt") == "mine", "update replaces its files and keeps the user's (error %d, %ld)", (int)e.e, e.code);
        CHECK(!FileExists(lnk), "a shortcut the user deleted does not come back");
    }
    Put(dir + L"\\plugins\\new.dll", "xx"); CHECK(Find(env, L"LummyVisual").damaged && Install(env, src, r2, {}, c, quiet) && !Find(env, L"LummyVisual").damaged, "a damaged install is noticed and repaired");
    MoveFileW(dir.c_str(), (env.DefaultBase() + L"\\.vl-Lummy Visual.old").c_str()); CHECK(Find(env, L"LummyVisual") && IsDirectory(dir), "a swap cut by a power failure is recovered");

    // ---- Updates: the list of releases of a repository, one catalogue per product
    {
        const std::wstring rep = root + L"\\repo"; std::string list; Server s(rep); const std::wstring api = s.Url() + L"/releases";
        auto publish = [&](Release r, const std::wstring& tag, bool pre, const std::string& catVersion = "") {
            std::wstring d = rep + L"\\releases\\download\\" + tag; fs::create_directories(d); fs::copy_file(src + L"\\" + r.package, d + L"\\" + r.package, fs::copy_options::overwrite_existing);
            if (!catVersion.empty()) r.version = Utf8ToWide(catVersion);
            std::string j = "{\"format\":1,\"apps\":[" + entry(r) + "]}"; Put(d + L"\\catalog.json", j); Put(d + L"\\catalog.sig", sign(j));
            list = "{\"tag_name\":\"" + WideToUtf8(tag) + "\",\"draft\":false,\"prerelease\":" + (pre ? "true" : "false") + "}" + (list.empty() ? "" : "," + list); Put(rep + L"\\releases.json", "[" + list + "]");
        };
        // The test server gives files by name, so the list lives in releases.json; the engine asks for "releases".
        s.alias = { "releases", L"releases.json" };
        CHECK(LoadReleases(api, pub, true, L"", cat).e == Err::Missing, "a repository without releases is not an error of the network");
        auto lum = [&](const wchar_t* v, const char* mark) { return Pack(src, L"LummyVisual", v, { { L"LummyVisual.exe", app + mark }, { L"Uninstall.exe", uni }, { L"plugins\\a.dll", big } }); };
        publish(lum(L"1.2.0", "s"), L"lummyvisual-v1.2.0", false);
        Release r10 = lum(L"1.10.0", "3"); publish(r10, L"lummyvisual-v1.10.0-beta", true);
        publish(Pack(src, L"SonataVisual", L"2.0.0", { { L"SonataVisual.exe", app }, { L"Uninstall.exe", uni } }), L"sonatavisual-v2.0.0-beta", true);
        CHECK(LoadReleases(api, pub, true, L"", cat) && cat.size() == 2 && cat[0].version == L"1.10.0" && cat[0].beta && cat[1].version == L"2.0.0", "the newest version of each product, each with its own number");
        CHECK(LoadReleases(api, pub, false, L"", cat) && cat.size() == 1 && cat[0].version == L"1.2.0" && !cat[0].beta, "without trial versions only the stable one is offered");
        CHECK(LoadReleases(api, pub, true, L"SonataVisual", cat) && cat.size() == 1 && cat[0].id == L"SonataVisual", "an app only looks for itself");
        publish(rs, L"sonatavisual-v9.0.0-beta", true); CHECK(LoadReleases(api, pub, true, L"SonataVisual", cat).e == Err::Package, "a tag that promises another version than its signed catalogue is refused");
        LoadReleases(api, pub, true, L"LummyVisual", cat); Release up = cat[0]; const std::wstring st = root + L"\\update";
        CHECK(LoadReleases(s.Url() + L"/none/releases", pub, true, L"", cat).e == Err::Missing && LoadReleases(L"http://127.0.0.1:9/releases", pub, true, L"", cat).e == Err::Offline, "no repository and no connection are told apart");

        // Download with cuts, stopped halfway and continued
        s.cut = up.size / 4; s.cuts = 2; Control stop; Result e = Stage(up, st, stop, [&](Phase p, uint64_t d, uint64_t) { if (p == Phase::Download && d > up.size / 2) stop.cancel = true; });
        CHECK(e.e == Err::Cancelled && !FileExists(st + L"\\" + up.package) && Find(env, L"LummyVisual").version == L"1.1.0", "a download that stops halfway touches nothing");
        s.cuts = 0; uint64_t first = 0; Put(st + L"\\Old-0.1.cab", "x");
        e = Stage(up, st, c, [&](Phase p, uint64_t d, uint64_t) { if (p == Phase::Download && d && !first) first = d; });
        CHECK(e && first > up.size / 4 && !FileExists(st + L"\\Old-0.1.cab"), "it continues later and removes older downloads (error %d)", (int)e.e);
        size_t n0 = s.asked.size(); CHECK(Stage(up, st, c, quiet) && s.asked.size() == n0, "a finished download is not repeated");
        std::string whole = Read(st + L"\\" + up.package), hurt = whole; hurt[100] ^= 1; Put(st + L"\\" + up.package, hurt);
        CHECK(Stage(up, st, c, quiet) && Read(st + L"\\" + up.package) == whole, "a damaged download is fetched again");
        { std::wstring f = rep + L"\\releases\\download\\lummyvisual-v1.10.0-beta\\" + up.package; Put(f, hurt); fs::remove_all(st); CHECK(Stage(up, st, c, quiet).e == Err::Hash && !FileExists(st + L"\\" + up.package), "a package that does not match the signed catalogue is thrown away"); Put(f, whole); Stage(up, st, c, quiet); }

        // What Update.exe does with it
        const std::wstring ini = UserDataDir(env, L"LummyVisual") + L"\\settings.ini"; Put(ini, "volume=33\n");
        CHECK(LoadCatalog(st, pub, cat) && cat.size() == 1, "the updater checks the signature again");
        Options o; o.dir = dir; o.keepOld = true;
        e = Install(env, st, cat[0], o, c, quiet); const std::wstring old = env.DefaultBase() + L"\\.vl-Lummy Visual.old";
        CHECK(e && Find(env, L"LummyVisual").version == L"1.10.0" && IsDirectory(old) && Read(dir + L"\\notas del usuario.txt") == "mine" && Read(ini) == "volume=33\n", "updates and keeps settings, own files and the previous version (error %d)", (int)e.e);
        e = Rollback(env, L"LummyVisual", dir);
        CHECK(e && Find(env, L"LummyVisual").version == L"1.1.0" && !Find(env, L"LummyVisual").damaged && !IsDirectory(old) && Read(dir + L"\\notas del usuario.txt") == "mine" && Read(ini) == "volume=33\n", "a version that does not open goes back whole (error %d, %ld)", (int)e.e, e.code);
        CHECK(Rollback(env, L"LummyVisual", dir).e == Err::Missing, "without a previous version there is nothing to go back to");
        Install(env, st, cat[0], o, c, quiet); Commit(dir); CHECK(!IsDirectory(old) && Find(env, L"LummyVisual").version == L"1.10.0", "once it works the previous one is removed");
        o.dir = root + L"\\nowhere"; CHECK(Install(env, st, cat[0], o, c, quiet).e == Err::Missing && !IsDirectory(o.dir), "it never installs where the app was not");
        // Two at the same time
        std::atomic<bool> in1{ false }, go{ false }; Result r1st, r2nd; o.dir = dir;
        std::thread a([&] { CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); Control k; r1st = Install(env, st, cat[0], o, k, [&](Phase p, uint64_t, uint64_t) { if (p == Phase::Install) { in1 = true; while (!go) Sleep(5); } }); });
        while (!in1) Sleep(5);
        r2nd = Install(env, st, cat[0], o, c, quiet); Result r3 = Uninstall(env, L"LummyVisual", dir, false); go = true; a.join(); Commit(dir);
        CHECK(r1st && r2nd.e == Err::Busy && r3.e == Err::Busy, "two installations of the same app never run together");

        // Visual Library replaces itself
        const std::wstring self = root + L"\\self\\VisualLibrary.exe", neu = root + L"\\VisualLibrary-new.exe"; Put(self, app); Put(neu, app + "new");
        std::wstring cmd = L"\"" + self + L"\" --wait"; STARTUPINFOW si{ sizeof(si) }; PROCESS_INFORMATION pi{}; CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
        CHECK(ReplaceProgram(neu, self) && Read(self) == app + "new", "Visual Library takes the place of a copy that is still closing");
        TerminateProcess(pi.hProcess, 0); WaitForSingleObject(pi.hProcess, 5000); CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
        CHECK(!ReplaceProgram(root + L"\\missing.exe", self) && Read(self) == app + "new" && !FileExists(self + L".new"), "if it fails the previous program stays");
        // As it was for the checks below
        Uninstall(env, L"LummyVisual", dir, true); fs::remove_all(dir); Install(env, src, r2, {}, c, quiet); Put(dir + L"\\notas del usuario.txt", "mine");
    }

    // ---- Malicious package and foreign folder
    {
        Release e = Pack(src, L"FramedVisual", L"1.0.0", { { L"..\\..\\evil.txt", "x" }, { L"FramedVisual.exe", app }, { L"Uninstall.exe", uni } }); Result q = Install(env, src, e, {}, c, quiet);
        CHECK(!q && !FileExists(env.data + L"\\evil.txt") && !FileExists(env.DefaultBase() + L"\\evil.txt") && !Find(env, L"FramedVisual"), "names that leave the folder are refused (error %d)", (int)q.e);
        std::wstring other = root + L"\\mine"; Put(other + L"\\Framed Visual\\foto.txt", "keep");
        Release f = Pack(src, L"FramedVisual", L"1.0.1", { { L"FramedVisual.exe", app }, { L"Uninstall.exe", uni } });
        CHECK(Install(env, src, f, { other }, c, quiet).e == Err::Foreign && Read(other + L"\\Framed Visual\\foto.txt") == "keep", "a folder with other files is not touched");
        std::wstring ch = root + L"\\Elegida ñ"; CHECK(Install(env, src, f, { ch, true }, c, quiet) && Find(env, L"FramedVisual").dir == ch + L"\\Framed Visual" && FileExists(env.desktop + L"\\Framed Visual.lnk"), "chosen folder and desktop shortcut");
        Put(UserDataDir(env, L"FramedVisual") + L"\\settings.ini", "a=1");
        CHECK(Uninstall(env, L"FramedVisual", ch + L"\\Framed Visual", true) && !IsDirectory(ch + L"\\Framed Visual") && !FileExists(env.desktop + L"\\Framed Visual.lnk") && !IsDirectory(UserDataDir(env, L"FramedVisual")) && IsDirectory(ch), "uninstall with its data, asked for");
    }
    Put(UserDataDir(env, L"LummyVisual") + L"\\settings.ini", "a=1");
    CHECK(Uninstall(env, L"LummyVisual", dir, false) && !Find(env, L"LummyVisual") && !FileExists(dir + L"\\LummyVisual.exe") && !IsDirectory(dir + L"\\plugins") && Read(dir + L"\\notas del usuario.txt") == "mine" && FileExists(UserDataDir(env, L"LummyVisual") + L"\\settings.ini"), "uninstall keeps preferences and the user's own files");
    printf(bad ? "%d FAILED\n" : "all passed\n", bad);
    return bad != 0;
}
