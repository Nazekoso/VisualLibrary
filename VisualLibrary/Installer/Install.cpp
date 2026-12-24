#include "Core.h"
#include "../../Shared/CommonInfrastructure/Settings.h"
#include "../../Shared/CommonInfrastructure/Log.h"
#include "../../Shared/WindowsIntegration/Assoc.h"
#include <fdi.h>
#include <fcntl.h>
#include <io.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <tlhelp32.h>
#include <propkey.h>
#include <propvarutil.h>
#include <filesystem>
#include <set>

namespace fs = std::filesystem;

namespace vl {
namespace {
const wchar_t* kArp = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\VisualLibrary.";
const wchar_t* kList = L"install.txt";       // what was installed: header lines, then "size<TAB>relative path"

Result Last(Err e) { DWORD c = GetLastError(); return { c == ERROR_ACCESS_DENIED || c == ERROR_SHARING_VIOLATION ? Err::Access : c == ERROR_DISK_FULL ? Err::Space : e, (long)c }; }
std::wstring ParentOf(const std::wstring& p) { size_t i = p.find_last_of(L'\\'); return i == std::wstring::npos ? p : p.substr(0, i); }
// Staging and previous version live beside the final folder (same volume, so the swap is a rename).
std::wstring Side(const std::wstring& dir, const wchar_t* ext) { return ParentOf(dir) + L"\\.vl-" + FileNameOf(dir) + ext; }
bool Wipe(const std::wstring& dir) { std::error_code e; fs::remove_all(dir, e); return !IsDirectory(dir); }     // only for those two folders
bool SafeRel(const std::wstring& r) {
    if (r.empty() || r.find_first_of(L":*?\"<>|/") != std::wstring::npos) return false;
    for (size_t p = 0; p <= r.size();) {
        size_t e = std::min(r.find(L'\\', p), r.size()); std::wstring s = r.substr(p, e - p);
        if (s.empty() || s.back() == L'.' || s.back() == L' ') return false;
        p = e + 1;
    }
    return true;
}
// An antivirus may hold new files for a moment.
bool MovePatient(const std::wstring& a, const std::wstring& b) { BOOL ok = FALSE; for (int i = 0; i < 40 && !(ok = MoveFileExW(a.c_str(), b.c_str(), 0)); ++i) Sleep(150); return ok; }
uint64_t FreeSpace(std::wstring dir) {
    while (!IsDirectory(dir) && ParentOf(dir) != dir) dir = ParentOf(dir);
    ULARGE_INTEGER f{};
    return GetDiskFreeSpaceExW((dir + L"\\").c_str(), &f, nullptr, nullptr) ? f.QuadPart : UINT64_MAX;
}
bool SameVolume(const std::wstring& a, const std::wstring& b) { wchar_t x[MAX_PATH]{}, y[MAX_PATH]{}; GetVolumePathNameW(a.c_str(), x, MAX_PATH); GetVolumePathNameW(b.c_str(), y, MAX_PATH); return _wcsicmp(x, y) == 0; }

// ---- Cabinet ------------------------------------------------------------------
struct Cab { std::wstring cab, dir; Control* c; std::vector<std::pair<std::wstring, uint64_t>>* files; const std::function<void(uint64_t)>* at; uint64_t done = 0; HANDLE out = nullptr; Result err; };
thread_local Cab* g_cab = nullptr;
void* DIAMONDAPI CAlloc(ULONG n) { return malloc(n); }
void DIAMONDAPI CFree(void* p) { free(p); }
INT_PTR DIAMONDAPI COpen(char*, int, int) { HANDLE h = CreateFileW(g_cab->cab.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr); return h == INVALID_HANDLE_VALUE ? -1 : (INT_PTR)h; }
UINT DIAMONDAPI CRead(INT_PTR h, void* p, UINT n) { DWORD g = 0; return ReadFile((HANDLE)h, p, n, &g, nullptr) ? g : (UINT)-1; }
UINT DIAMONDAPI CWrite(INT_PTR h, void* p, UINT n) {
    while (g_cab->c->pause && !g_cab->c->cancel) Sleep(40);
    if (g_cab->c->cancel) { g_cab->err = { Err::Cancelled }; return (UINT)-1; }
    DWORD g = 0;
    if (!WriteFile((HANDLE)h, p, n, &g, nullptr) || g != n) { g_cab->err = Last(Err::Disk); return (UINT)-1; }
    (*g_cab->at)(g_cab->done += g);
    return g;
}
int DIAMONDAPI CClose(INT_PTR h) { return CloseHandle((HANDLE)h) ? 0 : -1; }
long DIAMONDAPI CSeek(INT_PTR h, long d, int from) { return (long)SetFilePointer((HANDLE)h, d, nullptr, from == SEEK_SET ? FILE_BEGIN : from == SEEK_CUR ? FILE_CURRENT : FILE_END); }
INT_PTR DIAMONDAPI CNotify(FDINOTIFICATIONTYPE t, PFDINOTIFICATION n) {
    Cab& k = *g_cab;
    if (t == fdintCOPY_FILE) {
        wchar_t w[512]{}; MultiByteToWideChar(n->attribs & _A_NAME_IS_UTF ? CP_UTF8 : CP_ACP, 0, n->psz1, -1, w, 511);
        std::wstring rel = w;
        if (!SafeRel(rel)) { k.err = { Err::Package }; return -1; }
        std::wstring full = k.dir + L"\\" + rel;
        SHCreateDirectoryExW(nullptr, ParentOf(full).c_str(), nullptr);
        HANDLE h = CreateFileW(full.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) { k.err = Last(Err::Disk); return -1; }
        k.files->push_back({ rel, (uint64_t)(uint32_t)n->cb }); k.out = h;
        return (INT_PTR)h;
    }
    if (t == fdintCLOSE_FILE_INFO) {
        FILETIME l, f;
        if (DosDateTimeToFileTime(n->date, n->time, &l) && LocalFileTimeToFileTime(&l, &f)) SetFileTime((HANDLE)n->hf, &f, &f, &f);
        CloseHandle((HANDLE)n->hf); k.out = nullptr;
        return TRUE;
    }
    return t == fdintNEXT_CABINET ? -1 : 0;     // packages are a single cabinet
}

// ---- Windows integration --------------------------------------------------------
bool Shortcut(const std::wstring& lnk, const std::wstring& exe, const std::wstring& id) {
    SHCreateDirectoryExW(nullptr, ParentOf(lnk).c_str(), nullptr);
    ComPtr<IShellLinkW> l; ComPtr<IPropertyStore> ps; ComPtr<IPersistFile> pf;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&l)))) return false;
    l->SetPath(exe.c_str()); l->SetWorkingDirectory(ParentOf(exe).c_str());
    PROPVARIANT v;
    if (SUCCEEDED(l.As(&ps)) && SUCCEEDED(InitPropVariantFromString((L"VisualLibrary." + id).c_str(), &v))) { ps->SetValue(PKEY_AppUserModel_ID, v); ps->Commit(); PropVariantClear(&v); }
    if (FAILED(l.As(&pf)) || FAILED(pf->Save(lnk.c_str(), TRUE))) return false;
    SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW, lnk.c_str(), nullptr);
    return true;
}
std::wstring TargetOf(const std::wstring& lnk) {
    ComPtr<IShellLinkW> l; ComPtr<IPersistFile> pf; wchar_t p[2048]{};
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&l))) || FAILED(l.As(&pf)) || FAILED(pf->Load(lnk.c_str(), STGM_READ))) return L"";
    l->GetPath(p, 2048, nullptr, SLGP_RAWPATH);
    return p;
}
void RemoveShortcut(const std::wstring& lnk, const std::wstring& dir) {      // only ours: it must point into that folder
    std::wstring t = ToLower(TargetOf(lnk)), d = ToLower(dir) + L"\\";
    if (t.compare(0, d.size(), d) == 0 && DeleteFileW(lnk.c_str())) SHChangeNotify(SHCNE_DELETE, SHCNF_PATHW, lnk.c_str(), nullptr);
}
// "Installed apps" in Windows Settings.
// In Program Files the app is for everyone: its entries go to HKLM and the shared Start menu.
HKEY ArpRoot(const std::wstring& dir) { return MachineWide(dir) ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER; }
std::wstring StartMenu(const Env& e, const std::wstring& dir) { return e.real && MachineWide(dir) ? KnownFolder(FOLDERID_CommonPrograms) : e.startMenu; }
bool WriteArp(const AppDef& a, const Release& r, const std::wstring& dir, uint64_t size) {
    HKEY k;
    if (RegCreateKeyExW(ArpRoot(dir), (std::wstring(kArp) + a.id).c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr)) return false;
    bool ok = true;
    auto s = [&](const wchar_t* n, const std::wstring& v) { ok = !RegSetValueExW(k, n, 0, REG_SZ, (const BYTE*)v.c_str(), (DWORD)(v.size() + 1) * 2) && ok; };
    auto d = [&](const wchar_t* n, DWORD v) { ok = !RegSetValueExW(k, n, 0, REG_DWORD, (const BYTE*)&v, 4) && ok; };
    s(L"DisplayName", a.name); s(L"DisplayVersion", r.version); s(L"Publisher", L"Visual Library"); s(L"InstallLocation", dir); s(L"DisplayIcon", dir + L"\\" + r.exe);
    s(L"UninstallString", L"\"" + dir + L"\\Uninstall.exe\""); s(L"QuietUninstallString", L"\"" + dir + L"\\Uninstall.exe\" --quiet");
    d(L"EstimatedSize", (DWORD)(size / 1024)); d(L"NoModify", 1); d(L"NoRepair", 1);
    RegCloseKey(k);
    return ok;
}
std::wstring ArpDir(const std::wstring& id, HKEY root) { wchar_t b[1024]{}; DWORD n = sizeof(b); return RegGetValueW(root, (std::wstring(kArp) + id).c_str(), L"InstallLocation", RRF_RT_REG_SZ, nullptr, b, &n) ? L"" : b; }
std::wstring PlaceFile(const Env& e, const std::wstring& id) { return e.data + L"\\installed\\" + id + L".txt"; }

