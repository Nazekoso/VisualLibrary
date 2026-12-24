// Visual Library: choose, install, update, repair, open and remove the three apps. Nothing else.
#include "Core.h"
#include "../../Shared/Updates/Updates.h"
#include "../../Shared/WindowsIntegration/Files.h"
#include <exdisp.h>
#include <shldisp.h>
#include <shlguid.h>
#pragma comment(lib, "oleaut32.lib")

const AppInfo kApp{ L"VisualLibrary", L"Visual Library", APP_VERSION, 0xB9C0CE, 0x3C4350, 1120, 780, 760, 620, false, APP_CHANNEL };

namespace {
struct Look { uint32_t dark, light; const char* line; const char* about; const char* main; int icon; };
const Look kLook[] = { { 0xFF8A3D, 0xC2500F, "lummy.line", "lummy.about", "lummy.main", 11 }, { 0xE85C93, 0xC02A63, "sonata.line", "sonata.about", "sonata.main", 12 }, { 0x2DC7B4, 0x0E8577, "framed.line", "framed.about", "framed.main", 13 } };
constexpr int N = 3;

enum class Kind { Install, Uninstall };
enum class St { Idle, Queued, Working, Done, Failed, Cancelled };
struct Job { int app; Kind kind; vl::Release rel; bool userData = false; };

struct Slot {
    vl::Installed in;
    vl::Release rel; bool has = false;       // what the catalogue offers
    bool sel = false;
    St st = St::Idle; Kind kind = Kind::Install;
    vl::Phase phase = vl::Phase::Prepare; uint64_t done = 0, total = 0;
    vl::Result err;
    bool move = false;                       // installed only for this user: goes to Program Files, for everyone
    bool Update() const { return in && has && (vl::CompareVersions(rel.version, in.version) > 0 || move); }
    bool Busy() const { return st == St::Queued || st == St::Working; }
};

// From a window with administrator rights, apps still open as the person (their drag and drop and their settings): through Explorer.
bool OpenAsUser(const std::wstring& exe, const std::wstring& args, const std::wstring& dir) {
    if (!IsElevated()) return (INT_PTR)ShellExecuteW(nullptr, L"open", exe.c_str(), args.empty() ? nullptr : args.c_str(), dir.c_str(), SW_SHOWNORMAL) > 32;
    ComPtr<IShellWindows> sw; ComPtr<IDispatch> disp, bg, app; ComPtr<IServiceProvider> sp; ComPtr<IShellBrowser> sb; ComPtr<IShellView> sv;
    ComPtr<IShellFolderViewDual> fv; ComPtr<IShellDispatch2> sd; long hw = 0; VARIANT loc{}, none{};
    if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&sw)))
        || sw->FindWindowSW(&loc, &none, SWC_DESKTOP, &hw, SWFO_NEEDDISPATCH, &disp) != S_OK || !disp
        || FAILED(disp.As(&sp)) || FAILED(sp->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&sb))) || FAILED(sb->QueryActiveShellView(&sv))
        || FAILED(sv->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(&bg))) || FAILED(bg.As(&fv)) || FAILED(fv->get_Application(&app)) || FAILED(app.As(&sd))) return false;
    BSTR file = SysAllocString(exe.c_str());
    VARIANT va{}, vd{}, vo{}, vs{}; va.vt = vd.vt = vo.vt = VT_BSTR; va.bstrVal = SysAllocString(args.c_str()); vd.bstrVal = SysAllocString(dir.c_str()); vo.bstrVal = SysAllocString(L"open");
    vs.vt = VT_I4; vs.lVal = SW_SHOWNORMAL;
    HRESULT hr = sd->ShellExecute(file, va, vd, vo, vs);
    SysFreeString(file); VariantClear(&va); VariantClear(&vd); VariantClear(&vo);
    return SUCCEEDED(hr);
}

struct VisualLib : AppBase {
    vl::Env env;
    std::wstring pending;                    // --do: jobs that the copy without permission handed over
    Slot slot[N];
    ComPtr<ID2D1Bitmap> icon[N]; int iconGen = -1;
    bool settings = false, loading = false, closing = false;
    vl::Result catErr{ vl::Err::NoSource };
    std::thread loader;
    ScrollArea scroll, cards;

    // Worker: one job after another, so one failure never blocks the rest.
    std::thread worker;
    std::mutex mx; std::condition_variable cv;
    std::deque<Job> jobs; bool quit = false;
    vl::Control ctl; std::atomic<bool> cancelAll{ false };
    // Whole batch, from real bytes. A downloaded byte counts ten times: it takes far longer than checking or unpacking one.
    uint64_t batchTotal = 0, batchDone = 0, downTotal = 0, downDone = 0; int batchN = 0, batchOk = 0; bool summary = false;
    double speed = 0, speedAt = 0; uint64_t speedBytes = 0;
    ComPtr<ITaskbarList3> taskbar;

    // ---- Life cycle --------------------------------------------------------

