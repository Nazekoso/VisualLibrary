#include "Updates.h"
#include <ctime>
#include <filesystem>

namespace fs = std::filesystem;

namespace {
enum class St { None, Checking, Latest, Found, Getting, Ready, Failed };
constexpr int64_t kHour = 3600;

struct State {
    St st = St::None;
    vl::Release rel; vl::Result err;
    vl::Phase phase = vl::Phase::Prepare; uint64_t done = 0, total = 0;
    bool managed = false, closed = false;      // installed by Visual Library; --data-dir profile
    bool manual = false, hidden = false, restart = false, opened = false, updated = false;
    std::wstring data;
    vl::Control ctl;
    std::mutex mx; std::condition_variable cv; int want = 0; std::atomic<bool> quit{ false };
};
// Never destroyed: the worker may still be waiting for the network when the program ends.
State& u = *new State;

bool IsLibrary() { return vl::kSelf.id == std::wstring(kApp.id); }
std::wstring Dir() { return u.data + L"\\update"; }
std::wstring Version(const std::wstring& v, bool beta) { return beta ? v + L" beta" : v; }
int64_t Number(const wchar_t* key) { return _wcstoi64(Settings::Get(key, L"0").c_str(), nullptr, 10); }
void Post(std::function<void()> f) { if (!u.quit) Host::Post([f] { f(); shell.needFrame = true; }); }
void Ask(int job) { { std::lock_guard l(u.mx); u.want = job; } u.cv.notify_all(); shell.needFrame = true; }

// "<version> <time>": the person asked to be reminded later about that version.
bool Postponed() {
    std::wstring s = Settings::Get(L"update.later"); size_t p = s.find(L' ');
    return p != std::wstring::npos && s.substr(0, p) == u.rel.version && _wcstoi64(s.c_str() + p, nullptr, 10) > time(nullptr);
}
void Check(bool manual) {
    if (u.st == St::Checking || u.st == St::Getting || u.st == St::Ready) return;
    u.st = St::Checking; u.manual = manual; Ask(1);
}
void Later() {
    Settings::Set(L"update.later", u.rel.version + L" " + std::to_wstring(time(nullptr) + 24 * kHour));
    u.st = u.rel.version.empty() ? St::None : St::Found; u.hidden = true; shell.needFrame = true;
}
void Get() { u.st = St::Getting; u.err = {}; u.hidden = false; u.phase = vl::Phase::Prepare; u.done = u.total = 0; u.ctl.cancel = false; Ask(2); }
void Restart() { u.restart = true; shell.Quit(); }

void Checked(const vl::Result& r, const std::vector<vl::Release>& v) {
    if (!r) { Log("update", "check error " + std::to_string((int)r.e), r.code); u.err = r; u.st = u.manual ? St::Failed : St::None; u.hidden = true; return; }
    Settings::Set(L"update.last", std::to_wstring(time(nullptr)));
    if (v.empty() || vl::CompareVersions(v[0].version, kApp.version) <= 0) { u.st = St::Latest; return; }
    u.rel = v[0]; u.st = St::Found; u.hidden = !u.manual && Postponed();
}
void Staged(const vl::Result& r) {
    if (r) { u.st = St::Ready; if (!shell.app->Working()) Restart(); return; }
    u.err = r; u.hidden = r.e == vl::Err::Cancelled; u.st = u.hidden ? St::Found : St::Failed;
    if (!u.hidden) Log("update", "download error " + std::to_string((int)r.e), r.code);
}
void Tick() {
    if (u.st == St::Found && u.hidden && !Postponed()) u.hidden = false;
    int64_t since = time(nullptr) - Number(L"update.last"), wait = (u.opened ? 24 : 4) * kHour;
    u.opened = true;
    if (u.st != St::Found && u.st != St::Failed && Settings::GetBool(L"update.auto", true) && (since < 0 || since >= wait)) Check(false);
}
void Work() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    for (bool first = true; !u.quit; first = false) {
        int job; vl::Release rel;
        {   // the first look waits for the application to settle, and for Update.exe to see that it opened well
            std::unique_lock l(u.mx);
            u.cv.wait_for(l, first ? std::chrono::seconds(15) : std::chrono::seconds(1800), [] { return u.want || u.quit; });
            job = u.want; u.want = 0; rel = u.rel;
        }
        if (u.quit) return;
        if (!job) {
            if (first && u.managed && !IsLibrary()) vl::Commit(ExeDir());
            if (first && u.updated) { std::error_code e; fs::remove_all(Dir(), e); }
            Post(Tick);
        } else if (job == 1) {
            std::vector<vl::Release> v; vl::Result r = vl::LoadReleases(Updates::Source(), vl::PublicKey(), Updates::Beta(), kApp.id, v);
            Post([r, v] { Checked(r, v); });
        } else {
            ULONGLONG last = 0; vl::Phase was = vl::Phase::Done;
            vl::Result r = vl::Stage(rel, Dir(), u.ctl, [&](vl::Phase p, uint64_t d, uint64_t t) {
                ULONGLONG now = GetTickCount64(); if (p == was && now - last < 60 && d != t) return;
                was = p; last = now;
                Post([p, d, t] { u.phase = p; u.done = d; u.total = t; });
            });
            Post([r] { Staged(r); });
        }
    }
}