bool WriteInstall(const std::wstring& dir, const Release& r, const std::vector<std::pair<std::wstring, uint64_t>>& files) {
    std::wstring t = L"VisualLibrary 1\n" + r.id + L"\n" + r.version + L"\n" + r.exe + L"\n";
    for (auto& f : files) t += std::to_wstring(f.second) + L"\t" + f.first + L"\n";
    return Settings::WriteTextAtomic(dir + L"\\" + kList, t);
}
void RemoveEmptyDirs(const std::wstring& root, const std::vector<std::wstring>& files) {
    std::set<std::wstring, std::greater<>> dirs;                               // deepest first
    for (auto& f : files) for (std::wstring d = f; d.find(L'\\') != std::wstring::npos;) { d = ParentOf(d); dirs.insert(d); }
    for (auto& d : dirs) RemoveDirectoryW((root + L"\\" + d).c_str());
}
// One operation at a time per folder, also between Visual Library and the updater of each app.
struct Lock {
    HANDLE h; bool ok;
    explicit Lock(const std::wstring& dir) {
        wchar_t n[64]; swprintf_s(n, L"Local\\VisualLibrary.%016llx", (unsigned long long)std::hash<std::wstring>{}(ToLower(dir)));
        h = CreateMutexW(nullptr, FALSE, n); DWORD w = h ? WaitForSingleObject(h, 0) : WAIT_FAILED;
        ok = w == WAIT_OBJECT_0 || w == WAIT_ABANDONED;
    }
    ~Lock() { if (ok) ReleaseMutex(h); if (h) CloseHandle(h); }
};
// Whatever the user kept inside the app's folder goes to the new one. False if something could not be moved.
bool KeepForeignFiles(const std::wstring& old, const std::wstring& dir, const std::vector<std::wstring>& ours) {
    std::set<std::wstring> known{ kList }; for (auto& f : ours) known.insert(ToLower(f));
    std::error_code ec; bool all = true;
    for (auto it = fs::recursive_directory_iterator(old, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (it->is_directory(ec)) continue;
        std::wstring rel = it->path().wstring().substr(old.size() + 1);
        if (known.count(ToLower(rel))) continue;
        std::wstring to = dir + L"\\" + rel; SHCreateDirectoryExW(nullptr, ParentOf(to).c_str(), nullptr);
        if (!CopyFileW(it->path().c_str(), to.c_str(), TRUE)) all = false;
    }
    return all && !ec;
}
}