    bool Init() override {
        bool closed = false;            // --data-dir: a closed profile that leaves Windows alone
        int n = 0; LPWSTR* v = CommandLineToArgvW(GetCommandLineW(), &n);
        for (int i = 1; i < n; ++i) if (!wcsncmp(v[i], L"--data-dir=", 11)) closed = true;
        for (int i = 1; i < n; ++i) if (!wcsncmp(v[i], L"--do=", 5)) pending = v[i] + 5;
        LocalFree(v);
        env = closed ? vl::FolderEnv(AppDataDir()) : vl::RealEnv();
        wchar_t full[2048]; if (closed && GetFullPathNameW(env.data.c_str(), 2048, full, nullptr)) env = vl::FolderEnv(full);
        CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&taskbar));
        Refresh();
        worker = std::thread([this] { Work(); });
        LoadCatalog();
        Updates::Start();
        return true;
    }
    void Shutdown() override {
        static bool done = false; if (done) return; done = true;
        { std::lock_guard l(mx); quit = true; jobs.clear(); }
        ctl.cancel = true; cv.notify_all();
        if (worker.joinable()) worker.join();
        if (loader.joinable()) loader.join();
    }
    bool Working() override { return Busy(); }
    bool Busy() const { for (auto& s : slot) if (s.Busy()) return true; return false; }
    bool CanClose() override {
        if (closing || !Busy()) return true;
        shell.Confirm(T("close.busy"), T("close.busy.d"), T("close.busy.ok"), true, [this] { closing = true; CancelAll(); });
        return false;
    }
    void Refresh() {
        for (int i = 0; i < N; ++i) { slot[i].in = vl::Find(env, vl::kApps[i].id); slot[i].move = env.real && slot[i].in && !MachineWide(slot[i].in.dir); }
        shell.needFrame = true;
    }

    // Everything beside the program: works without Internet and is the way back if GitHub cannot be reached.
    static std::wstring Beside() { std::wstring d = ExeDir() + L"\\packages"; return Settings::Get(L"source").empty() && IsDirectory(d) ? d : L""; }
    void LoadCatalog() {
        if (loading) return;
        loading = true; shell.needFrame = true;
        if (loader.joinable()) loader.join();
        loader = std::thread([this, src = Updates::Source(), beta = Updates::Beta(), beside = Beside()] {
            CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            std::vector<vl::Release> v; vl::Result r = vl::LoadReleases(src, vl::PublicKey(), beta, L"", v);
            if (!r && !beside.empty()) r = vl::LoadReleases(beside, vl::PublicKey(), beta, L"", v);
            if (!r) Log("catalog", "error " + std::to_string((int)r.e), r.code);
            CoUninitialize();
            Host::Post([this, v = std::move(v), r] {
                loading = false; catErr = r;
                for (int i = 0; i < N; ++i) {
                    Slot& s = slot[i]; s.has = false;
                    for (auto& x : v) if (x.id == vl::kApps[i].id) { s.rel = x; s.has = true; }
                    if (!s.has) s.sel = false;
                }
                RunPending();
                shell.needFrame = true;
            });
        });
    }

    // ---- Jobs --------------------------------------------------------------

    // Program Files needs an administrator: Visual Library opens again with permission and carries on with these jobs there.
    void Elevate(const std::vector<Job>& v) {
        std::wstring todo, self(32768, 0); self.resize(GetModuleFileNameW(nullptr, self.data(), 32768));
        for (auto& j : v) todo += (todo.empty() ? L"" : L",") + std::wstring(j.kind == Kind::Install ? L"i:" : L"u:") + vl::kApps[j.app].id + (j.userData ? L":1" : L"");
        std::wstring args = L"--after=" + std::to_wstring(GetCurrentProcessId()) + L" --do=" + todo;
        SHELLEXECUTEINFOW x{ sizeof(x) }; x.hwnd = shell.hwnd; x.lpVerb = L"runas"; x.lpFile = self.c_str(); x.lpParameters = args.c_str(); x.nShow = SW_SHOWNORMAL;
        if (!ShellExecuteExW(&x)) { shell.Toast(T("admin.needed"), Glyph::Warning); return; }
        closing = true; PostMessageW(shell.hwnd, WM_CLOSE, 0, 0);
    }
    void RunPending() {
        std::vector<Job> v; std::wstring s = pending; pending.clear();
        for (size_t p = 0; p < s.size();) {
            size_t e = std::min(s.find(L',', p), s.size()); std::wstring t = s.substr(p, e - p); p = e + 1;
            if (t.size() < 3) continue;
            bool inst = t[0] == L'i'; std::wstring id = t.substr(2, t.find(L':', 2) - 2); bool all = t.size() > 2 && t.substr(t.size() - 2) == L":1";
            for (int i = 0; i < N; ++i) if (id == vl::kApps[i].id) {
                if (inst && slot[i].has) v.push_back({ i, Kind::Install, slot[i].rel });
                if (!inst && slot[i].in) { Job j{ i, Kind::Uninstall }; j.rel.id = id; j.userData = all; v.push_back(j); }
            }
        }
        Add(v);
    }
    static uint64_t Units(const vl::Release& r) { return r.size * 11 + r.installed; }
    void Add(std::vector<Job> v) {
        if (v.empty()) return;
        if (env.real && !IsElevated()) { Elevate(v); return; }
        if (!Busy()) { batchTotal = batchDone = downTotal = downDone = 0; batchN = batchOk = 0; summary = false; speed = 0; speedAt = 0; ctl.cancel = false; ctl.pause = false; cancelAll = false; }
        for (auto& j : v) {
            Slot& s = slot[j.app]; s.st = St::Queued; s.kind = j.kind; s.err = {}; s.done = s.total = 0; s.phase = vl::Phase::Prepare; s.sel = false;
            ++batchN; if (j.kind == Kind::Install) { batchTotal += Units(j.rel); downTotal += j.rel.size; }
        }
        { std::lock_guard l(mx); for (auto& j : v) jobs.push_back(j); }
        cv.notify_all(); shell.needFrame = true;
    }
    void InstallThese(const std::vector<int>& v) {
        std::vector<Job> j; for (int i : v) if (slot[i].has && !slot[i].Busy()) j.push_back({ i, Kind::Install, slot[i].rel });
        Add(j);
    }
    void CancelAll() {
        cancelAll = true; ctl.cancel = true; ctl.pause = false;
        std::lock_guard l(mx);
        for (auto& j : jobs) slot[j.app].st = St::Cancelled;
        jobs.clear(); shell.needFrame = true;
    }
    void Work() {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        for (;;) {
            Job j;
            { std::unique_lock l(mx); cv.wait(l, [this] { return quit || !jobs.empty(); }); if (quit) break; j = jobs.front(); jobs.pop_front(); }
            Host::Post([this, a = j.app] { slot[a].st = St::Working; shell.needFrame = true; });
            vl::Result r;
            if (j.kind == Kind::Uninstall) r = vl::Uninstall(env, j.rel.id, slot[j.app].in.dir, j.userData);
            else {
                vl::Options o{ Settings::Get(L"base"), Settings::GetBool(L"desktop", false) }; o.move = env.real;
                ULONGLONG last = 0; vl::Phase was = vl::Phase::Done;
                r = vl::Install(env, j.rel.source, j.rel, o, ctl, [&](vl::Phase p, uint64_t d, uint64_t t) {
                    ULONGLONG now = GetTickCount64(); if (p == was && now - last < 50 && d != t) return;
                    was = p; last = now;
                    Host::Post([this, a = j.app, p, d, t] { slot[a].phase = p; slot[a].done = d; slot[a].total = t; shell.needFrame = true; });
                });
            }
            if (!r) Log(j.kind == Kind::Install ? "install" : "uninstall", WideToUtf8(j.rel.id) + " error " + std::to_string((int)r.e), r.code);
            Host::Post([this, j, r] { Finished(j, r); });
        }
        CoUninitialize();
    }
    void Finished(const Job& j, const vl::Result& r) {
        Slot& s = slot[j.app];
        s.st = r ? St::Done : r.e == vl::Err::Cancelled ? St::Cancelled : St::Failed; s.err = r;
        if (j.kind == Kind::Install) { batchDone += Units(j.rel); downDone += j.rel.size; }
        if (r) ++batchOk;
        s.in = vl::Find(env, vl::kApps[j.app].id);
        if (!Busy()) {
            summary = true;
            if (taskbar) taskbar->SetProgressState(shell.hwnd, TBPF_NOPROGRESS);
            if (GetForegroundWindow() != shell.hwnd) FlashWindow(shell.hwnd, TRUE);
            if (closing) PostMessageW(shell.hwnd, WM_CLOSE, 0, 0);
            if (j.kind == Kind::Uninstall && r) { shell.Toast(TF("uninstalled", { vl::kApps[j.app].name }), Glyph::Check); summary = false; s.st = St::Idle; }
        }
        shell.needFrame = true;
    }
    uint64_t Now() const {
        uint64_t n = batchDone;
        for (auto& s : slot) if (s.st == St::Working && s.kind == Kind::Install) n += s.phase == vl::Phase::Prepare ? 0 : s.phase == vl::Phase::Download ? s.done * 10 : s.phase == vl::Phase::Verify ? s.rel.size * 10 + s.done : s.phase == vl::Phase::Install ? s.rel.size * 11 + s.done : Units(s.rel);
        return n;
    }
    uint64_t Downloaded() const { uint64_t n = downDone; for (auto& s : slot) if (s.st == St::Working && s.kind == Kind::Install) n += s.phase == vl::Phase::Download ? s.done : s.phase == vl::Phase::Prepare ? 0 : s.rel.size; return n; }

    void Launch(int i) {
        std::wstring exe = slot[i].in.dir + L"\\" + slot[i].in.exe, arg = env.real ? L"" : L"\"--data-dir=" + vl::UserDataDir(env, vl::kApps[i].id) + L"\"";
        if (!OpenAsUser(exe, arg, slot[i].in.dir)) { shell.Toast(T("launch.failed"), Glyph::Warning); Refresh(); }
    }
    void AskUninstall(int i) {
        static bool all; all = false;
        DialogSpec d; d.title = TF("uninstall.t", { vl::kApps[i].name }); d.body = T("uninstall.d"); d.width = 460; d.contentH = 44;
        d.content = [](const RectF& r) { Ui& ui = shell.ui; ui.g.Text(T("uninstall.data"), { r.x, r.y + 4, r.w - 64, 36 }, 13.5f, ui.pal.text, DWRITE_FONT_WEIGHT_NORMAL, Align::Left, true, true); ui.Toggle(MakeId("u-all"), { r.r() - 48, r.y + 6, 48, 32 }, all, T("uninstall.data")); };
        d.buttons = { { T("cancel"), BtnStyle::Secondary, nullptr }, { T("uninstall"), BtnStyle::Danger, [this, i] {
            if (!vl::RunningFrom(slot[i].in.dir).empty()) { shell.Toast(TF("err.running", { vl::kApps[i].name }), Glyph::Warning); return; }
            Job j{ i, Kind::Uninstall }; j.rel.id = vl::kApps[i].id; j.userData = all; Add({ j }); } } };
        shell.Dialog(std::move(d));
    }
    void Notes(int i) {
        const vl::Release& r = slot[i].rel; std::wstring t = I18n::Current() == L"es" || r.notesEn.empty() ? r.notesEs : r.notesEn;
        shell.Dialog({ TF("notes.t", { vl::kApps[i].name, r.version }), t.empty() ? T("notes.none") : t, { { T("close"), BtnStyle::Primary, nullptr } }, nullptr, 0, 480 });
    }
    // ---- Frame -------------------------------------------------------------

    void Draw(const RectF& w) override {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        if (iconGen != g.Generation()) {
            iconGen = g.Generation();
            for (int i = 0; i < N; ++i) if (HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(kLook[i].icon), RT_RCDATA)) if (Pixels p = DecodeImageMemory(LockResource(LoadResource(nullptr, r)), SizeofResource(nullptr, r), 256)) icon[i] = g.CreateBitmapBGRA(p.w, p.h, p.px.data(), p.w * 4);
        }
        RectF b{ w.w - 138 - 44, 4, 36, 32 }; shell.CaptionHole(b);
        if (settings) { RectF k{ 14, 4, 36, 32 }; shell.CaptionHole(k); if (ui.IconButton(MakeId("back"), k, Glyph::Back, ui.pal.text, true, T("back"), 14)) settings = false; g.Text(T("settings"), { 58, 0, 300, kCap }, 13.5f, ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD); }
        else {
            if (ui.IconButton(MakeId("gear"), b, Glyph::Gear, ui.pal.text, true, T("settings"), 15)) settings = true;
            RectF u{ b.x - 38, 4, 36, 32 }; shell.CaptionHole(u);
            if (ui.IconButton(MakeId("check"), u, Glyph::Refresh, ui.pal.text, !loading && !Busy(), T("check"), 14)) { Refresh(); LoadCatalog(); }
        }
        float p = ui.Anim(MakeId("page"), settings ? 1.f : 0.f, 14.f);
        g.SetOpacity(settings ? p : 1 - p);
        if (settings) DrawSettings(w); else DrawHome(w);
        g.SetOpacity(1);
        if (Busy()) shell.WakeIn(0.2);
    }

    void DrawHome(const RectF& w) {
        Ui& ui = shell.ui;
        const float m = 32, gap = 18, bar = 92;
        ui.Label("t", L"Visual Library", { m, 46, w.w - 2 * m, 42 }, 30, ui.pal.text, DWRITE_FONT_WEIGHT_BOLD);
        ui.Label("s", T("home.sub"), { m, 88, w.w - 2 * m, 22 }, 14, ui.pal.textDim);
        shell.toastBottom = bar + 96;   // above the cards' buttons, not on them
        RectF v{ 0, 124, w.w, w.h - 124 };
        float off = cards.Begin(MakeId("cards"), v), cw = (w.w - 2 * m - gap * (N - 1)) / N, ch = std::max(cw < 260 ? 490.f : 430.f, w.h - 124 - bar - 34);
        // On opening, the cards rise one after another.
        float in = ui.Appear(MakeId("home-in"), 3.2f);
        const float base = shell.gfx.Opacity();
        for (int i = 0; i < N; ++i) {
            float e = Ui::Stagger(in, i * 3);
            shell.gfx.SetOpacity(base * e);
            Card(i, { m + i * (cw + gap), v.y - off + 6 + 26 * (1 - e), cw, ch });
        }
        shell.gfx.SetOpacity(base);
        cards.End(ch + bar + 34);
        Bar({ m, w.h - bar - 16, w.w - 2 * m, bar });
    }

    std::wstring PhaseText(const Slot& s) const {
        if (s.st == St::Queued) return T("st.queued");
        if (s.kind == Kind::Uninstall) return T("st.uninstalling");
        if (ctl.pause) return T("st.paused");
        static const char* k[] = { "ph.prepare", "ph.download", "ph.verify", "ph.install", "ph.configure", "ph.done" };
        return T(k[(int)s.phase]);
    }

    void Card(int i, const RectF& r) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx; Slot& s = slot[i]; const Look& L = kLook[i]; const std::wstring name = vl::kApps[i].name;
        const auto col = Rgba(ui.dark > 0.5f ? L.dark : L.light);
        bool can = s.has && !s.Busy() && !s.in;      // installed apps have their own buttons and menu
        if (!can) s.sel = false;
        float h = 0;
        RectF btn{ r.x + 20, r.b() - 58, r.w - 40, 38 };
        // The card itself is the check box.
        if (can) {
            if (ui.Area(MakeId("card", i), { r.x, r.y, r.w, r.h - 64 }, name + L". " + T(L.line) + L". " + State(s), &h, nullptr, nullptr, AccRole::CheckBox)) s.sel = !s.sel;
            ui.acc.back().toggled = s.sel;
            if (ui.Hover({ r.x, r.y, r.w, r.h - 64 })) ui.wantHand = true;
        } else ui.AccText(MakeId("card", i), r, name + L". " + State(s));
        float a = ui.Anim(MakeId("sel", i), s.sel ? 1.f : 0.f, 14.f);
        RectF q = { r.x, r.y - 3 * h, r.w, r.h };
        g.SoftShadow(q, 20, WithAlpha(ui.pal.shadow, 0.5f + 0.5f * h), 16);
        g.FillRound(q, 20, ui.pal.surface);
        g.FillRoundGradient({ q.x, q.y, q.w, std::min(q.h, 260.f) }, 20, WithAlpha(col, 0.17f + 0.10f * a + 0.05f * h), WithAlpha(col, 0), false);
        g.StrokeRound(q, 20, LerpColor(ui.pal.stroke, col, a), 1 + a);
        float lift = 4 * h;   // the icon comes forward a little under the pointer
        if (icon[i]) g.DrawBitmap(icon[i].Get(), { q.x + 20 - lift / 2, q.y + 22 - lift, 72 + lift, 72 + lift });
        if (can) {
            RectF c{ q.r() - 46, q.y + 22, 24, 24 };
            g.FillRound(c, 7, WithAlpha(col, a)); g.StrokeRound(c, 7, LerpColor(ui.pal.textFaint, col, a), 1.5f);
            if (a > 0.05f) g.Icon(Glyph::Check, c, 13, WithAlpha(ui.dark > 0.5f ? Rgba(0x17181B) : Rgba(0xFFFFFF), a));
        } else if (s.in && !s.Busy() && ui.IconButton(MakeId("more", i), { q.r() - 52, q.y + 18, 34, 34 }, Glyph::More, ui.pal.text, true, T("more"))) More(i, q.r() - 52, q.y + 56);
        float x = q.x + 20, y = q.y + 108, W = q.w - 40;
        g.Text(name, { x, y, W, 30 }, 21, ui.pal.text, DWRITE_FONT_WEIGHT_BOLD); y += 30;
        g.Text(T(L.line), { x, y, W, 20 }, 13.5f, col, DWRITE_FONT_WEIGHT_SEMI_BOLD); y += 28;
        float th = 0; g.MeasureText(T(L.about), 13.5f, DWRITE_FONT_WEIGHT_NORMAL, W, &th); g.Text(T(L.about), { x, y, W, th + 2 }, 13.5f, ui.pal.textDim, DWRITE_FONT_WEIGHT_NORMAL, Align::Left, false, true); y += th + 10;
        g.MeasureText(T(L.main), 12.5f, DWRITE_FONT_WEIGHT_NORMAL, W, &th); g.Text(T(L.main), { x, y, W, th + 2 }, 12.5f, ui.pal.textFaint, DWRITE_FONT_WEIGHT_NORMAL, Align::Left, false, true);
        // Facts and state, above the button.
        float fy = btn.y - 3 * h - 74;
        g.FillRect({ x, fy - 8, W, 1 }, ui.pal.stroke);
        std::wstring ver = s.in ? (s.Update() ? s.in.version + L"  →  " + s.rel.version : s.in.version) : s.has ? s.rel.version : L"";
        if (!ver.empty()) g.Text(TF("version", { ver }), { x, fy, W * 0.6f, 20 }, 12.5f, ui.pal.textDim);
        std::wstring size = s.in && !s.Update() ? FormatBytes(s.in.size) : s.has ? TF("download.size", { FormatBytes(s.rel.size) }) : L"";
        g.Text(size, { x + W * 0.4f, fy, W * 0.6f, 20 }, 12.5f, ui.pal.textDim, DWRITE_FONT_WEIGHT_NORMAL, Align::Right);
        if (s.st == St::Working && s.kind == Kind::Install) {
            float f = s.total ? (float)((double)s.done / s.total) : 0;
            g.Text(PhaseText(s) + (s.total ? L"  " + std::to_wstring((int)(f * 100)) + L" %" : L""), { x, fy + 24, W, 20 }, 13, col, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            if (s.total) ui.ProgressBar({ x, fy + 50, W, 5 }, f, col); else ui.Indeterminate({ x, fy + 50, W, 5 }, col);
        } else {
            bool bad = s.st == St::Failed || s.in.damaged;
            wchar_t ic = bad ? Glyph::Warning : s.Update() ? Glyph::Download : s.in ? Glyph::Check : 0; auto c = bad ? ui.pal.err : s.in && !s.Update() ? ui.pal.ok : s.Update() ? col : ui.pal.textFaint;
            if (ic) g.Icon(ic, { x, fy + 24, 18, 20 }, 13, c);
            g.Text(State(s), { x + (ic ? 24 : 0), fy + 23, W - (ic ? 24 : 0), 38 }, 12.5f, c, DWRITE_FONT_WEIGHT_SEMI_BOLD, Align::Left, false, true);
        }
        btn.y -= 3 * h;
        if (s.st == St::Failed && s.err.e == vl::Err::Running) { if (ui.Button(MakeId("b", i), btn, T("closeapp"), BtnStyle::Secondary, !Busy(), Glyph::Refresh)) CloseAndRetry(i); }
        else if (s.st == St::Failed && s.kind == Kind::Install && s.has) { if (ui.Button(MakeId("b", i), btn, T("retry"), BtnStyle::Secondary, !s.Busy(), Glyph::Refresh)) InstallThese({ i }); }
        else if (s.in.damaged) { if (ui.Button(MakeId("b", i), btn, T("repair"), BtnStyle::Secondary, s.has && !s.Busy(), Glyph::Repair)) InstallThese({ i }); }
        else if (s.Update()) { float bw = (btn.w - 10) / 2; if (ui.Button(MakeId("b", i), { btn.x, btn.y, bw, btn.h }, T("update"), BtnStyle::Secondary, !s.Busy(), Glyph::Download)) InstallThese({ i }); if (ui.Button(MakeId("o", i), { btn.x + bw + 10, btn.y, bw, btn.h }, T("open"), BtnStyle::Subtle, !s.Busy(), Glyph::OpenIn)) Launch(i); }
        else if (s.in) { if (ui.Button(MakeId("b", i), btn, T("open"), BtnStyle::Secondary, !s.Busy(), Glyph::OpenIn)) Launch(i); }
        else { if (ui.Button(MakeId("b", i), btn, s.Busy() ? PhaseText(s) : s.sel ? T("selected") : T("select"), s.sel ? BtnStyle::Primary : BtnStyle::Secondary, can, s.Busy() ? 0 : s.sel ? Glyph::Check : Glyph::Add)) s.sel = !s.sel; }
    }
    std::wstring State(const Slot& s) const {
        int i = (int)(&s - slot);
        if (s.Busy()) return PhaseText(s);
        if (s.st == St::Failed) return Updates::ErrorText(s.err, vl::kApps[i].name);
        if (s.in.damaged) return T("st.damaged");
        if (s.Update()) return T("st.update");
        if (s.in) return T("st.installed");
        if (s.st == St::Cancelled) return T("st.cancelled");
        return s.has ? T("st.available") : loading ? T("st.checking") : T("st.unavailable");
    }
    void CloseAndRetry(int i) {
        std::wstring dir = slot[i].in.dir; Kind k = slot[i].kind;
        std::thread([this, dir, i, k] { bool ok = vl::CloseRunning(dir, 8000); Host::Post([=, this] { if (!ok) shell.Toast(TF("err.running", { vl::kApps[i].name }), Glyph::Warning); else if (k == Kind::Install) InstallThese({ i }); else { slot[i].st = St::Idle; AskUninstall(i); } }); }).detach();
    }
    void More(int i, float x, float y) {
        Slot& s = slot[i];
        shell.Menu(x, y, { { T("notes"), L"", Glyph::Info, [this, i] { Notes(i); }, false, s.has }, { T("open.folder"), L"", Glyph::Folder, [this, i] { Files::ShowInExplorer(slot[i].in.dir + L"\\" + slot[i].in.exe); } },
            { T("repair"), L"", Glyph::Repair, [this, i] { InstallThese({ i }); }, false, s.has }, MenuItem::Sep(), { T("uninstall"), L"", Glyph::Delete, [this, i] { AskUninstall(i); } } }, 200);
    }

    void Bar(const RectF& r) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        g.SoftShadow(r, 20, ui.pal.shadow, 16);
        g.Glass(r, 20, WithAlpha(ui.pal.popup, 0.66f), ui.pal.popup); g.StrokeRound(r, 20, ui.pal.stroke);
        ui.BeginOverlay(); ui.BlockRect(r);
        float x = r.x + 22, right = r.r() - 18;
        if (Busy()) {
            uint64_t now = Now(), down = Downloaded(); bool dl = false; const Slot* cur = nullptr;
            for (auto& s : slot) if (s.st == St::Working) { cur = &s; dl = s.kind == Kind::Install && s.phase == vl::Phase::Download; }
            if (!dl || ctl.pause) { speedAt = 0; speed = 0; }
            else if (!speedAt || down < speedBytes) { speedAt = ui.time; speedBytes = down; }
            else if (ui.time - speedAt > 0.5) { double v = (down - speedBytes) / (ui.time - speedAt); speed = speed ? speed * 0.6 + v * 0.4 : v; speedAt = ui.time; speedBytes = down; }
            float f = batchTotal ? (float)std::min(1.0, (double)now / batchTotal) : 0;
            Steps({ x, r.y + 14, r.w - 240, 20 }, cur ? cur->phase : vl::Phase::Prepare, cur && cur->kind == Kind::Uninstall);
            if (batchTotal) { ui.ProgressBar({ x, r.y + 46, r.w - 240, 6 }, f, ui.pal.accent); if (taskbar) { taskbar->SetProgressState(shell.hwnd, ctl.pause ? TBPF_PAUSED : TBPF_NORMAL); taskbar->SetProgressValue(shell.hwnd, now, batchTotal); } }
            else ui.Indeterminate({ x, r.y + 46, r.w - 240, 6 }, ui.pal.accent);
            std::wstring t = batchTotal ? std::to_wstring((int)(f * 100)) + L" %  ·  " + TF("bytes.of", { FormatBytes(down), FormatBytes(downTotal) }) : L"";
            if (ctl.pause) t += L"  ·  " + T("st.paused"); else if (speed > 0) t += L"  ·  " + FormatBytes((uint64_t)speed) + L"/s  ·  " + TF("left", { FormatTime((int64_t)((downTotal - std::min(down, downTotal)) / speed * 1000) + 999) });
            ui.Label("bar-t", t, { x, r.y + 60, r.w - 240, 20 }, 12.5f, ui.pal.textDim);
            bool stop = ctl.cancel;
            if (ui.Button(MakeId("cancel"), { right - 100, r.y + 27, 100, 38 }, stop ? T("cancelling") : T("cancel"), BtnStyle::Secondary, !stop)) CancelAll();
            if (ui.IconButton(MakeId("pause"), { right - 148, r.y + 27, 38, 38 }, ctl.pause ? Glyph::Play : Glyph::Pause, ui.pal.text, !stop && batchTotal > 0, T(ctl.pause ? "resume" : "pause"), 16)) ctl.pause = !ctl.pause;
        } else {
            std::vector<int> v; uint64_t need = 0, disk = 0; int newer = 0;
            for (int i = 0; i < N; ++i) { if (slot[i].sel) { v.push_back(i); need += slot[i].rel.size; disk += slot[i].rel.installed; } if (slot[i].Update() && !slot[i].Busy()) ++newer; }
            std::wstring big, sub; wchar_t ic = 0; auto col = ui.pal.text;
            if (!v.empty()) { big = TN("bar.sel", v.size()); sub = TF("bar.sizes", { FormatBytes(need), FormatBytes(disk), FormatBytes(Free()) }); }
            else if (summary && cancelAll) { big = T("bar.cancelled"); sub = T("bar.cancelled.d"); ic = Glyph::Info; col = ui.pal.textDim; }
            else if (summary && batchN) { big = batchOk == batchN ? TN("bar.done", batchOk) : TF("bar.partial", { std::to_wstring(batchOk), std::to_wstring(batchN) }); sub = T(batchOk == batchN ? "bar.done.d" : "bar.partial.d"); ic = batchOk == batchN ? Glyph::Check : Glyph::Warning; col = batchOk == batchN ? ui.pal.ok : ui.pal.warn; }
            else if (loading) { big = T("st.checking"); }
            else if (!catErr) { big = T("cat.failed"); sub = Updates::ErrorText(catErr, L""); ic = Glyph::Warning; col = ui.pal.warn; }
            else if (newer) { big = TN("bar.updates", newer); sub = T("bar.updates.d"); }
            else { bool all = true, dmg = false; for (auto& s : slot) { all = all && s.in; dmg = dmg || s.in.damaged; } big = T(dmg ? "bar.damaged" : all ? "bar.all" : "bar.none"); sub = T(dmg ? "bar.damaged.d" : all ? "bar.all.d" : "bar.none.d"); }
            float tx = x; if (ic) { g.Icon(ic, { x, r.y + 20, 26, 26 }, 19, col); tx += 38; }
            float tw = r.w - 300 - (tx - x);
            ui.Label("bar-b", big, { tx, r.y + 18, tw, 24 }, 16, ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            ui.Label("bar-s", sub, { tx, r.y + 42, tw, 36 }, 12.5f, ui.pal.textDim, DWRITE_FONT_WEIGHT_NORMAL, Align::Left, true);
            if (!v.empty()) { std::wstring l = TN("bar.install", v.size()); float bw = g.MeasureText(l, 14, DWRITE_FONT_WEIGHT_SEMI_BOLD) + 64; if (ui.Button(MakeId("go"), { right - bw, r.y + 25, bw, 42 }, l, BtnStyle::Primary, true, Glyph::Download)) InstallThese(v); }
            else if (!summary && !loading && !catErr) { if (ui.Button(MakeId("src"), { right - 120, r.y + 27, 120, 38 }, T("retry"), BtnStyle::Primary)) LoadCatalog(); if (ui.Button(MakeId("src2"), { right - 250, r.y + 27, 120, 38 }, T("source.set"), BtnStyle::Secondary)) settings = true; }
            else if (!summary && newer) { std::wstring l = T("update.all"); float bw = g.MeasureText(l, 14, DWRITE_FONT_WEIGHT_SEMI_BOLD) + 64; if (ui.Button(MakeId("up"), { right - bw, r.y + 25, bw, 42 }, l, BtnStyle::Primary, true, Glyph::Download)) { for (int i = 0; i < N; ++i) if (slot[i].Update()) v.push_back(i); InstallThese(v); } }
            else if (summary) { if (ui.Button(MakeId("ok"), { right - 110, r.y + 27, 110, 38 }, T("ok"), BtnStyle::Secondary)) { summary = false; for (auto& s : slot) if (s.st != St::Failed) s.st = St::Idle; } }
        }
        ui.EndOverlay();
    }
    void Steps(const RectF& r, vl::Phase p, bool removing) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx; float x = r.x;
        if (removing) { g.Text(T("st.uninstalling"), r, 13, ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD); return; }
        const char* k[] = { "step.prepare", "step.download", "step.verify", "step.install", "step.configure", "step.done" };
        for (int i = 0; i < 6; ++i) {
            bool now = (int)p == i, past = (int)p > i; auto c = now ? ui.pal.text : past ? ui.pal.textDim : ui.pal.textFaint;
            float tw = g.MeasureText(T(k[i]), 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD) + 2;
            if (x + tw > r.r()) break;
            g.Text(T(k[i]), { x, r.y, tw, r.h }, 12.5f, c, now ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL); x += tw + 8;
            if (i < 5) { g.Icon(Glyph::ChevronRight, { x, r.y, 10, r.h }, 8, ui.pal.textFaint); x += 18; }
        }
    }
    std::wstring Base() const { std::wstring b = Settings::Get(L"base"); return b.empty() ? env.DefaultBase() : b; }
    uint64_t Free() const {
        std::wstring d = Base(); ULARGE_INTEGER f{};
        while (!IsDirectory(d) && d.find(L'\\') != std::wstring::npos) d = d.substr(0, d.find_last_of(L'\\'));
        return GetDiskFreeSpaceExW((d + L"\\").c_str(), &f, nullptr, nullptr) ? f.QuadPart : 0;
    }

    void DrawSettings(const RectF& w) {
        Ui& ui = shell.ui;
        shell.toastBottom = 24;
        RectF v{ 0, kCap, w.w, w.h - kCap }; float off = scroll.Begin(MakeId("set"), v), fw = std::min(720.f, w.w - 56), y0 = v.y - off;
        Form f((w.w - fw) / 2, fw, y0 + 8);
        f.Title(T("set.install"));
        f.Begin(2);
        RectF c = f.Row(T("set.folder"), Base(), 230, Glyph::Folder);
        if (ui.Button(MakeId("base"), { c.r() - 110, c.y, 110, c.h }, T("change"), BtnStyle::Secondary, !Busy())) { auto d = Files::PickFolder(T("set.folder")); if (!d.empty()) Settings::Set(L"base", d); }
        if (!Settings::Get(L"base").empty() && ui.Button(MakeId("base0"), { c.x, c.y, 112, c.h }, T("default"), BtnStyle::Subtle, !Busy())) Settings::Set(L"base", L"");
        c = f.Row(T("set.desktop"), T("set.desktop.d"), 48, Glyph::OpenIn); bool b = Settings::GetBool(L"desktop", false);
        if (ui.Toggle(MakeId("desk"), c, b, T("set.desktop"))) Settings::SetBool(L"desktop", b);
        f.End();
        f.Title(T("set.source"));
        f.Begin(1);
        std::wstring src = Updates::Source(); bool own = !Settings::Get(L"source").empty();
        if (!own) src = vl::Repository().empty() ? Beside() : L"github.com/" + vl::Repository();
        c = f.Row(T("source"), src.empty() ? T("source.none") : src, 250, Glyph::Globe);
        if (ui.Button(MakeId("s-f"), { c.r() - 120, c.y, 120, c.h }, T("change"), BtnStyle::Secondary, !Busy(), Glyph::ChevronDown)) {
            std::vector<MenuItem> m{ { T("source.folder"), L"", Glyph::Folder, [this] { auto d = Files::PickFolder(T("source.folder")); if (!d.empty()) SetSource(d); } },
                { T("source.web"), L"", Glyph::Globe, [this] { std::wstring s = Settings::Get(L"source"); shell.Prompt(T("source.web.t"), s.compare(0, 4, L"http") == 0 ? s : L"https://", T("save"), [this](std::wstring u) { if (vl::ValidSource(u)) SetSource(u); else shell.Toast(T("source.bad"), Glyph::Warning); }); } } };
            if (own) m.push_back({ T("source.reset"), L"", Glyph::Refresh, [this] { SetSource(L""); } });
            shell.Menu(c.r() - 220, c.b() + 4, m, 220);
        }
        f.End();
        f.Text(T("source.note"));
        Updates::Form(f);
        AppearanceForm(f);
        AboutForm(f, {});
        scroll.End(f.y - y0 + 24);
    }
    void SetSource(const std::wstring& s) { Settings::Set(L"source", s); LoadCatalog(); }

    void Key(UINT k, bool ctrl, bool, bool alt) override {
        if (k == VK_F5 && !Busy()) { Refresh(); LoadCatalog(); }
        if (settings && (k == VK_ESCAPE || k == VK_BACK || (alt && k == VK_LEFT))) settings = false;
        if (ctrl && k == 'A' && !settings) for (auto& s : slot) if (s.has && !s.Busy() && !s.in) s.sel = true;
        shell.needFrame = true;
    }
};
}