std::wstring Notes() { return I18n::Current() == L"es" || u.rel.notesEn.empty() ? u.rel.notesEs : u.rel.notesEn; }

// The window is closed: the updater takes over. If it cannot even start, nothing has changed and the next check offers it again.
void Exit() {
    u.quit = true; u.ctl.cancel = true; u.cv.notify_all();
    if (u.st != St::Ready || (shell.quitting && !u.restart)) return;
    std::wstring exe = Dir() + L"\\" + (IsLibrary() ? u.rel.package : L"Update.exe"), cmd = L"\"" + exe + L"\" --pid=" + std::to_wstring(GetCurrentProcessId());
    Settings::WriteTextAtomic(Dir() + L"\\notes.txt", Notes());
    if (IsLibrary()) {
        std::wstring self(32768, 0); self.resize(GetModuleFileNameW(nullptr, self.data(), 32768));
        cmd += L" \"--replace=" + self + L"\"";
    } else {
        if (!CopyFileW((ExeDir() + L"\\Update.exe").c_str(), exe.c_str(), FALSE)) { Log("update", "Update.exe is missing", (long)GetLastError()); return; }
        cmd += std::wstring(L" --app=") + kApp.id + L" \"--dir=" + ExeDir() + L"\"";
    }
    if (u.closed || !IsLibrary()) cmd += L" \"--data-dir=" + u.data + L"\"";
    if (u.closed) cmd += L" --closed";
    if (shell.quitting) cmd += L" --restart";
    STARTUPINFOW si{ sizeof(si) }; PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, Dir().c_str(), &si, &pi)) { Log("update", "the updater did not start", (long)GetLastError()); return; }
    AllowSetForegroundWindow(pi.dwProcessId);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
}

std::wstring Progress() {
    if (u.phase != vl::Phase::Download) return T(u.phase == vl::Phase::Verify ? "update.verify" : "update.prepare");
    return std::to_wstring(u.total ? u.done * 100 / u.total : 0) + L" %  ·  " + TF("update.bytes", { FormatBytes(u.done), FormatBytes(u.total) });
}