std::wstring Env::DefaultBase() const { return (real ? KnownFolder(FOLDERID_ProgramFiles) : data) + L"\\Visual Library"; }   // for everyone on the computer
Env RealEnv() { return { KnownFolder(FOLDERID_LocalAppData) + L"\\" + kSelf.name, KnownFolder(FOLDERID_Programs), KnownFolder(FOLDERID_Desktop), KnownFolder(FOLDERID_LocalAppData), true }; }
Env FolderEnv(const std::wstring& d) { return { d, d + L"\\StartMenu", d + L"\\Desktop", d + L"\\AppData", false }; }
std::wstring UserDataDir(const Env& e, const std::wstring& id) { auto* a = FindApp(id); return a && !e.appData.empty() ? e.appData + L"\\" + a->name : L""; }

Result ExtractCab(const std::wstring& cab, const std::wstring& dir, Control& c, std::vector<std::pair<std::wstring, uint64_t>>& files, const std::function<void(uint64_t)>& at) {
    Cab k{ cab, dir, &c, &files, &at }; g_cab = &k;
    ERF erf{}; HFDI h = FDICreate(CAlloc, CFree, COpen, CRead, CWrite, CClose, CSeek, cpuUNKNOWN, &erf);
    char name[] = "p", path[] = "";
    bool ok = h && FDICopy(h, name, path, 0, CNotify, nullptr, nullptr);
    if (h) FDIDestroy(h);
    g_cab = nullptr;                                    // FDI itself closes the file it was writing when it fails
    return ok && !files.empty() ? Result{} : k.err.e != Err::None ? k.err : Result{ Err::Package, erf.erfOper };
}

