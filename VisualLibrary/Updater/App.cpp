// Update.exe, inside every app: replaces its files while it is closed and opens it again.
// The app copies this program to its data folder and starts it there; the new version is already downloaded beside it.
#include "../../Shared/Updates/Updates.h"
#include <filesystem>

namespace {
std::wstring Arg(const wchar_t* name) {     // "--name=value", or "1" for a plain flag
    int n = 0; LPWSTR* v = CommandLineToArgvW(GetCommandLineW(), &n); std::wstring r; size_t k = wcslen(name);
    for (int i = 1; i < n; ++i) if (!wcsncmp(v[i], name, k)) { if (v[i][k] == L'=') r = v[i] + k + 1; else if (!v[i][k]) r = L"1"; }
    LocalFree(v);
    return r;
}
struct Look { uint32_t dark, light; int icon; };
const Look kLook[] = { { 0xFF8A3D, 0xC2500F, 11 }, { 0xE85C93, 0xC02A63, 12 }, { 0x2DC7B4, 0x0E8577, 13 } };
int Which() { std::wstring id = Arg(L"--app"); for (int i = 0; i < 3; ++i) if (id == vl::kApps[i].id) return i; return -1; }
AppInfo Identity() {     // looks like the app it updates
    int i = std::max(0, Which());
    return { Arg(L"--elevated").empty() ? L"VisualLibraryUpdate" : L"VisualLibraryUpdateAdmin", vl::kApps[i].name, APP_VERSION, kLook[i].dark, kLook[i].light, 460, 176, 0, 0, false, APP_CHANNEL };
}
}
const AppInfo kApp = Identity();

namespace {
struct Updater : AppBase {
    std::thread worker; ComPtr<ID2D1Bitmap> icon; int iconGen = -1;
    vl::Phase phase = vl::Phase::Prepare; float part = 0; bool done = false;
    std::wstring id, dir, from; bool closed = false, restart = false, elevated = false; int code = 0;

    bool Init() override {
        int i = Which(); if (i < 0) return false;
        id = vl::kApps[i].id; dir = Arg(L"--dir"); from = AppDataDir() + L"\\update";
        closed = !Arg(L"--closed").empty(); restart = !Arg(L"--restart").empty(); elevated = !Arg(L"--elevated").empty();
        if (dir.empty()) return false;
        worker = std::thread([this] {
            CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); Work(); CoUninitialize();
            Host::Post([this] { done = true; PostMessageW(shell.hwnd, WM_CLOSE, 0, 0); });
        });
        return true;
    }
    bool CanClose() override { return done; }      // it takes seconds and leaves everything whole
    void Shutdown() override { if (worker.joinable()) worker.join(); }