// Small card over the lower right corner.
void Draw(const RectF& w) {
    bool on = !u.hidden && (u.st == St::Found || u.st == St::Getting || u.st == St::Ready || u.st == St::Failed) && !shell.DialogOpen();
    Ui& ui = shell.ui; Gfx& g = shell.gfx;
    float t = ui.Anim(MakeId("upd"), on ? 1.f : 0.f, 12.f);
    if (!on || t < 0.01f) return;
    const float W = std::min(372.f, w.w - 32), in = W - 40;
    std::wstring title, line, body; bool two = false; const bool bar = u.st == St::Getting;
    switch (u.st) {
    case St::Found: title = TF("update.new", { kApp.name }); line = TF("update.versions", { Version(u.rel.version, u.rel.beta), kApp.version, FormatBytes(u.rel.size) }); body = Notes(); two = true; break;
    case St::Getting: title = TF("update.getting", { Version(u.rel.version, u.rel.beta) }); line = Progress(); body = T("update.background"); break;
    case St::Ready: title = T("update.ready"); body = T("update.ready.d"); break;
    default: title = T("update.failed"); body = Updates::ErrorText(u.err, kApp.name); two = true;
    }
    float bh = 0; if (!body.empty()) g.MeasureText(body, 13, DWRITE_FONT_WEIGHT_NORMAL, in, &bh);
    bh = std::min(bh, 90.f);
    float H = 18 + 26 + (line.empty() ? 0 : 22) + (bar ? 18 : 0) + (bh > 0 ? bh + 12 : 0) + (u.st == St::Found ? 22 : 0) + 58;
    RectF r{ w.w - W - 16, w.h - std::max(16.f, shell.toastBottom) - H + 16 * (1 - t), W, H };
    ui.BeginOverlay(); ui.BlockRect(r);
    g.SetOpacity(t);
    g.SoftShadow(r, 18, ui.pal.shadow, 20);
    g.Glass(r, 18, WithAlpha(ui.pal.popup, 0.86f), ui.pal.popup); g.StrokeRound(r, 18, ui.pal.stroke);
    float x = r.x + 20, y = r.y + 18;
    ui.Label("upd-t", title, { x, y, in, 24 }, 15.5f, ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD); y += 26;
    if (!line.empty()) { g.Text(line, { x, y, in, 20 }, 12.5f, ui.pal.accentText, DWRITE_FONT_WEIGHT_SEMI_BOLD); ui.AccText(MakeId("upd-l"), { x, y, in, 20 }, line); y += 22; }
    if (bar) { if (u.phase == vl::Phase::Prepare) ui.Indeterminate({ x, y + 4, in, 5 }, ui.pal.accent); else ui.ProgressBar({ x, y + 4, in, 5 }, u.total ? (float)((double)u.done / u.total) : 0, ui.pal.accent); y += 18; }
    if (bh > 0) { ui.Label("upd-b", body, { x, y + 2, in, bh + 2 }, 13, ui.pal.textDim, DWRITE_FONT_WEIGHT_NORMAL, Align::Left, true); y += bh + 12; }
    if (u.st == St::Found) ui.Label("upd-n", T("update.how"), { x, y, in, 18 }, 12, ui.pal.textFaint);
    RectF b{ x, r.b() - 52, in, 36 };
    if (two) {
        float half = (in - 10) / 2;
        if (ui.Button(MakeId("upd-later"), { b.x, b.y, half, b.h }, T("update.later"), BtnStyle::Secondary)) Later();
        if (ui.Button(MakeId("upd-go"), { b.x + half + 10, b.y, half, b.h }, T(u.st == St::Failed ? "retry" : "update.now"), BtnStyle::Primary)) { if (u.rel.version.empty()) { u.st = St::None; Check(true); } else Get(); }
    } else if (bar) { if (ui.Button(MakeId("upd-stop"), { b.r() - 120, b.y, 120, b.h }, T("cancel"), BtnStyle::Secondary, !u.ctl.cancel)) u.ctl.cancel = true; }
    else if (ui.Button(MakeId("upd-restart"), { b.r() - 170, b.y, 170, b.h }, T("update.restart"), BtnStyle::Primary)) Restart();
    g.SetOpacity(1);
    ui.EndOverlay();
}
}