bool ReadInstall(const std::wstring& dir, const std::wstring& id, Installed& out, std::vector<std::wstring>* files) {
    std::wstring t = Settings::ReadText(dir + L"\\" + kList); size_t p = 0; bool exe = false;
    auto line = [&](std::wstring& s) { if (p >= t.size()) return false; size_t e = std::min(t.find(L'\n', p), t.size()); s = t.substr(p, e - p); if (!s.empty() && s.back() == L'\r') s.pop_back(); p = e + 1; return true; };
    std::wstring head, who, s; Installed r; r.dir = dir;
    if (!line(head) || head != L"VisualLibrary 1" || !line(who) || (!id.empty() && who != id) || !FindApp(who) || !line(r.version) || !line(r.exe)) return false;
    std::vector<std::wstring> list;
    while (line(s)) {
        size_t tab = s.find(L'\t'); if (tab == std::wstring::npos) continue;
        std::wstring rel = s.substr(tab + 1); if (!SafeRel(rel)) return false;
        uint64_t size = _wcstoui64(s.c_str(), nullptr, 10);
        exe = exe || rel == r.exe;
        WIN32_FILE_ATTRIBUTE_DATA a{};
        if (!GetFileAttributesExW((dir + L"\\" + rel).c_str(), GetFileExInfoStandard, &a) || ((uint64_t)a.nFileSizeHigh << 32 | a.nFileSizeLow) != size) r.damaged = true;
        r.size += size; list.push_back(rel);
    }
    if (!exe) return false;
    out = r; if (files) *files = list;
    return true;
}