    void Work() {
        if (HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)_wtoi(Arg(L"--pid").c_str()))) { WaitForSingleObject(p, 30000); CloseHandle(p); }
        vl::Result r = Replace();
        if (!r) Fail(r);
        code = r ? 0 : 1;
        if (elevated || !restart) return;
        HANDLE app = Open();
        Host::Post([] { ShowWindow(shell.hwnd, SW_HIDE); });
        if (!r) { if (app) CloseHandle(app); return; }
        // A new version that does not open, or stops at once, goes back to the previous one.
        DWORD end = 1; bool bad = !app || (WaitForSingleObject(app, 10000) == WAIT_OBJECT_0 && GetExitCodeProcess(app, &end) && end != 0);
        if (app) CloseHandle(app);
        if (!bad) { vl::Commit(dir); return; }
        Log("update", "the new version stopped at once", (long)end);
        if (vl::Result b = vl::Rollback(Env(), id, dir); !b) { Log("update", "rollback error " + std::to_string((int)b.e), b.code); return; }
        Fail({ vl::Err::Start });
        if (HANDLE old = Open()) CloseHandle(old);
    }
    vl::Env Env() const {     // a closed profile keeps each app's data in <profile>\AppData\<app>
        if (!closed) return vl::RealEnv();
        return vl::FolderEnv(std::filesystem::path(AppDataDir()).parent_path().parent_path().wstring());
    }
    void Fail(const vl::Result& r) { Log("update", "error " + std::to_string((int)r.e), r.code); Settings::WriteTextAtomic(from + L"\\error.txt", std::to_wstring((int)r.e)); }

    vl::Result Replace() {
        std::vector<vl::Release> v; vl::Installed in;
        if (vl::Result r = vl::LoadCatalog(from, vl::PublicKey(), v); !r) return r;
        auto it = std::find_if(v.begin(), v.end(), [&](auto& x) { return x.id == id; });
        if (!vl::ReadInstall(dir, id, in)) return { vl::Err::Missing };
        if (it == v.end() || vl::CompareVersions(it->version, in.version) <= 0) return { vl::Err::Package };
        vl::Options o; o.dir = dir; o.keepOld = true; o.move = !closed && !MachineWide(dir); vl::Control c; vl::Result r;
        for (int turn = 0; turn < 2; ++turn) {
            r = vl::Install(Env(), from, *it, o, c, [&](vl::Phase p, uint64_t d, uint64_t t) { Host::Post([this, p, d, t] { phase = p; part = t ? (float)((double)d / t) : 0; shell.needFrame = true; }); });
            if (r.e != vl::Err::Running || !vl::CloseRunning(dir, 8000)) break;       // the person opened it again meanwhile
        }
        return r.e == vl::Err::Access && !elevated && (o.move || !Writable()) ? AsAdmin() : r;
    }
    // Only a folder that this user cannot change (one chosen by hand, like Program Files) needs permission from Windows.
    bool Writable() const {
        std::wstring d = std::filesystem::path(dir).parent_path().wstring() + L"\\.vl-check";
        return CreateDirectoryW(d.c_str(), nullptr) && RemoveDirectoryW(d.c_str());
    }
    vl::Result AsAdmin() {
        std::wstring self(32768, 0); self.resize(GetModuleFileNameW(nullptr, self.data(), 32768));
        std::wstring args = L"--elevated --app=" + id + L" \"--dir=" + dir + L"\" \"--data-dir=" + AppDataDir() + L"\"" + (closed ? L" --closed" : L"");
        SHELLEXECUTEINFOW x{ sizeof(x) }; x.fMask = SEE_MASK_NOCLOSEPROCESS; x.lpVerb = L"runas"; x.lpFile = self.c_str(); x.lpParameters = args.c_str(); x.lpDirectory = from.c_str(); x.nShow = SW_SHOWNORMAL;
        if (!ShellExecuteExW(&x) || !x.hProcess) return { vl::Err::Access, (long)GetLastError() };
        DWORD rc = 1; WaitForSingleObject(x.hProcess, INFINITE); GetExitCodeProcess(x.hProcess, &rc); CloseHandle(x.hProcess);
        std::wstring e = Settings::ReadText(from + L"\\error.txt");
        return rc ? vl::Result{ e.empty() ? vl::Err::Access : (vl::Err)_wtoi(e.c_str()) } : vl::Result{};
    }
    HANDLE Open() {
        vl::Installed in;
        if (!vl::ReadInstall(dir, id, in)) { if (!(in = vl::Find(Env(), id))) return nullptr; dir = in.dir; }   // it moved to Program Files
        std::wstring exe = dir + L"\\" + in.exe, cmd = L"\"" + exe + L"\"" + (closed ? L" \"--data-dir=" + AppDataDir() + L"\"" : L"");
        STARTUPINFOW si{ sizeof(si) }; PROCESS_INFORMATION pi{};
        if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi)) { Log("update", "the app did not open", (long)GetLastError()); return nullptr; }
        AllowSetForegroundWindow(pi.dwProcessId); CloseHandle(pi.hThread);
        return pi.hProcess;
    }

    void Draw(const RectF& w) override {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        if (iconGen != g.Generation()) {
            iconGen = g.Generation(); icon.Reset();
            if (HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(kLook[Which()].icon), RT_RCDATA)) if (Pixels p = DecodeImageMemory(LockResource(LoadResource(nullptr, r)), SizeofResource(nullptr, r), 256)) icon = g.CreateBitmapBGRA(p.w, p.h, p.px.data(), p.w * 4);
        }
        if (icon) g.DrawBitmap(icon.Get(), { 28, 36, 72, 72 });
        float x = 122, W = w.w - x - 28;
        ui.Label("t", TF("upd.title", { kApp.name }), { x, 38, W, 28 }, 18, ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        ui.Label("p", T(phase == vl::Phase::Install ? "ph.install" : phase == vl::Phase::Verify ? "ph.verify" : phase >= vl::Phase::Configure ? "ph.configure" : "ph.prepare"), { x, 66, W, 20 }, 13, ui.pal.textDim);
        if (phase == vl::Phase::Install || phase == vl::Phase::Verify) ui.ProgressBar({ x, 96, W, 5 }, part, ui.pal.accent); else ui.Indeterminate({ x, 96, W, 5 }, ui.pal.accent);
        ui.Label("n", T("upd.keep"), { 28, 126, w.w - 56, 20 }, 12.5f, ui.pal.textFaint);
    }
};
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    static Updater app;
    int rc = shell.Run(inst, show, &app);
    return rc ? rc : app.code;
}