namespace Updates {
std::wstring Source() { std::wstring s = Settings::Get(L"source"); return s.empty() ? vl::DefaultSource() : s; }
bool Beta() { return Settings::GetBool(L"update.beta", *kApp.channel != 0); }

std::wstring ErrorText(const vl::Result& r, const std::wstring& app) {
    using E = vl::Err;
    switch (r.e) {
    case E::NoSource: return T("err.nosource"); case E::Offline: return T("err.offline"); case E::Server: return TF("err.server", { std::to_wstring(r.code) });
    case E::Missing: return T("err.missing"); case E::Signature: return T("err.signature"); case E::Hash: return T("err.hash"); case E::Package: return T("err.package");
    case E::Space: return T("err.space"); case E::Access: return T("err.access"); case E::Foreign: return T("err.foreign"); case E::Running: return TF("err.running", { app });
    case E::Busy: return T("err.busy"); case E::Start: return T("err.start"); case E::Cancelled: return T("err.cancelled"); default: return T("err.disk");
    }
}

void Start() {
    wchar_t full[2048]; DWORD n = GetFullPathNameW(AppDataDir().c_str(), 2048, full, nullptr); u.data = n && n < 2048 ? full : AppDataDir();
    int c = 0; LPWSTR* v = CommandLineToArgvW(GetCommandLineW(), &c);
    for (int i = 1; i < c; ++i) if (!wcsncmp(v[i], L"--data-dir=", 11)) u.closed = true;
    LocalFree(v);
    vl::Installed in; u.managed = IsLibrary() || vl::ReadInstall(ExeDir(), kApp.id, in);

    // What happened with the last update.
    std::wstring ran = Settings::Get(L"update.ran"), error = Settings::ReadText(Dir() + L"\\error.txt");
    if (ran != kApp.version) Settings::Set(L"update.ran", kApp.version);
    if (!ran.empty() && vl::CompareVersions(kApp.version, ran) > 0) {
        u.updated = true;
        std::wstring notes = Settings::ReadText(Dir() + L"\\notes.txt");
        Host::Post([notes] {
            std::function<void()> f; if (!notes.empty()) f = [notes] { shell.Dialog({ TF("update.done", { kApp.name, kApp.version }), notes, { { T("close"), BtnStyle::Primary, nullptr } }, nullptr, 0, 460 }); };
            shell.Toast(TF("update.done", { kApp.name, kApp.version }), Glyph::Check, notes.empty() ? L"" : T("update.notes"), f, 9);
        });
    } else if (!error.empty()) { u.err.e = (vl::Err)_wtoi(error.c_str()); u.st = St::Failed; DeleteFileW((Dir() + L"\\error.txt").c_str()); }

    shell.onDraw = Draw; shell.onExit = Exit;
    if (u.managed && !Source().empty()) std::thread(Work).detach();
}

void Form(::Form& f) {
    Ui& ui = shell.ui;
    const std::wstring name = std::wstring(kApp.name) + L" " + Version(kApp.version, *kApp.channel != 0);
    f.Title(T("update.title"));
    if (!u.managed || Source().empty()) {
        std::wstring repo = vl::Repository();
        f.Begin(1);
        RectF c = f.Row(name, T(u.managed ? "update.nosource" : "update.unmanaged"), repo.empty() ? 0.f : 130.f, Glyph::Download);
        if (!repo.empty() && ui.Button(MakeId("upd-web"), c, T("update.web"))) ShellExecuteW(nullptr, L"open", (L"https://github.com/" + repo + L"/releases").c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        f.End();
        return;
    }
    std::wstring s = u.st == St::Checking ? T("update.checking") : u.st == St::Found ? TF("update.found", { Version(u.rel.version, u.rel.beta) }) : u.st == St::Getting ? Progress()
        : u.st == St::Ready ? T("update.ready.d") : u.st == St::Failed ? ErrorText(u.err, kApp.name) : u.st == St::Latest ? T("update.latest") : T("update.idle");
    f.Begin(3);
    RectF c = f.Row(name, s, 170, Glyph::Download);
    if (u.st == St::Found) { if (ui.Button(MakeId("upd-f"), c, T("update.now"), BtnStyle::Primary)) Get(); }
    else if (u.st == St::Ready) { if (ui.Button(MakeId("upd-f"), c, T("update.restart"), BtnStyle::Primary)) Restart(); }
    else if (ui.Button(MakeId("upd-f"), c, T("update.check"), BtnStyle::Secondary, u.st != St::Checking && u.st != St::Getting)) Check(true);
    c = f.Row(T("update.auto"), T("update.auto.d"), 48, Glyph::Sync); bool b = Settings::GetBool(L"update.auto", true);
    if (ui.Toggle(MakeId("upd-a"), c, b, T("update.auto"))) Settings::SetBool(L"update.auto", b);
    c = f.Row(T("update.beta"), T("update.beta.d"), 48, Glyph::Info); b = Beta();
    if (ui.Toggle(MakeId("upd-e"), c, b, T("update.beta"))) { Settings::SetBool(L"update.beta", b); if (u.st == St::Found || u.st == St::Latest) { u.st = St::None; Check(true); } }
    f.End();
}
}