Installed Find(const Env& env, const std::wstring& id) {
    Installed r;
    std::wstring d = Settings::ReadText(PlaceFile(env, id)); while (!d.empty() && (d.back() == L'\n' || d.back() == L'\r')) d.pop_back();
    if (!d.empty()) { Recover(d); if (ReadInstall(d, id, r)) return r; }
    if (env.real) for (HKEY k : { HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER }) if (!(d = ArpDir(id, k)).empty()) { Recover(d); if (ReadInstall(d, id, r)) break; }
    return r;
}

std::vector<DWORD> RunningFrom(const std::wstring& dir) {
    std::vector<DWORD> v; std::wstring d = ToLower(dir) + L"\\", b(32768, 0);
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0); PROCESSENTRY32W e{ sizeof(e) };
    for (BOOL ok = Process32FirstW(s, &e); ok; ok = Process32NextW(s, &e)) {
        HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, e.th32ProcessID); if (!p) continue;
        DWORD n = (DWORD)b.size();
        if (QueryFullProcessImageNameW(p, 0, b.data(), &n) && ToLower(b.substr(0, n)).compare(0, d.size(), d) == 0) v.push_back(e.th32ProcessID);
        CloseHandle(p);
    }
    CloseHandle(s);
    return v;
}
bool CloseRunning(const std::wstring& dir, int ms) {
    auto v = RunningFrom(dir);
    EnumWindows([](HWND h, LPARAM l) -> BOOL {
        DWORD p = 0; GetWindowThreadProcessId(h, &p); auto& v = *(std::vector<DWORD>*)l;
        if (std::find(v.begin(), v.end(), p) != v.end() && !GetWindow(h, GW_OWNER) && (GetWindowLongW(h, GWL_STYLE) & WS_CAPTION) == WS_CAPTION) PostMessageW(h, WM_CLOSE, 0x564C /* kCloseForReal */, 0);
        return TRUE;
    }, (LPARAM)&v);
    for (int t = 0; t < ms; t += 100) { if (RunningFrom(dir).empty()) return true; Sleep(100); }
    return RunningFrom(dir).empty();
}

void Recover(const std::wstring& dir) {
    // The swap was cut between its two moves: the previous version is still whole beside it.
    std::wstring old = Side(dir, L".old"); Installed i;
    if (!IsDirectory(dir) && IsDirectory(old) && ReadInstall(old, L"", i)) MoveFileExW(old.c_str(), dir.c_str(), 0);
}