// The new Visual Library, started from the data folder by the previous one: takes its place and opens from there.
static int TakePlace(const std::wstring& target, DWORD pid, bool elevated, bool restart, const std::wstring& data) {
    if (HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, pid)) { WaitForSingleObject(p, 30000); CloseHandle(p); }
    std::wstring self(32768, 0); self.resize(GetModuleFileNameW(nullptr, self.data(), 32768));
    const std::wstring extra = data.empty() ? L"" : L" \"--data-dir=" + data + L"\"", from = AppDataDir() + L"\\update";
    vl::Result r = vl::ReplaceProgram(self, target);
    if (r.e == vl::Err::Access && !elevated) {       // a folder only an administrator can change
        std::wstring args = L"--elevated \"--replace=" + target + L"\"" + extra; DWORD rc = 1;
        SHELLEXECUTEINFOW x{ sizeof(x) }; x.fMask = SEE_MASK_NOCLOSEPROCESS; x.lpVerb = L"runas"; x.lpFile = self.c_str(); x.lpParameters = args.c_str(); x.lpDirectory = from.c_str(); x.nShow = SW_SHOWNORMAL;
        if (ShellExecuteExW(&x) && x.hProcess) { WaitForSingleObject(x.hProcess, INFINITE); GetExitCodeProcess(x.hProcess, &rc); CloseHandle(x.hProcess); }
        if (!rc) r = {};
    }
    if (elevated) return r ? 0 : 1;
    if (!r) { Log("update", "error " + std::to_string((int)r.e), r.code); Settings::WriteTextAtomic(from + L"\\error.txt", std::to_wstring((int)r.e)); }
    if (restart) ShellExecuteW(nullptr, L"open", target.c_str(), extra.empty() ? nullptr : extra.c_str(), target.substr(0, target.find_last_of(L'\\')).c_str(), SW_SHOWNORMAL);
    return r ? 0 : 1;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    int n = 0; LPWSTR* v = CommandLineToArgvW(GetCommandLineW(), &n);
    std::wstring target, data; DWORD pid = 0, after = 0; bool elevated = false, restart = false;
    for (int i = 1; i < n; ++i) {
        std::wstring s = v[i];
        if (s.compare(0, 10, L"--replace=") == 0) target = s.substr(10);
        if (s.compare(0, 11, L"--data-dir=") == 0) data = s.substr(11);
        if (s.compare(0, 6, L"--pid=") == 0) pid = wcstoul(s.c_str() + 6, nullptr, 10);
        if (s.compare(0, 8, L"--after=") == 0) after = wcstoul(s.c_str() + 8, nullptr, 10);
        elevated |= s == L"--elevated"; restart |= s == L"--restart";
    }
    LocalFree(v);
    // The copy with administrator rights waits for the one that asked for them to close (only one window at a time).
    if (after) if (HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, after)) { WaitForSingleObject(p, 15000); CloseHandle(p); }
    if (!target.empty()) { if (!data.empty()) SetAppDataDir(data); CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); return TakePlace(target, pid, elevated, restart, data); }
    static VisualLib app;
    return shell.Run(inst, show, &app);
}