Result Install(const Env& env, const std::wstring& source, const Release& r, const Options& o, Control& c, const Progress& p) {
    const AppDef* a = FindApp(r.id);
    if (!a) return { Err::Package };
    p(Phase::Prepare, 0, 0);
    Installed was, any;
    if (o.dir.empty()) was = Find(env, r.id); else if (!ReadInstall(o.dir, r.id, was)) return { Err::Missing };
    std::wstring base = o.base.empty() ? env.DefaultBase() : o.base; while (!base.empty() && base.back() == L'\\') base.pop_back();
    std::wstring moved;                                                         // a copy only for this user, going to Program Files
    if (o.move && was && ToLower(was.dir) != ToLower(base + L"\\" + a->name)) {
        if (!RunningFrom(was.dir).empty()) return { Err::Running };
        moved = was.dir; was = {};
    }
    std::wstring dir = was ? was.dir : base + L"\\" + a->name;                 // updates stay where they are
    std::wstring neu = Side(dir, L".new"), ready = Side(dir, L".ready"), old = Side(dir, L".old"), down = env.data + L"\\downloads", part = down + L"\\" + r.package + L"." + r.sha256.substr(0, 8) + L".part";
    Lock lock(dir); if (!lock.ok) return { Err::Busy };
    // A folder with someone else's files is never touched.
    std::error_code ec;
    if (!was && IsDirectory(dir) && !ReadInstall(dir, r.id, any) && !fs::is_empty(dir, ec)) return { Err::Foreign };
    if (IsDirectory(dir) && !RunningFrom(dir).empty()) return { Err::Running };
    SHCreateDirectoryExW(nullptr, down.c_str(), nullptr); SHCreateDirectoryExW(nullptr, ParentOf(dir).c_str(), nullptr);
    struct Clean {                                      // a partial download with data stays, to continue it later
        std::wstring neu, ready, down, part;
        ~Clean() { std::error_code e; Wipe(neu); Wipe(ready); if (fs::file_size(part, e) == 0 && !e) DeleteFileW(part.c_str()); RemoveDirectoryW(down.c_str()); }
    } clean{ neu, ready, down, part };
    Wipe(neu); Wipe(ready); if (IsDirectory(dir)) Wipe(old);
    if (!CreateDirectoryW(neu.c_str(), nullptr)) return Last(Err::Access);
    const uint64_t margin = 32ull << 20;
    uint64_t needDown = r.size, needDir = r.installed;
    if (SameVolume(down, neu)) needDown = needDir = r.size + r.installed;
    if (FreeSpace(down) < needDown + margin || FreeSpace(neu) < needDir + margin) return { Err::Space };

    Result e;
    for (int turn = 0; turn < 2; ++turn) {
        p(Phase::Download, 0, r.size);
        e = FetchFile(source, r.package, part, r.size, c, [&](uint64_t n) { p(Phase::Download, n, r.size); });
        if (!e && e.e != Err::Hash) return e;
        if (e) {
            std::wstring hex; p(Phase::Verify, 0, r.size);
            if (!Sha256File(part, c, hex, [&](uint64_t n) { p(Phase::Verify, n, r.size); })) return c.cancel ? Result{ Err::Cancelled } : Last(Err::Disk);
            if (hex == r.sha256) break;
            e = { Err::Hash };
        }
        DeleteFileW(part.c_str());                      // damaged, perhaps an old partial download: once more from zero
    }
    if (!e) return e;

    p(Phase::Install, 0, r.installed);
    std::vector<std::pair<std::wstring, uint64_t>> files;
    if (e = ExtractCab(part, neu, c, files, [&](uint64_t n) { p(Phase::Install, n, r.installed); }); !e) return e;
    if (!FileExists(neu + L"\\" + r.exe) || !FileExists(neu + L"\\Uninstall.exe")) return { Err::Package };
    if (!WriteInstall(neu, r, files)) return Last(Err::Disk);
    if (c.cancel) return { Err::Cancelled };

    // From here it finishes or goes back; it cannot be cancelled halfway.
    p(Phase::Configure, 0, 0);
    bool had = IsDirectory(dir);
    if (had && !RunningFrom(dir).empty()) return { Err::Running };
    std::vector<std::wstring> before; if (had) ReadInstall(dir, r.id, any, &before);
    // Waits for the antivirus before touching the installed version, so the swap itself is two renames.
    if (!MovePatient(neu, ready)) return Last(Err::Access);
    if (had && !MoveFileExW(dir.c_str(), old.c_str(), 0)) return Last(Err::Access);
    auto undo = [&](Result why) { Wipe(dir); if (had) MovePatient(old, dir); return why; };
    if (!MovePatient(ready, dir)) { Result w = Last(Err::Access); return undo(w); }
    if (had && !KeepForeignFiles(old, dir, before)) return undo({ Err::Disk });
    std::wstring place = PlaceFile(env, r.id);
    SHCreateDirectoryExW(nullptr, ParentOf(place).c_str(), nullptr);
    if (!Settings::WriteTextAtomic(place, dir)) { Result w = Last(Err::Access); return undo(w); }
    uint64_t size = 0; for (auto& f : files) size += f.second;
    if (env.real && !WriteArp(*a, r, dir, size)) { if (!had) RegDeleteTreeW(ArpRoot(dir), (std::wstring(kArp) + r.id).c_str()); return undo({ Err::Access }); }
    // Shortcuts are made the first time only, so one that the user deleted does not come back with an update.
    if (!was) {
        std::wstring exe = dir + L"\\" + r.exe;
        if (!Shortcut(StartMenu(env, dir) + L"\\" + a->name + L".lnk", exe, r.id)) Log("install", "start menu shortcut failed");
        if (o.desktop && !Shortcut(env.desktop + L"\\" + a->name + L".lnk", exe, r.id)) Log("install", "desktop shortcut failed");
    }
    // The app tells Windows which files it opens ("Open with"), in its own language. If it cannot, it does so when it first opens.
    if (env.real) {
        std::wstring exe = dir + L"\\" + r.exe, cmd = L"\"" + exe + L"\" --register";
        STARTUPINFOW si{ sizeof(si) }; PROCESS_INFORMATION pi{};
        if (CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi)) {
            WaitForSingleObject(pi.hProcess, 15000); CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
        } else Log("install", "could not register the file types", (long)GetLastError());
    }
    if (had && !o.keepOld) Wipe(old);
    DeleteFileW(part.c_str());
    // The new copy works: the old one (and its entries for this user only) goes away. Its library and settings stay.
    if (!moved.empty()) if (Result u = Uninstall(env, r.id, moved, false); !u) Log("install", "the previous copy was not removed", (long)u.e);
    p(Phase::Done, 1, 1);
    return {};
}

void Commit(const std::wstring& dir) { if (IsDirectory(dir)) Wipe(Side(dir, L".old")); }

Result Rollback(const Env& env, const std::wstring& id, const std::wstring& dir) {
    Lock lock(dir); if (!lock.ok) return { Err::Busy };
    std::wstring old = Side(dir, L".old"), bad = Side(dir, L".bad"); Installed i; const AppDef* a = FindApp(id);
    if (!a || !ReadInstall(old, id, i)) return { Err::Missing };
    if (!RunningFrom(dir).empty()) return { Err::Running };
    Wipe(bad);
    if (IsDirectory(dir) && !MovePatient(dir, bad)) return Last(Err::Access);
    if (!MovePatient(old, dir)) { Result w = Last(Err::Access); MoveFileExW(bad.c_str(), dir.c_str(), 0); return w; }
    Wipe(bad);
    Release r; r.version = i.version; r.exe = i.exe;
    if (env.real) WriteArp(*a, r, dir, i.size);
    return {};
}

Result Stage(const Release& r, const std::wstring& dir, Control& c, const Progress& p) {
    p(Phase::Prepare, 0, 0);
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    const std::wstring file = dir + L"\\" + r.package, name = r.package + L"." + r.sha256.substr(0, 8) + L".part", part = dir + L"\\" + name;
    std::error_code ec; std::vector<fs::path> other;
    for (auto& f : fs::directory_iterator(dir, ec)) if (auto n = f.path().filename().wstring(); f.is_regular_file(ec) && n != r.package && n != name) other.push_back(f.path());
    for (auto& f : other) fs::remove(f, ec);              // leftovers of an earlier version
    auto good = [&](const std::wstring& f) { std::wstring hex; p(Phase::Verify, 0, r.size); return Sha256File(f, c, hex, [&](uint64_t n) { p(Phase::Verify, n, r.size); }) && hex == r.sha256; };
    if (!(FileExists(file) && fs::file_size(file, ec) == r.size && good(file))) {
        if (c.cancel) return { Err::Cancelled };
        fs::remove(file, ec);
        if (FreeSpace(dir) < r.size + (32ull << 20)) return { Err::Space };
        Result e;
        for (int turn = 0; turn < 2; ++turn) {
            p(Phase::Download, 0, r.size);
            e = FetchFile(r.source, r.package, part, r.size, c, [&](uint64_t n) { p(Phase::Download, n, r.size); });
            if (!e && e.e != Err::Hash) return e;
            if (e && good(part)) break;
            if (c.cancel) return { Err::Cancelled };
            e = { Err::Hash }; fs::remove(part, ec);      // damaged: once more from zero
        }
        if (!e) return e;
        if (!MoveFileExW(part.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING)) return Last(Err::Disk);
    }
    auto put = [&](const wchar_t* n, const std::string& s) {
        HANDLE h = CreateFileW((dir + L"\\" + n).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr); DWORD w = 0;
        if (h == INVALID_HANDLE_VALUE) return false;
        BOOL ok = WriteFile(h, s.data(), (DWORD)s.size(), &w, nullptr) && w == s.size(); CloseHandle(h);
        return ok == TRUE;
    };
    if (!put(L"catalog.json", r.json) || !put(L"catalog.sig", r.sig)) return Last(Err::Disk);
    p(Phase::Done, 1, 1);
    return {};
}

Result ReplaceProgram(const std::wstring& file, const std::wstring& target) {
    Lock lock(target); if (!lock.ok) return { Err::Busy };
    std::wstring neu = target + L".new", old = target + L".old";
    if (!CopyFileW(file.c_str(), neu.c_str(), FALSE)) { Result w = Last(Err::Access); DeleteFileW(neu.c_str()); return w; }
    DeleteFileW(old.c_str());
    // The program that asked for this may still be closing.
    BOOL ok = FALSE; DWORD e = 0;
    for (int i = 0; i < 60 && !(ok = ReplaceFileW(target.c_str(), neu.c_str(), old.c_str(), 0, nullptr, nullptr)); ++i) {
        e = GetLastError();
        if (!FileExists(target) && FileExists(old)) MoveFileExW(old.c_str(), target.c_str(), 0);
        Sleep(200);
    }
    if (!ok) { DeleteFileW(neu.c_str()); SetLastError(e); return Last(Err::Access); }
    DeleteFileW(old.c_str());                             // or the next time it opens, if it is still in use
    return {};
}

Result Uninstall(const Env& env, const std::wstring& id, const std::wstring& dir, bool userData) {
    Lock lock(dir); if (!lock.ok) return { Err::Busy };
    const AppDef* a = FindApp(id); Installed i; std::vector<std::wstring> files;
    if (!a || !ReadInstall(dir, id, i, &files)) return { Err::Missing };
    if (!RunningFrom(dir).empty()) return { Err::Running };
    // Moving the folder first tells whether everything can go; if something is in use, nothing has changed yet.
    std::wstring old = Side(dir, L".old"); Wipe(old);
    if (!MoveFileExW(dir.c_str(), old.c_str(), 0)) return Last(Err::Access);
    files.push_back(kList);
    for (auto& f : files) { std::wstring x = old + L"\\" + f; SetFileAttributesW(x.c_str(), FILE_ATTRIBUTE_NORMAL); DeleteFileW(x.c_str()); }
    RemoveEmptyDirs(old, files);
    if (!RemoveDirectoryW(old.c_str())) MoveFileExW(old.c_str(), dir.c_str(), 0);       // the user's own files stay
    if (FileNameOf(ParentOf(dir)) == L"Visual Library") RemoveDirectoryW(ParentOf(dir).c_str());    // only if it is empty
    RemoveShortcut(env.startMenu + L"\\" + a->name + L".lnk", dir); RemoveShortcut(StartMenu(env, dir) + L"\\" + a->name + L".lnk", dir); RemoveShortcut(env.desktop + L"\\" + a->name + L".lnk", dir);
    auto same = [](std::wstring a, std::wstring b) { while (!a.empty() && (a.back() == L'\n' || a.back() == L'\r')) a.pop_back(); return ToLower(a) == ToLower(b); };
    if (same(Settings::ReadText(PlaceFile(env, id)), dir)) { DeleteFileW(PlaceFile(env, id).c_str()); RemoveDirectoryW(ParentOf(PlaceFile(env, id)).c_str()); }   // not the one of a newer copy
    if (env.real) { if (same(ArpDir(id, ArpRoot(dir)), dir)) RegDeleteTreeW(ArpRoot(dir), (std::wstring(kArp) + id).c_str()); Assoc::Unregister(id, dir); }
    std::wstring ud = UserDataDir(env, id);
    if (userData && IsDirectory(ud)) {
        if (!env.real) Wipe(ud);
        else {
            std::wstring from = ud + L'\0'; SHFILEOPSTRUCTW op{}; op.wFunc = FO_DELETE; op.pFrom = from.c_str(); op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;
            if (int e = SHFileOperationW(&op)) return { Err::Access, e };
        }
    }
    return {};
}
}
