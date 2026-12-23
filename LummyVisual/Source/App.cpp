// Lummy Visual: a video library page and a player whose controls float over the picture.
#include "../../Shared/Updates/Updates.h"
#include "Library.h"
#include "../../Shared/DesignSystem/Widgets.h"
#include "../../Shared/WindowsIntegration/Media.h"
#include "../../Shared/CommonInfrastructure/Queue.h"
#include <map>
#include <set>

const AppInfo kApp{ L"LummyVisual", L"Lummy Visual", APP_VERSION, 0xFF8A3D, 0xC2500F, 1180, 760, 560, 420, true, APP_CHANNEL };

namespace {
enum class View { Home, Player, Settings };
enum class Place { Home, Folders, Unseen, Seen, Coll };   // sections of the side menu
constexpr float kSpeeds[] = { 0.25f, 0.5f, 0.75f, 1, 1.25f, 1.5f, 1.75f, 2, 3 };
const wchar_t* kAspects[] = { L"", L"16:9", L"4:3", L"21:9", L"1:1", L"9:16" };

std::wstring SpeedText(float s) { wchar_t b[16]; swprintf_s(b, L"%.4g×", s); return b; }
std::wstring Quality(int w, int h) {
    if (!w || !h) return {};
    int s = std::min(w, h), l = std::max(w, h);
    if (l >= 7000) return L"8K";
    if (l >= 3800) return L"4K";
    if (l >= 2500) return L"1440p";
    if (l >= 1900) return L"1080p";
    if (l >= 1260) return L"720p";
    return std::to_wstring(s) + L"p";
}

struct Lummy : AppBase {
    Engine engine;
    Library lib;
    Thumbs thumbs{ &VideoThumbnail, 400, 220, 2 };
    View view = View::Home, settingsFrom = View::Home;
    HWND host = nullptr;

    // Playback
    PlayQueue queue;
    std::wstring current;                 // path on screen
    bool playerError = false, engineReady = false, sized = false, sawVideo = false;
    int volume = 80; bool muted = false;
    float speed = 1;
    int aspect = 0; bool fill = false;
    int64_t subDelay = 0, audioDelay = 0;
    int audioDevice = -1;
    double lastSave = 0, openedAt = 0;
    int64_t seekHold = -1; double seekHoldUntil = 0;
    bool panel = false, inspect = false;
    ScrollArea panelScroll;
    double clickAt = 0, toggledAt = -10;  // single click waits for a possible double click
    bool overChrome = false, dragWindow = false;
    std::vector<StreamInfo> streams;

    // Home
    std::wstring search, at;               // folder on screen, see ListFolder
    FolderLevel level;
    Place place = Place::Home; int coll = 0;           // coll: collection on screen
    std::vector<std::wstring> roots, missing;          // of the folder path; entries of the collection that are not there
    std::unordered_map<std::wstring, float> progress;  // lower-case path -> part already watched
    int unseen = 0;
    std::map<std::wstring, float> scrolls;             // where each page was left
    ScrollArea homeScroll, setScroll, sideScroll;
    std::vector<const VideoItem*> shown;
    float contX = 0;

    // ---- Life cycle --------------------------------------------------------

    static EngineOptions Options() {
        EngineOptions o;
        o.hardware = Settings::GetBool(L"hw", true);
        int s = Settings::GetInt(L"sub.size", 1);
        o.subSize = s == 0 ? 20 : s == 2 ? 12 : 16;
        o.subColor = Settings::GetInt(L"sub.color", 0) == 1 ? 0xFFE45C : 0xFFFFFF;
        o.subBox = Settings::GetBool(L"sub.box", false);
        std::wstring c = I18n::Current();
        o.lang = c == L"en" ? L"en" : c + L",en";
        return o;
    }

    bool Init() override {
        WNDCLASSW wc{};
        wc.lpfnWndProc = DefWindowProcW; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = L"LummyVideo";
        wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
        RegisterClassW(&wc);
        // Disabled child: the pointer always belongs to the main window.
        host = CreateWindowExW(0, L"LummyVideo", L"", WS_CHILD | WS_DISABLED | WS_CLIPSIBLINGS | WS_CLIPCHILDREN, 0, 0, 10, 10, shell.hwnd, nullptr, wc.hInstance, nullptr);
        if (!host) return false;
        volume = Settings::GetInt(L"volume", 80); muted = Settings::GetBool(L"muted", false);
        engine.onEvent = [this](EngineEvent e) { Host::Post([this, e] { OnEngine(e); }); };
        engine.Init(started_ = Options(), host);
        engine.SetVolume(volume); engine.SetMuted(muted);
        lib.changed = [this] { Filter(); shell.needFrame = true; };
        lib.Load();
        Filter();
        MediaActions a;
        a.play = [this] { if (!Playing()) Toggle(); };
        a.pause = [this] { if (Playing()) Toggle(); };
        a.stop = [this] { GoHome(); };
        a.next = [this] { Next(true); };
        a.prev = [this] { Prev(); };
        a.seek = [this](int64_t ms) { Seek(ms); };
        MediaKeys::Init(shell.hwnd, a);
        Updates::Start();
        return true;
    }
    void Shutdown() override {
        static bool done = false;
        if (done) return;
        done = true;
        SavePosition();
        MediaKeys::Shutdown();
        SetThreadExecutionState(ES_CONTINUOUS);
        engine.Shutdown();
        lib.Shutdown();
        thumbs.Stop(); previewJobs.Clear(); previewJobs.Stop(); ++hoverToken; hoverJobs.Clear(); hoverJobs.Stop();
        StopProbe();
    }
    bool Message(UINT m, WPARAM w, LPARAM, LRESULT&) override { return MediaKeys::Message(m, w); }
    bool NoNotices() override { return view == View::Player; }
    void Suspend(bool sleeping) override { if (sleeping) { if (Playing()) Toggle(); SavePosition(); } }
    void LanguageChanged() override { UpdateMedia(); }

    // ---- Playback ----------------------------------------------------------

    bool Playing() const { auto s = engine.State(); return view == View::Player && (s == PlayState::Playing || s == PlayState::Opening) && !playerError; }
    int64_t Time() const { return seekHold >= 0 && shell.ui.time < seekHoldUntil ? seekHold : engine.TimeMs(); }

    Assoc::Types FileTypes() override {
        return { T("assoc.kind"), T("assoc.desc"), VideoExts(), {}, L"video", { { L"play", T("assoc.folder"), L"" } } };
    }
    void Open(const std::vector<std::wstring>& v, bool enqueue) override {
        std::vector<QueueItem> items;
        std::wstring sub, offer;              // offer: a whole folder that could join the library
        for (auto& p : v) {
            std::wstring e = ExtOf(p);
            if (IsDirectory(p)) {
                std::vector<FoundFile> f; std::atomic<bool> no{ false };
                FindFilesIn(p, IsVideoExt, f, no);
                std::sort(f.begin(), f.end(), [](auto& a, auto& b) { return CompareNatural(a.path, b.path) < 0; });
                for (auto& x : f) items.push_back({ x.path, L"" });
                if (!f.empty() && v.size() == 1) offer = p;
            } else if (IsSubtitleExt(e)) sub = p;
            else if (PlaylistFile::IsPlaylist(p)) { for (auto& i : PlaylistFile::Read(p)) if (IsVideoExt(ExtOf(i.src))) items.push_back(i); }
            else if (IsVideoExt(e)) items.push_back({ p, L"" });
        }
        if (items.empty() && !sub.empty() && view == View::Player && !current.empty()) {
            shell.Toast(engine.AddSubtitleFile(sub) ? TF("sub.loaded", { FileNameOf(sub) }) : T("sub.failed"), Glyph::Subtitles);
            return;
        }
        if (items.empty()) { shell.Toast(T("open.none"), Glyph::Video); return; }
        if (enqueue && !queue.items.empty()) { queue.Append(items); shell.Toast(TN("queue.added", items.size()), Glyph::Queue); return; }
        if (v.size() == 1 && items.size() == 1 && !PlaylistFile::IsPlaylist(v[0])) { PlayInFolder(items[0].src); return; }
        queue.Set(items, 0);
        Start(queue.items[0].src);
        if (!offer.empty() && !InFolders(lib.folders, offer)) shell.Toast(TF("folder.offer", { FileNameOf(offer) }), Glyph::Folder, T("add"), [this, offer] { lib.AddFolder(offer); }, 8);
    }
    // One file: the other videos of its folder become previous and next.
    void PlayInFolder(const std::wstring& path) {
        auto sib = Files::Siblings(path, IsVideoExt);
        std::vector<QueueItem> v; int at = 0;
        for (auto& s : sib) { if (_wcsicmp(s.c_str(), path.c_str()) == 0) at = (int)v.size(); v.push_back({ s, L"" }); }
        queue.Set(v, at);
        Start(path);
    }

    void Start(const std::wstring& path, bool fromStart = false) {
        SavePosition();
        current = path;
        playerError = false; sized = sawVideo = false; inspect = false; streams.clear();
        subDelay = audioDelay = 0; aspect = 0; seekHold = -1; loopA = loopB = -1; marksFor.clear(); marks.clear();
        openedAt = shell.ui.time;
        if (!FileExists(path)) { playerError = true; Enter(); return; }
        int64_t at = fromStart || !Settings::GetBool(L"resume", true) ? 0 : lib.ResumeMs(path);
        engine.Reconfigure(started_ = Options());
        engine.SetRate(speed);
        engine.Open(path, at);
        if (at > 0) shell.Toast(TF("resumed", { FormatTime(at) }), Glyph::History, T("resume.start"), [this] { Seek(0); }, 6);
        Enter();
    }
    void Enter() {
        view = View::Player;
        shell.SetTitle(StemOf(current));
        shell.lastMove = shell.ui.time;
        Layout();
        ShowWindow(host, playerError ? SW_HIDE : SW_SHOWNA);
        shell.SetVideoOverlay(!playerError);
        UpdateMedia();
        shell.needFrame = true;
    }
    void GoHome() {
        SavePosition();
        if (shell.fullscreen) shell.ToggleFullscreen();
        shell.SetMini(false);
        engine.Stop();
        view = View::Home; current.clear(); playerError = false; panel = inspect = false;
        ShowWindow(host, SW_HIDE);
        shell.SetVideoOverlay(false);
        shell.SetTitle(L"");
        shell.cursorHidden = false; shell.forceDark = false; shell.captionAlpha = 1;
        Filter();
        UpdateMedia();
        shell.needFrame = true;
    }
    void SavePosition() {
        if (current.empty() || view != View::Player || playerError || engine.LengthMs() <= 0) return;
        lib.Remember(current, engine.State() == PlayState::Ended ? engine.LengthMs() : engine.TimeMs(), engine.LengthMs());
        lastSave = shell.ui.time;
    }

    void Toggle() {
        if (view != View::Player) return;
        auto s = engine.State();
        if (playerError || s == PlayState::Ended || s == PlayState::Stopped || s == PlayState::Error) { Start(current, true); return; }
        bool pause = s != PlayState::Paused;
        engine.Pause(pause);
        shell.Osd(T(pause ? "paused" : "playing"), pause ? Glyph::Pause : Glyph::Play);
        if (pause) SavePosition();
    }
    void Seek(int64_t ms) {
        if (engine.LengthMs() <= 0) return;
        ms = std::clamp<int64_t>(ms, 0, engine.LengthMs());
        engine.SeekMs(ms);
        seekHold = ms; seekHoldUntil = shell.ui.time + 0.4;   // until libVLC reports the new time
        UpdateMedia(); shell.needFrame = true;
    }
    void Skip(int s) { Seek(Time() + s * 1000); shell.Osd((s > 0 ? L"+" : L"−") + std::to_wstring(abs(s)) + L" s   " + FormatTime(std::clamp<int64_t>(Time(), 0, engine.LengthMs()))); }
    void SetVolume(int v) {
        volume = std::clamp(v, 0, 100);
        if (muted && v > 0) { muted = false; engine.SetMuted(false); }
        engine.SetVolume(volume);
        Settings::SetInt(L"volume", volume); Settings::SetBool(L"muted", muted);
        shell.Osd(std::to_wstring(volume) + L" %", VolumeGlyph(), volume / 100.f);
    }
    void Mute() { muted = !muted; engine.SetMuted(muted); Settings::SetBool(L"muted", muted); shell.Osd(T(muted ? "muted" : "unmuted"), VolumeGlyph()); }
    wchar_t VolumeGlyph() const { return muted ? Glyph::Mute : volume == 0 ? Glyph::Volume0 : volume < 34 ? Glyph::Volume1 : volume < 67 ? Glyph::Volume2 : Glyph::Volume3; }
    void SetSpeed(float s) { speed = std::clamp(s, 0.25f, 3.f); engine.SetRate(speed); shell.Osd(T("speed") + L"  " + SpeedText(speed), Glyph::Speed); }
    void StepSpeed(int d) {
        int i = 3; for (int k = 0; k < 9; ++k) if (fabsf(kSpeeds[k] - speed) < 0.01f) i = k;
        SetSpeed(kSpeeds[std::clamp(i + d, 0, 8)]);
    }
    void Next(bool user) {
        int i = queue.Next(user);
        if (i < 0) return;
        queue.Jump(i);
        Start(queue.items[i].src);
    }
    void Prev() {
        if (Time() > 5000 && !playerError) { Seek(0); return; }
        int i = queue.Prev();
        if (i < 0 || i == queue.current) { Seek(0); return; }
        queue.Jump(i);
        Start(queue.items[i].src);
    }
    void SetPicture(int a, bool f) {
        aspect = a; fill = f;
        ApplyPicture();
        shell.Osd(fill ? T("pic.fill") : aspect ? std::wstring(kAspects[aspect]) : T("pic.auto"), Glyph::Aspect);
    }
    void ApplyPicture() { RECT r; GetClientRect(host, &r); engine.SetPicture(kAspects[aspect], fill, r.right, r.bottom); }
    void Delay(Engine::Kind k, int ms) {
        int64_t& d = k == Engine::Kind::Audio ? audioDelay : subDelay;
        d = ms == 0 ? 0 : std::clamp<int64_t>(d + ms, -60000, 60000);
        engine.SetDelay(k, d * 1000);
        shell.Osd(TF(k == Engine::Kind::Audio ? "audio.delay" : "sub.delay", { (d > 0 ? L"+" : L"") + std::to_wstring(d) }), k == Engine::Kind::Audio ? Glyph::Audio : Glyph::Subtitles);
    }
    void Cycle(Engine::Kind k) {
        auto t = engine.Tracks(k);
        if (t.empty()) return;
        int cur = engine.Current(k), at = 0;
        for (size_t i = 0; i < t.size(); ++i) if (t[i].id == cur) at = (int)i;
        at = (at + 1) % (int)t.size();
        if (k == Engine::Kind::Audio && t[at].id == -1 && t.size() > 1) at = (at + 1) % (int)t.size();
        engine.Select(k, t[at].id);
        shell.Osd(TrackName(t[at]), k == Engine::Kind::Audio ? Glyph::Audio : Glyph::Subtitles);
    }
    static std::wstring TrackName(const Track& t) { return t.id == -1 ? T("track.off") : t.name; }

    void OnEngine(EngineEvent e) {
        if (e == EngineEvent::Ready) { engineReady = true; if (engine.Failed()) { shell.Dialog({ T("engine.title"), T("engine.body"), { { T("ok"), BtnStyle::Primary, nullptr } } }); } return; }
        if (view != View::Player) return;
        if (e == EngineEvent::State) {
            auto s = engine.State();
            if (s == PlayState::Playing) { engine.SetVolume(volume); engine.SetMuted(muted); ApplyAdjust(); }
            if (s == PlayState::Error) Fail();
            if (s == PlayState::Ended && !sawVideo) Fail();   // damaged files end at once, without a picture
            else if (s == PlayState::Ended) {
                SavePosition();
                int i = Settings::GetBool(L"autoplay", true) ? queue.Next(false) : -1;
                if (i >= 0) { queue.Jump(i); Start(queue.items[i].src); return; }
                shell.lastMove = shell.ui.time;
            }
            SetThreadExecutionState(ES_CONTINUOUS | (s == PlayState::Playing ? ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED : 0));
        }
        if (e == EngineEvent::Vout || e == EngineEvent::Tracks) { if (engine.HasVideo()) { sawVideo = true; ApplyPicture(); FitWindow(); } streams = engine.Streams(); }
        if (e == EngineEvent::Time && shell.ui.time - lastSave > 15) SavePosition();
        UpdateMedia();
        if (e != EngineEvent::Time || Chrome() > 0.01f || inspect) shell.needFrame = true;
    }
    void Fail() { playerError = true; if (shell.fullscreen) shell.ToggleFullscreen(); ShowWindow(host, SW_HIDE); shell.SetVideoOverlay(false); Log("player", "cannot play"); }

    void UpdateMedia() {
        MediaState s;
        s.any = view == View::Player && !current.empty() && !playerError;
        s.playing = Playing(); s.video = true;
        s.title = StemOf(current);
        s.canNext = queue.items.size() > 1; s.canPrev = true;
        s.posMs = Time(); s.lenMs = engine.LengthMs();
        MediaKeys::Update(s);
    }

    // ---- Window and picture ------------------------------------------------

    void Layout() {
        RECT r; GetClientRect(shell.hwnd, &r);
        SetWindowPos(host, HWND_BOTTOM, 0, 0, r.right, r.bottom, SWP_NOACTIVATE);
        if (view == View::Player) ApplyPicture();
    }
    void Resized() override {
        Layout();
        if (view == View::Player && !sized) Host::Post([this] { FitWindow(); });   // the video started in full screen
    }

    // The window takes the shape of the video, so there are no needless bars.
    void FitWindow() {
        if (sized || shell.fullscreen || shell.mini || IsZoomed(shell.hwnd) || !Settings::GetBool(L"fit.window", true)) return;
        unsigned vw = 0, vh = 0;
        if (!engine.DisplaySize(vw, vh)) return;
        sized = true;
        RECT r; GetWindowRect(shell.hwnd, &r);
        MONITORINFO mi{ sizeof(mi) }; GetMonitorInfoW(MonitorFromWindow(shell.hwnd, MONITOR_DEFAULTTONEAREST), &mi);
        double area = (double)(r.right - r.left) * (r.bottom - r.top), W = std::sqrt(area * vw / vh), H = W * vh / vw, maxH = (mi.rcWork.bottom - mi.rcWork.top) * 0.92, maxW = (mi.rcWork.right - mi.rcWork.left) * 0.96;
        if (H > maxH) { H = maxH; W = H * vw / vh; }
        if (W > maxW) { W = maxW; H = W * vh / vw; }
        W = std::max(W, kApp.minW * shell.dpi / 96.0); H = std::max(H, kApp.minH * shell.dpi / 96.0);
        int x = (r.left + r.right) / 2 - (int)W / 2, y = (r.top + r.bottom) / 2 - (int)H / 2;
        x = std::clamp(x, (int)mi.rcWork.left, std::max((int)mi.rcWork.left, (int)(mi.rcWork.right - W))); y = std::clamp(y, (int)mi.rcWork.top, std::max((int)mi.rcWork.top, (int)(mi.rcWork.bottom - H)));
        SetWindowPos(shell.hwnd, nullptr, x, y, (int)W, (int)H, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    // Dragging an edge keeps the proportions of the video.
    bool Sizing(WPARAM edge, RECT* r) override {
        unsigned vw = 0, vh = 0;
        if (view != View::Player || playerError || fill || !Settings::GetBool(L"fit.window", true) || !engine.DisplaySize(vw, vh)) return false;
        double a = (double)vw / vh, minW = kApp.minW * shell.dpi / 96, minH = kApp.minH * shell.dpi / 96;
        double w = r->right - r->left, h = r->bottom - r->top;
        if (edge == WMSZ_TOP || edge == WMSZ_BOTTOM) w = h * a; else h = w / a;
        double k = std::max({ 1.0, minW / w, minH / h });
        w *= k; h *= k;
        if (edge == WMSZ_LEFT || edge == WMSZ_TOPLEFT || edge == WMSZ_BOTTOMLEFT) r->left = r->right - (LONG)w; else r->right = r->left + (LONG)w;
        if (edge == WMSZ_TOP || edge == WMSZ_TOPLEFT || edge == WMSZ_TOPRIGHT) r->top = r->bottom - (LONG)h; else r->bottom = r->top + (LONG)h;
        return true;
    }

    // ---- Player ------------------------------------------------------------

    float chrome_ = 0;
    float Chrome() const { return chrome_; }
    bool DarkCaption() override { return view == View::Player && !playerError; }

    void Draw(const RectF& w) override {
        if (view == View::Settings) DrawSettings(w);
        else if (view == View::Player && !playerError) DrawPlayer(w);
        else if (view == View::Player) DrawError(w);
        else DrawHome(w);
    }

    void DrawError(const RectF& w) {
        shell.forceDark = false; shell.captionAlpha = 1; shell.cursorHidden = false;
        if (BackButton()) { GoHome(); return; }
        bool gone = !FileExists(current);
        int r = EmptyState({ 0, kCap, w.w, w.h - kCap - 30 }, Glyph::Warning, T("error.title"), T(gone ? "error.missing" : "error.decode"), queue.items.size() > 1 ? T("media.next") : T("open.file"), T("retry"));
        if (r == 1) { if (queue.items.size() > 1) Next(true); else PickFiles(); }
        if (r == 2) Start(current);
    }
    bool BackButton() {
        RectF b{ 10, 4, 36, 32 };
        shell.CaptionHole(b);
        return shell.ui.IconButton(MakeId("back"), b, Glyph::Back, DarkCaption() ? Rgba(0xFFFFFF) : shell.ui.pal.text, true, T("back"), 14);
    }

    void DrawPlayer(const RectF& w) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        shell.forceDark = true;
        DrawBars(w);
        auto st = engine.State();
        double idle = ui.time - std::max(shell.lastMove, ui.FocusVisible() ? shell.lastInput : 0.0);
        bool still = st == PlayState::Paused || st == PlayState::Ended;
        bool show = idle < 2.5 || overChrome || still || shell.MenuOpen() || shell.DialogOpen() || panel || ui.mouseDown;
        if (idle < 2.5) shell.WakeIn(2.52 - idle);
        float c = chrome_ = ui.Anim(MakeId("chrome"), show ? 1.f : 0.f, show ? 18.f : 8.f);
        shell.cursorHidden = !show && shell.fullscreen;
        shell.captionAlpha = c;
        overChrome = false;

        if (st == PlayState::Opening || (st == PlayState::Playing && !engine.HasVideo())) {
            double t = ui.time - openedAt;
            if (engine.Undecodable() && !engine.HasVideo()) { engine.Stop(); Fail(); return; }
            if (t > 12 && !engine.HasVideo() && engine.State() == PlayState::Playing) { engine.Stop(); Fail(); return; }   // sound only, or a codec nobody opens
            if (t > 0.35) { ui.Spinner(w.w / 2, w.h / 2, 20, Rgba(0xFFFFFF), 3); ui.KeepAnimating(); } else shell.WakeIn(0.36 - t);
        }

        if (loopA >= 0 && loopB > loopA && st == PlayState::Playing && engine.TimeMs() >= loopB && seekHold < 0) Seek(loopA);
        if (shell.mini) { if (c > 0.01f) DrawMini(w, c); Pointer(w); return; }
        if (c > 0.01f) {
            g.SetOpacity(c);
            g.FillRoundGradient({ 0, 0, w.w, 96 }, 0, Rgba(0x000000, 0.55f), Rgba(0x000000, 0), false);
            float x = 18;
            if (!shell.fullscreen) { if (BackButton()) { GoHome(); return; } x = 56; }
            else if (ui.IconButton(MakeId("back"), { 14, 8, 36, 32 }, Glyph::Back, Rgba(0xFFFFFF), true, T("back"), 14)) { GoHome(); return; } else x = 60;
            ui.Label("title", StemOf(current), { x, shell.fullscreen ? 4.f : 0.f, w.w - x - 160, kCap }, 14.f, Rgba(0xFFFFFF), DWRITE_FONT_WEIGHT_SEMI_BOLD);
            DrawBar(w, c);
            g.SetOpacity(1);
        }
        float p = ui.Anim(MakeId("panel"), panel ? 1.f : 0.f, 14.f);
        if (p > 0.01f) DrawPanel(w, p);
        float n = ui.Anim(MakeId("inspect"), inspect ? 1.f : 0.f, 14.f);
        if (n > 0.01f) DrawInspector(w, n);
        Pointer(w);
        if (clickAt > 0) {
            if (ui.time >= clickAt) { clickAt = 0; toggledAt = ui.time; Toggle(); } else shell.WakeIn(clickAt - ui.time);
        }
    }

    // The video window is transparent where libVLC paints nothing: the bars are drawn here.
    void DrawBars(const RectF& w) {
        Gfx& g = shell.gfx;
        unsigned vw = 0, vh = 0;
        if (!engine.HasVideo() || !engine.DisplaySize(vw, vh) || !vw || !vh) { g.FillRect(w, Rgba(0x000000)); return; }
        if (fill) return;
        static const double ratio[] = { 0, 16 / 9., 4 / 3., 21 / 9., 1, 9 / 16. };
        double a = aspect ? ratio[aspect] : (double)vw / vh;
        float W = std::min(w.w, (float)(w.h * a)), H = std::min(w.h, (float)(w.w / a)), bx = (w.w - W) / 2, by = (w.h - H) / 2;
        if (bx > 0.4f) { g.FillRect({ 0, 0, bx + 0.5f, w.h }, Rgba(0x000000)); g.FillRect({ w.w - bx - 0.5f, 0, bx + 1, w.h }, Rgba(0x000000)); }
        if (by > 0.4f) { g.FillRect({ 0, 0, w.w, by + 0.5f }, Rgba(0x000000)); g.FillRect({ 0, w.h - by - 0.5f, w.w, by + 1 }, Rgba(0x000000)); }
    }

    void Pointer(const RectF& w) {
        Ui& ui = shell.ui;
        if (!ui.Hover(w) || overChrome || (ui.my < kCap && !shell.fullscreen)) return;
        if (ui.wheel != 0) SetVolume(volume + (int)std::lround(ui.wheel * 5));
        if (ui.rightPressed) ContextMenu(ui.mx, ui.my);
        if (ui.pressed && !shell.activatingClick) {
            if (ui.dblClick) {
                // Double click only changes the window: undo a pause that the first click may have started.
                clickAt = 0;
                if (ui.time - toggledAt < GetDoubleClickTime() / 1000.0 + 0.1) engine.Pause(engine.State() != PlayState::Paused);
                toggledAt = -10;
                if (shell.mini) shell.SetMini(false); else shell.ToggleFullscreen();
            } else if (panel || inspect) panel = inspect = false;
            else clickAt = ui.time + 0.22;
        }
        if (ui.midPressed) shell.ToggleFullscreen();
    }

    void DrawBar(const RectF& w, float c) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        const D2D1_COLOR_F fg = Rgba(0xFFFFFF);
        float right = panel ? 356.f : 0.f, W = std::min(w.w - right - 32, 900.f), H = 96;
        RectF r{ (w.w - right - W) / 2, w.h - H - 18 + 14 * (1 - c), W, H };
        shell.toastBottom = H + 34;
        g.Glass(r, 20, Rgba(0x14100E, 0.38f), Rgba(0x1C1D20, 0.90f));
        g.StrokeRound(r, 20, Rgba(0xFFFFFF, 0.14f));
        if (ui.Hover(r)) overChrome = true;

        int64_t len = engine.LengthMs(), t = std::min(Time(), std::max<int64_t>(len, 0));
        bool canSeek = len > 0;
        float v = canSeek ? (float)((double)t / len) : 0, hover = -1;
        RectF s{ r.x + 76, r.y + 8, r.w - 152, 26 };
        std::wstring spoken = FormatTime(t) + L" / " + FormatTime(len);
        if (ui.Slider(MakeId("seek"), s, v, 0, 1, T("position"), &hover, canSeek ? 5000.f / len : 0.05f, 5, spoken) && canSeek) {
            int64_t to = (int64_t)(v * len);
            seekHold = to; seekHoldUntil = ui.time + 0.5;
            static double last = 0;
            if (ui.time - last > 0.08 || ui.released || !ui.mouseDown) { last = ui.time; engine.SeekMs(to); }
            seekPending = true; t = to;
        }
        if (seekPending && !ui.mouseDown) { seekPending = false; engine.SeekMs(seekHold); seekHoldUntil = ui.time + 0.5; }
        if (canSeek) SeekMarks(s, len);
        g.Text(FormatTime(t), { r.x + 12, s.y, 58, s.h }, 12.5f, fg, DWRITE_FONT_WEIGHT_SEMI_BOLD, Align::Right);
        g.Text(len > 0 ? L"−" + FormatTime(len - t) : L"", { s.r() + 8, s.y, 60, s.h }, 12.5f, WithAlpha(fg, 0.8f));
        float pv = ui.Anim(MakeId("seek-pv"), canSeek && hover >= 0 ? 1.f : 0.f, 16.f);
        if (canSeek && hover >= 0) lastHover = hover;
        if (canSeek && pv > 0.01f) {
            std::wstring h = FormatTime((int64_t)(lastHover * len));
            std::wstring ch = ChapterAt((int64_t)(lastHover * len));
            if (!ch.empty()) h = h + L"  ·  " + ch;
            float tw = g.MeasureText(h, 12.5f) + 24;
            ID2D1Bitmap* b = sawVideo && FileExists(current) ? Preview((int64_t)(lastHover * len), len) : nullptr;
            float bw = 0, bh = 0;
            if (b) { auto sz = b->GetSize(); bw = 200; bh = std::min(150.f, bw * sz.height / std::max(1.f, sz.width)); bw = bh * sz.width / std::max(1.f, sz.height); }
            float boxW = std::max(tw, bw + 8);
            float lift = 8 * (1 - pv);
            RectF q{ std::clamp(s.x + lastHover * s.w - boxW / 2, 4.f, w.w - boxW - 4), r.y - 34 - (b ? bh + 8 : 0) + lift, boxW, 26 + (b ? bh + 8 : 0) };
            g.SetOpacity(pv);
            g.SoftShadow(q, 10, Rgba(0x000000, 0.35f), 14);
            g.Glass(q, 10, Rgba(0x14100E, 0.45f), Rgba(0x1C1D20, 0.95f));
            if (b) g.DrawBitmap(b, { q.x + 4, q.y + 4, q.w - 8, bh }, 1.f, true, 7);
            g.Text(h, { q.x, q.b() - 26, q.w, 26 }, 12.5f, fg, DWRITE_FONT_WEIGHT_SEMI_BOLD, Align::Center);
            g.SetOpacity(1);
        }

        float cy = r.y + 64, bh = 38;
        bool wide = r.w > 700;
        auto btn = [&](const char* id, float x, wchar_t ic, const std::wstring& tip, bool en = true, float size = 16, bool on = false) {
            return ui.IconButton(MakeId(id), { x, cy - bh / 2, bh, bh }, ic, fg, en, tip, size, on);
        };
        float x = r.x + 14;
        if (btn("mute", x, VolumeGlyph(), T(muted ? "unmute" : "mute") + L"  (M)")) Mute();
        if (r.w > 620) {
            float vol = muted ? 0 : (float)volume;
            if (ui.Slider(MakeId("vol"), { x + 42, cy - 13, 92, 26 }, vol, 0, 100, T("volume"), nullptr, 0.05f)) SetVolume((int)std::lround(vol));
        }
        float cx = r.x + r.w / 2;
        bool many = queue.items.size() > 1, playing = engine.State() == PlayState::Playing || engine.State() == PlayState::Opening;
        if (ui.RoundPrimary(MakeId("play"), cx, cy, 23, engine.State() == PlayState::Ended ? Glyph::Refresh : playing ? Glyph::Pause : Glyph::Play, T(playing ? "media.pause" : "media.play") + L"  (" + T("key.space") + L")", 19)) Toggle();
        if (btn("next", cx + (wide ? 76.f : 32.f), Glyph::Next, T("media.next") + L"  (N)", many)) Next(true);
        if (btn("prev", cx - (wide ? 114.f : 70.f), Glyph::Prev, T("media.prev") + L"  (P)")) Prev();
        if (wide) {
            if (btn("back10", cx - 72, Glyph::Rewind, T("skip.back") + L"  (J)")) Skip(-10);
            if (btn("fwd10", cx + 34, Glyph::Forward, T("skip.forward") + L"  (L)")) Skip(10);
        }
        x = r.r() - 14 - bh;
        if (btn("full", x, shell.fullscreen ? Glyph::ExitFullScreen : Glyph::FullScreen, T(shell.fullscreen ? "fullscreen.exit" : "fullscreen") + L"  (F)")) { shell.ToggleFullscreen(); return; }
        x -= bh;
        if (btn("queue", x, Glyph::Queue, T("queue") + L"  (Q)", true, 16, panel)) { panel = !panel; inspect = false; }
        x -= bh;
        float my = r.y - 6;
        if (btn("more", x, Glyph::More, T("more"))) shell.Menu(x - 60, my, PictureMenu(), 230, true);
        x -= bh;
        if (btn("audio", x, Glyph::Language, T("audio") + L"  (A)", true)) shell.Menu(x - 60, my, AudioMenu(), 240, true);
        x -= bh;
        if (btn("subs", x, Glyph::Subtitles, T("subs") + L"  (S)", true)) shell.Menu(x - 60, my, SubMenu(), 240, true);
        x -= bh + 14;
        if (r.w > 560) {
            RectF q{ x, cy - bh / 2, bh + 12, bh };
            float h = 0;
            if (ui.Area(MakeId("speed"), q, T("speed") + L" " + SpeedText(speed), &h)) shell.Menu(q.x - 60, my, SpeedMenu(), 160, true);
            if (ui.Hover(q)) { ui.wantHand = true; ui.ShowTip(MakeId("speed"), q, T("speed")); }
            g.FillRound(q, 9, Rgba(0xFFFFFF, 0.12f * h));
            if (ui.FocusVisible() && ui.Focused() == MakeId("speed")) ui.FocusRing(q, 9);
            g.Text(SpeedText(speed), q, 13, speed == 1 ? fg : ui.pal.accentText, DWRITE_FONT_WEIGHT_SEMI_BOLD, Align::Center);
        }
    }
    bool seekPending = false; float lastHover = 0;
    // Pictures for the seek bar: asked for while the pointer moves over it, kept for the file that is open.
    Workers previewJobs{ 1 };
    std::wstring previewFor; std::map<int, ComPtr<ID2D1Bitmap>> previews; std::set<int> previewAsked; int previewGen = 0;
    int64_t PreviewStep(int64_t len) const { return std::max<int64_t>(2000, len / 150); }
    ID2D1Bitmap* Preview(int64_t ms, int64_t len) {
        Gfx& g = shell.gfx;
        if (previewFor != current || previewGen != g.Generation()) { previewJobs.Clear(); previews.clear(); previewAsked.clear(); previewFor = current; previewGen = g.Generation(); }
        int64_t step = PreviewStep(len); int b = (int)(ms / step);
        if (previewAsked.insert(b).second) {
            previewJobs.Run([this, path = current, b, at = b * step + step / 2] {
                Pixels p = VideoFrameAt(path, at, 240);
                if (p) Host::Post([this, path, b, p = std::move(p)] { if (path == previewFor) { previews[b] = shell.gfx.CreateBitmapBGRA(p.w, p.h, p.px.data(), p.w * 4); shell.needFrame = true; } });
            });
        }
        for (int d = 0; d < 6; ++d) { if (auto it = previews.find(b - d); it != previews.end()) return it->second.Get(); if (auto it = previews.find(b + d); it != previews.end()) return it->second.Get(); }
        return nullptr;
    }

    // ---- Player menus ------------------------------------------------------

    std::vector<MenuItem> SpeedMenu() { std::vector<MenuItem> v; for (float s : kSpeeds) v.push_back({ SpeedText(s), L"", 0, [this, s] { SetSpeed(s); }, fabsf(speed - s) < 0.01f }); return v; }
    std::vector<MenuItem> TrackItems(Engine::Kind k) {
        std::vector<MenuItem> v;
        int cur = engine.Current(k);
        for (auto& t : engine.Tracks(k)) v.push_back({ TrackName(t), L"", 0, [this, k, id = t.id] { engine.Select(k, id); }, t.id == cur });
        return v;
    }
    std::vector<MenuItem> SubMenu() {
        auto v = TrackItems(Engine::Kind::Subtitle);
        bool any = v.size() > 1;
        if (v.empty()) v.push_back({ T("subs.none"), L"", 0, nullptr, false, false });
        v.push_back(MenuItem::Sep());
        v.push_back({ T("subs.load"), L"", Glyph::OpenFile, [this] {
            auto f = Files::PickFiles({ { T("filter.subs"), L"*.srt;*.ass;*.ssa;*.vtt;*.sub;*.smi;*.ttml;*.stl" } }, false);
            if (!f.empty()) Open(f, false);
        } });
        v.push_back({ T("subs.earlier"), L"G", 0, [this] { Delay(Engine::Kind::Subtitle, -50); }, false, any });
        v.push_back({ T("subs.later"), L"H", 0, [this] { Delay(Engine::Kind::Subtitle, 50); }, false, any });
        v.push_back({ T("delay.reset"), L"", 0, [this] { Delay(Engine::Kind::Subtitle, 0); }, false, subDelay != 0 });
        return v;
    }
    std::vector<MenuItem> AudioMenu() {
        auto v = TrackItems(Engine::Kind::Audio);
        if (v.empty()) v.push_back({ T("audio.none"), L"", 0, nullptr, false, false });
        v.push_back(MenuItem::Sep());
        MenuItem dev{ T("audio.device"), L"", Glyph::Speaker };
        dev.sub.push_back({ T("audio.default"), L"", 0, [this] { audioDevice = -1; engine.SetAudioDevice(-1); }, audioDevice == -1 });
        for (auto& d : engine.AudioDevices()) dev.sub.push_back({ d.name, L"", 0, [this, i = d.id] { audioDevice = i; engine.SetAudioDevice(i); }, audioDevice == d.id });
        v.push_back(dev);
        MenuItem sync{ T("audio.sync"), L"", Glyph::Sync };
        sync.sub = { { T("audio.earlier"), L"", 0, [this] { Delay(Engine::Kind::Audio, -50); } }, { T("audio.later"), L"", 0, [this] { Delay(Engine::Kind::Audio, 50); } },
                     { T("delay.reset"), L"", 0, [this] { Delay(Engine::Kind::Audio, 0); }, false, audioDelay != 0 } };
        v.push_back(sync);
        return v;
    }
    // Saves the frame on screen in Pictures\Lummy Visual, named after the video and the moment.
    void Snap() {
        if (!sawVideo || playerError) return;
        std::wstring dir = Files::PicturesFolder(kApp.name);
        if (dir.empty()) { shell.Toast(T("save.failed"), Glyph::Warning); return; }
        std::wstring t = FormatTime(Time()); for (auto& ch : t) if (ch == L':') ch = L'.';
        std::wstring file = dir + L"\\" + StemOf(current) + L" " + t;
        std::wstring path = file + L".png"; for (int i = 2; FileExists(path); ++i) path = file + L" (" + std::to_wstring(i) + L").png";
        if (!engine.Snapshot(path)) { shell.Toast(T("save.failed"), Glyph::Warning); return; }
        shell.Toast(T("snap.saved"), Glyph::Picture, T("snap.show"), [path] { Files::ShowInExplorer(path); }, 6);
    }
    // ---- Loop, chapters, picture, mini window ----------------------------------

    int64_t loopA = -1, loopB = -1;
    void ABLoop() {
        if (view != View::Player || engine.LengthMs() <= 0) return;
        int64_t t = Time();
        if (loopA < 0) { loopA = t; shell.Osd(TF("loop.a", { FormatTime(t) }), Glyph::RepeatOne); }
        else if (loopB < 0 && t > loopA + 500) { loopB = t; shell.Osd(TF("loop.on", { FormatTime(loopA), FormatTime(loopB) }), Glyph::RepeatAll); Seek(loopA); }
        else { loopA = loopB = -1; shell.Osd(T("loop.off"), Glyph::RepeatAll); }
        shell.needFrame = true;
    }
    std::vector<Engine::Mark> marks; std::wstring marksFor;
    std::wstring ChapterAt(int64_t ms) const {
        std::wstring n;
        for (size_t i = 0; i < marks.size() && marks[i].ms <= ms; ++i) n = marks[i].name.empty() ? TF("chapter", { std::to_wstring(i + 1) }) : marks[i].name;
        return marks.size() > 1 ? n : L"";
    }
    // Chapter starts and the A-B loop drawn over the seek bar.
    void SeekMarks(const RectF& s, int64_t len) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        if (marksFor != current && engine.State() == PlayState::Playing) { marksFor = current; marks = engine.ChapterMarks(); }
        float cy = s.y + s.h / 2;
        for (size_t i = 1; i < marks.size(); ++i) { float x = s.x + s.w * (float)marks[i].ms / len; g.FillRect({ x - 1, cy - 4, 2, 8 }, Rgba(0x000000, 0.7f)); }
        if (loopA >= 0) {
            float a = s.x + s.w * (float)loopA / len, b = loopB > loopA ? s.x + s.w * (float)loopB / len : a + 2;
            float in = ui.Appear(MakeId("loop-in", (uint64_t)loopA), 10.f);
            g.FillRound({ a, cy - 5, std::max(2.f, (b - a) * in), 10 }, 5, WithAlpha(ui.pal.accent, 0.45f));
            g.FillRound({ a - 1.5f, cy - 8, 3, 16 }, 1.5f, ui.pal.accent);
            if (loopB > loopA) g.FillRound({ b - 1.5f, cy - 8, 3, 16 }, 1.5f, ui.pal.accent);
        }
    }
    float adj[4] = { 1, 1, 1, 1 };   // brightness, contrast, saturation, gamma: for this session
    void ApplyAdjust() { engine.SetAdjust(adj[0], adj[1], adj[2], adj[3]); }
    void AdjustDialog() {
        DialogSpec d{ T("adj.title"), T("adj.body"), { { T("close"), BtnStyle::Primary, nullptr } } };
        d.width = 440; d.contentH = 4 * 44 + 44;
        d.content = [this](const RectF& r) {
            Ui& ui = shell.ui;
            static const char* names[] = { "adj.bright", "adj.contrast", "adj.sat", "adj.gamma" };
            static const float top[] = { 2, 2, 3, 2.5f }, low[] = { 0, 0, 0, 0.2f };
            for (int i = 0; i < 4; ++i) {
                float y = r.y + i * 44, v = adj[i];
                ui.g.Text(T(names[i]), { r.x, y, 120, 36 }, 13.5f, ui.pal.text);
                if (ui.Slider(MakeId(names[i]), { r.x + 124, y + 5, r.w - 180, 26 }, v, low[i], top[i], T(names[i]))) { adj[i] = std::abs(v - 1) < 0.04f ? 1.f : v; ApplyAdjust(); }
                ui.g.Text(std::to_wstring((int)std::lround(adj[i] * 100)) + L" %", { r.r() - 50, y, 50, 36 }, 12.5f, ui.pal.textDim, DWRITE_FONT_WEIGHT_NORMAL, Align::Right);
            }
            bool changed = adj[0] != 1 || adj[1] != 1 || adj[2] != 1 || adj[3] != 1;
            if (ui.Button(MakeId("adj-reset"), { r.x, r.y + 4 * 44 + 4, 150, 32 }, T("adj.reset"), BtnStyle::Secondary, changed)) { for (auto& a : adj) a = 1; ApplyAdjust(); }
        };
        shell.Dialog(d);
    }
    void ToggleMini() {
        if (shell.mini) { shell.SetMini(false); return; }
        if (view != View::Player || playerError) return;
        unsigned vw = 16, vh = 9;
        if (!engine.DisplaySize(vw, vh) || !vw || !vh) { vw = 16; vh = 9; }
        float W = vh > vw ? 260.f : 440.f, H = std::clamp(W * vh / vw, 150.f, 470.f);
        panel = inspect = false;
        shell.SetMini(true, W, H);
    }
    // In the mini window: play controls in the middle, the time along the bottom, and the way back.
    void DrawMini(const RectF& w, float c) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        const D2D1_COLOR_F fg = Rgba(0xFFFFFF);
        g.SetOpacity(c);
        g.FillRoundGradient({ 0, 0, w.w, w.h }, 0, Rgba(0x000000, 0.5f), Rgba(0x000000, 0.25f), false);
        shell.CaptionHole({ w.w - 44, 0, 44, kCap });
        ui.Label("title", StemOf(current), { 12, 0, w.w - 60, kCap }, 12.5f, fg, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        if (ui.IconButton(MakeId("m-exit"), { w.w - 40, 5, 34, 30 }, Glyph::OpenIn, fg, true, T("mini.exit") + L"  (T)", 14)) { g.SetOpacity(1); shell.SetMini(false); return; }
        float cx = w.w / 2, cy = w.h / 2 + 4;
        bool playing = engine.State() == PlayState::Playing || engine.State() == PlayState::Opening;
        if (ui.IconButton(MakeId("m-prev"), { cx - 76, cy - 18, 36, 36 }, Glyph::Rewind, fg, true, T("skip.back") + L"  (J)", 16)) Skip(-10);
        if (ui.RoundPrimary(MakeId("m-play"), cx, cy, 22, playing ? Glyph::Pause : Glyph::Play, T(playing ? "media.pause" : "media.play"), 17)) Toggle();
        if (ui.IconButton(MakeId("m-next"), { cx + 40, cy - 18, 36, 36 }, Glyph::Forward, fg, true, T("skip.forward") + L"  (L)", 16)) Skip(10);
        int64_t len = engine.LengthMs(), t = std::min(Time(), std::max<int64_t>(len, 0));
        float v = len > 0 ? (float)((double)t / len) : 0;
        RectF s{ 12, w.h - 30, w.w - 24, 22 };
        if (ui.Slider(MakeId("m-seek"), s, v, 0, 1, T("position"), nullptr, len > 0 ? 5000.f / len : 0.05f, 4) && len > 0) { seekHold = (int64_t)(v * len); seekHoldUntil = ui.time + 0.5; engine.SeekMs(seekHold); }
        if (ui.Hover({ 0, cy - 30, w.w, w.h - cy + 30 })) overChrome = true;
        g.SetOpacity(1);
    }

    std::vector<MenuItem> PictureMenu() {
        std::vector<MenuItem> v;
        MenuItem asp{ T("pic.aspect"), L"", Glyph::Aspect };
        for (int i = 0; i < 6; ++i) asp.sub.push_back({ i ? std::wstring(kAspects[i]) : T("pic.auto"), L"", 0, [this, i] { SetPicture(i, false); }, aspect == i && !fill });
        v.push_back(asp);
        v.push_back({ T("pic.fill"), L"Z", Glyph::Fit, [this] { SetPicture(aspect, !fill); }, fill });
        auto vt = TrackItems(Engine::Kind::Video);
        if (vt.size() > 2) { MenuItem m{ T("video.track"), L"", Glyph::Film }; m.sub = vt; v.push_back(m); }
        if (int n = engine.Chapters(); n > 1) {
            MenuItem m{ T("chapters"), L"", Glyph::Pin };
            int cur = engine.Chapter();
            for (int i = 0; i < n && i < 60; ++i) m.sub.push_back({ TF("chapter", { std::to_wstring(i + 1) }), L"", 0, [this, i] { engine.SetChapter(i); }, i == cur });
            v.push_back(m);
        }
        v.push_back({ T("snap"), L"C", Glyph::Picture, [this] { Snap(); } });
        v.push_back({ T(loopA < 0 ? "loop.start" : loopB < 0 ? "loop.end" : "loop.clear"), L"B", Glyph::RepeatOne, [this] { ABLoop(); }, loopB > loopA && loopA >= 0 });
        v.push_back({ T("adj.title"), L"", Glyph::Color, [this] { AdjustDialog(); } });
        v.push_back({ T(shell.mini ? "mini.exit" : "mini"), L"T", Glyph::Mini, [this] { ToggleMini(); }, shell.mini });
        v.push_back(MenuItem::Sep());
        v.push_back({ T("info"), L"I", Glyph::Info, [this] { ToggleInspector(); }, inspect });
        v.push_back({ T("location"), L"", Glyph::Folder, [this] { Files::ShowInExplorer(current); } });
        v.push_back({ T("settings"), L"", Glyph::Gear, [this] { OpenSettings(); } });
        return v;
    }
    void ContextMenu(float x, float y) {
        bool playing = engine.State() == PlayState::Playing;
        std::vector<MenuItem> v = { { T(playing ? "media.pause" : "media.play"), T("key.space"), playing ? Glyph::Pause : Glyph::Play, [this] { Toggle(); } },
            { T("media.next"), L"N", Glyph::Next, [this] { Next(true); }, false, queue.items.size() > 1 }, { T("media.prev"), L"P", Glyph::Prev, [this] { Prev(); } }, MenuItem::Sep() };
        MenuItem a{ T("audio"), L"", Glyph::Language }, s{ T("subs"), L"", Glyph::Subtitles }, r{ T("speed"), SpeedText(speed), Glyph::Speed };
        a.sub = AudioMenu(); s.sub = SubMenu(); r.sub = SpeedMenu();
        v.push_back(s); v.push_back(a); v.push_back(r);
        for (auto& i : PictureMenu()) v.push_back(i);
        v.push_back(MenuItem::Sep());
        v.push_back({ T("open.file"), L"Ctrl+O", Glyph::OpenFile, [this] { PickFiles(); } });
        v.push_back({ T(shell.fullscreen ? "fullscreen.exit" : "fullscreen"), L"F", Glyph::FullScreen, [] { shell.ToggleFullscreen(); } });
        shell.Menu(x, y, v, 230);
    }
    void OpenSettings() {
        settingsFrom = view;
        if (view == View::Player) { if (Playing()) engine.Pause(true); if (shell.fullscreen) shell.ToggleFullscreen(); ShowWindow(host, SW_HIDE); shell.SetVideoOverlay(false); }
        view = View::Settings;
        shell.needFrame = true;
    }

    // ---- Queue and information panels --------------------------------------

    void DrawPanel(const RectF& w, float p) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        RectF r{ w.w - 340 - 16 + 40 * (1 - p), kCap + 12, 340, w.h - kCap - 30 };
        g.SetOpacity(p);
        g.Glass(r, 18, Rgba(0x14100E, 0.45f), Rgba(0x1C1D20, 0.94f));
        g.StrokeRound(r, 18, Rgba(0xFFFFFF, 0.14f));
        if (ui.Hover(r)) overChrome = true;
        const D2D1_COLOR_F fg = Rgba(0xFFFFFF);
        ui.Label("q-t", T("queue"), { r.x + 18, r.y + 12, 180, 30 }, 16, fg, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        if (ui.IconButton(MakeId("q-add"), { r.r() - 112, r.y + 11, 32, 32 }, Glyph::Add, fg, true, T("queue.add"), 14)) { auto f = PickVideos(); if (!f.empty()) Open(f, true); }
        if (ui.IconButton(MakeId("q-more"), { r.r() - 78, r.y + 11, 32, 32 }, Glyph::More, fg, true, T("more"), 14))
            shell.Menu(r.r() - 260, r.y + 46, { { T("queue.save"), L"", Glyph::Save, [this] { SaveQueue(); }, false, !queue.items.empty() }, { T("queue.load"), L"", Glyph::OpenFile, [this] {
                auto f = Files::PickFiles({ { T("filter.playlists"), L"*.m3u8;*.m3u;*.pls" } }, false); if (!f.empty()) Open(f, false); } },
                { T("queue.clear"), L"", Glyph::Clear, [this] { auto it = queue.Current() ? std::vector<QueueItem>{ *queue.Current() } : std::vector<QueueItem>{}; queue.Set(it, 0); }, false, queue.items.size() > 1 } }, 220);
        if (ui.IconButton(MakeId("q-x"), { r.r() - 44, r.y + 11, 32, 32 }, Glyph::Cancel, fg, true, T("close"), 12)) panel = false;
        RectF v{ r.x + 8, r.y + 54, r.w - 16, r.h - 64 };
        const float rh = 54;
        float off = panelScroll.Begin(MakeId("q-s"), v);
        int a = std::max(0, (int)(off / rh)), b = std::min((int)queue.items.size(), (int)((off + v.h) / rh) + 1), remove = -1, play = -1;
        for (int i = a; i < b; ++i) {
            RectF q{ v.x, v.y + i * rh - off, v.w - 8, rh - 4 };
            float h = 0; bool ctx = false;
            const std::wstring& path = queue.items[i].src;
            bool cur = i == queue.current;
            if (ui.Area(MakeId("q", i), q, queue.items[i].Display(), &h, &ctx)) play = i;
            ui.acc.back().selected = cur;
            if (ui.Hover(q)) ui.wantHand = true;
            g.FillRound(q, 10, cur ? WithAlpha(ui.pal.accent, 0.24f) : Rgba(0xFFFFFF, 0.09f * h));
            RectF th{ q.x + 6, q.y + 6, 67, q.h - 12 };
            g.FillRound(th, 5, Rgba(0xFFFFFF, 0.08f));
            if (auto* t = thumbs.Get(g, path)) g.DrawBitmap(t, th, p, true, 5);
            if (cur) g.Icon(Glyph::Play, th, 14, fg);
            g.Text(queue.items[i].Display(), { th.r() + 10, q.y, q.r() - th.r() - 46, q.h }, 13, fg, cur ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
            if (h > 0.3f && !cur && ui.IconButton(MakeId("q-r", i), { q.r() - 34, q.y + 9, 30, 32 }, Glyph::Cancel, fg, true, T("remove"), 10)) { remove = i; play = -1; }
            if (ctx) shell.Menu(ui.mx, ui.my, { { T("media.play"), L"", Glyph::Play, [this, i] { queue.Jump(i); Start(queue.items[i].src); } }, { T("move.up"), L"", Glyph::Up, [this, i] { queue.Move(i, i - 1); }, false, i > 0 },
                { T("move.down"), L"", Glyph::Down, [this, i] { queue.Move(i, i + 1); }, false, i + 1 < (int)queue.items.size() }, { T("remove"), L"", Glyph::Delete, [this, i] { if (i != queue.current) queue.Remove(i); }, false, !cur } });
        }
        panelScroll.End(queue.items.size() * rh);
        if (remove >= 0) queue.Remove(remove);
        else if (play >= 0 && play != queue.current) { queue.Jump(play); Start(queue.items[play].src); }
        g.SetOpacity(1);
    }
    void SaveQueue() {
        std::wstring p = Files::PickSave({ T("filter.playlists"), L"*.m3u8" }, T("queue") + L".m3u8", L"m3u8");
        if (!p.empty()) shell.Toast(T(PlaylistFile::Write(p, queue.items) ? "queue.saved" : "save.failed"), Glyph::Save);
    }

    void ToggleInspector() { inspect = !inspect; panel = false; streams = engine.Streams(); shell.needFrame = true; }
    void DrawInspector(const RectF& w, float p) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        const D2D1_COLOR_F fg = Rgba(0xFFFFFF);
        std::vector<std::pair<std::wstring, std::wstring>> rows{ { T("info.file"), FileNameOf(current) }, { T("info.duration"), FormatTime(engine.LengthMs()) } };
        WIN32_FILE_ATTRIBUTE_DATA d{};
        if (GetFileAttributesExW(current.c_str(), GetFileExInfoStandard, &d)) rows.push_back({ T("info.size"), FormatBytes(((uint64_t)d.nFileSizeHigh << 32) | d.nFileSizeLow) });
        for (auto& s : streams) rows.push_back({ T(s.kind == 0 ? "info.video" : s.kind == 1 ? "audio" : "subs"), s.codec + (s.detail.empty() ? L"" : L"\n" + s.detail) + (s.language.empty() ? L"" : L"\n" + s.language) });
        std::wstring hw = engine.HwDecoder();
        rows.push_back({ T("info.decoder"), hw.empty() ? T("info.software") : TF("info.hardware", { hw }) });
        float W = 360, H = 60;
        std::vector<float> hs;
        for (auto& r : rows) { float h = 0; g.MeasureText(r.second, 13, DWRITE_FONT_WEIGHT_NORMAL, W - 140, &h); hs.push_back(h + 10); H += h + 10; }
        RectF r{ 18 - 30 * (1 - p), kCap + 14, W, std::min(H + 8, w.h - kCap - 140) };
        g.SetOpacity(p);
        g.Glass(r, 18, Rgba(0x14100E, 0.45f), Rgba(0x1C1D20, 0.94f));
        g.StrokeRound(r, 18, Rgba(0xFFFFFF, 0.14f));
        if (ui.Hover(r)) overChrome = true;
        ui.Label("i-t", T("info"), { r.x + 18, r.y + 12, 200, 28 }, 16, fg, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        if (ui.IconButton(MakeId("i-x"), { r.r() - 44, r.y + 10, 32, 32 }, Glyph::Cancel, fg, true, T("close"), 12)) inspect = false;
        float y = r.y + 52;
        g.PushClip(r);
        for (size_t i = 0; i < rows.size(); ++i) {
            g.Text(rows[i].first, { r.x + 18, y, 96, 20 }, 12.5f, Rgba(0xFFFFFF, 0.68f));
            g.Text(rows[i].second, { r.x + 118, y, W - 136, hs[i] }, 13, fg, DWRITE_FONT_WEIGHT_NORMAL, Align::Left, false, true);
            ui.AccText(MakeId("i", i), { r.x, y, W, hs[i] }, rows[i].first + L": " + rows[i].second);
            y += hs[i];
        }
        g.PopClip();
        g.SetOpacity(1);
    }

    // ---- Home --------------------------------------------------------------

    std::vector<Files::Filter> VideoFilter() { return { { T("filter.videos"), Files::SpecOf(VideoExts()) }, { T("filter.all"), L"*.*" } }; }
    std::vector<std::wstring> PickVideos() { return Files::PickFiles(VideoFilter()); }
    void PickFiles() { auto v = PickVideos(); if (!v.empty()) Open(v, false); }
    void AddFolder() { auto d = Files::PickFolder(T("folder.add")); if (!d.empty()) { lib.AddFolder(d); Go(Place::Folders); GoFolder(d); } }

    void Filter() {
        shown.clear(); level = {}; missing.clear(); roots = lib.folders;
        progress.clear();
        for (auto& h : lib.history) if (h.len > 0) progress[ToLower(h.path)] = Clamp01((float)h.pos / h.len);
        unseen = 0;
        for (auto& i : lib.items) if (Progress(i.path) < kSeen) ++unseen;
        std::vector<std::wstring> p;
        if (!search.empty()) {   // looks everywhere
            std::wstring q = ToLower(search);
            for (auto& i : lib.items) if (ToLower(i.name).find(q) != std::wstring::npos) shown.push_back(&i);
        } else if (place == Place::Folders) {   // a folder shows its subfolders and its own videos
            for (auto& i : lib.items) p.push_back(i.path);
            level = ListFolder(p, roots, at);
        } else if (place == Place::Coll) {
            auto* c = lib.colls.Find(coll);
            if (!c) { place = Place::Home; coll = 0; at.clear(); Filter(); return; }
            for (auto& i : lib.items) p.push_back(i.path);
            auto e = ListEntries(p, c->paths, at);
            level = std::move(e.level); roots = std::move(e.roots); missing = std::move(e.missing);
        } else for (auto& i : lib.items) if (place == Place::Home || (Progress(i.path) >= kSeen) == (place == Place::Seen)) shown.push_back(&i);
        for (size_t i : level.files) shown.push_back(&lib.items[i]);
        bool home = place == Place::Home && search.empty();
        int s = home ? 1 : Settings::GetInt(L"sort", 0);
        std::sort(shown.begin(), shown.end(), [s](auto* a, auto* b) {
            if (s == 1 && a->time != b->time) return a->time > b->time;
            if (s == 2 && a->meta.ms != b->meta.ms) return a->meta.ms > b->meta.ms;
            if (s == 3 && a->size != b->size) return a->size > b->size;
            return CompareNatural(a->name, b->name) < 0;
        });
        if (home && shown.size() > 24) shown.resize(24);
    }
    static constexpr float kSeen = 0.95f;
    float Progress(const std::wstring& path) const { auto i = progress.find(ToLower(path)); return i == progress.end() ? 0 : i->second; }

    std::wstring ScrollKey() const { return std::to_wstring((int)place) + L"|" + std::to_wstring(coll) + L"|" + at; }
    void GoFolder(const std::wstring& to) { Go(place, coll, to); }
    void Go(Place p, int id = 0, const std::wstring& to = L"") {
        scrolls[ScrollKey()] = homeScroll.target;
        search.clear(); place = p; coll = id; at = to; Filter(); shell.ui.AnimSet(MakeId("page"), 0);
        auto k = scrolls.find(ScrollKey());
        homeScroll.target = k == scrolls.end() ? 0 : k->second;
        shell.needFrame = true;
    }
    // While drawing, `shown` must not change: refreshed right after the frame.
    void Refilter() { Host::Post([this] { Filter(); shell.needFrame = true; }); }
    std::vector<QueueItem> VideosOf(const SubFolder& f) {
        std::vector<QueueItem> v;
        for (size_t i : f.files) v.push_back({ lib.items[i].path, L"" });
        std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return CompareNatural(a.src, b.src) < 0; });
        return v;
    }
    // Everything on screen: its folders first, then its own videos.
    void PlayAll() {
        std::vector<QueueItem> v;
        for (auto& f : level.subs) { auto x = VideosOf(f); v.insert(v.end(), x.begin(), x.end()); }
        for (auto* i : shown) v.push_back({ i->path, L"" });
        if (v.empty()) return;
        queue.Set(v, 0); Start(v[0].src);
    }
    MenuItem AddTo(const std::wstring& path) { return AddToCollectionMenu(lib.colls, { path }, [this](int) { Filter(); lib.Scan(); }); }
    MenuItem FavItem(const std::wstring& path) {
        bool fav = lib.colls.Has(Collections::kFav, path);
        return { T(fav ? "fav.remove" : "fav.add"), L"", fav ? Glyph::HeartFill : Glyph::Heart, [this, path, fav] { if (fav) lib.colls.Remove(Collections::kFav, { path }); else lib.colls.Add(Collections::kFav, { path }); Filter(); } };
    }

    void DrawSide(const RectF& r) {
        SideBar b(sideScroll, r);
        auto item = [&](const char* k, wchar_t icon, Place p, int id = 0, const std::wstring& n = L"") { if (b.Item((int)p, T(k), icon, search.empty() && place == p && coll == id, nullptr, n)) Go(p, id); };
        item("nav.home", Glyph::Home, Place::Home);
        item("nav.folders", Glyph::Folder, Place::Folders);
        item("fav.title", Glyph::Heart, Place::Coll, Collections::kFav);
        item("nav.unseen", Glyph::Eye, Place::Unseen, 0, unseen ? std::to_wstring(unseen) : L"");
        item("nav.seen", Glyph::Check, Place::Seen);
        CollectionItems(b, lib.colls, place == Place::Coll && search.empty() ? coll : 0, [this](int id) { Go(Place::Coll, id); }, [this] { Filter(); });
        b.Head("nav.app");
        if (b.Item(99, T("settings"), Glyph::Gear, false)) OpenSettings();
        b.End();
    }

    void DrawHome(const RectF& w) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        shell.forceDark = false; shell.captionAlpha = 1; shell.cursorHidden = false; shell.toastBottom = 24;
        float side = SideBar::Width(w);
        DrawSide({ 0, 0, side, w.h });
        if (view != View::Home) return;
        const float pageIn = ui.Appear(MakeId("page"), 9.f);
        // Caption: search and actions.
        float ax = w.w - 150 - 2 * 36, m = side + 28, inner = w.w - side - 56;
        shell.CaptionHole({ ax, 4, 2 * 36, 32 });
        if (ui.IconButton(MakeId("h-open"), { ax, 4, 34, 32 }, Glyph::OpenFile, ui.pal.text, true, T("open.file") + L"  (Ctrl+O)", 15)) PickFiles();
        if (ui.IconButton(MakeId("h-folder"), { ax + 36, 4, 34, 32 }, Glyph::Folder, ui.pal.text, true, T("folder.manage"), 15)) FolderMenu(ax - 140, 42);
        RectF sr{ m, 4, std::min(340.f, ax - m - 20), 32 };
        shell.CaptionHole(sr);
        std::wstring before = search;
        ui.TextBox(MakeId("search"), sr, search, T("search"), Glyph::Search);
        if (search != before) { Filter(); homeScroll.target = 0; }

        RectF v{ side, kCap, w.w - side, w.h - kCap }, mid{ side, kCap, w.w - side, w.h - kCap - 30 };
        bool inColl = place == Place::Coll && search.empty(), fav = coll == Collections::kFav;
        auto gone = [this] { Filter(); };
        auto filled = [this] { Filter(); lib.Scan(); };
        const Files::Filter vf{ T("filter.videos"), Files::SpecOf(VideoExts()) };
        if (lib.items.empty() && !inColl && lib.history.empty()) {
            if (lib.scanning) { ui.Spinner(v.x + v.w / 2, w.h / 2, 18, ui.pal.accentText); ui.KeepAnimating(); return; }
            bool has = !lib.folders.empty();
            int r = EmptyState(mid, Glyph::Film, T(has ? "home.none" : "home.empty"), T(has ? "home.none.d" : "home.empty.d"), T("open.file"), T("folder.add"));
            if (r == 1) PickFiles();
            if (r == 2) AddFolder();
            return;
        }
        if (inColl && lib.colls.Find(coll)->paths.empty()) {
            ui.Label("coll-t", fav ? T("fav.title") : lib.colls.Find(coll)->name, { m, kCap + 16, inner - 180, 34 }, 20, ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            CollectionTools(lib.colls, coll, w.w - 28, kCap + 16, vf, filled, gone);
            EmptyState(mid, fav ? Glyph::Heart : Glyph::Library, T(fav ? "fav.empty" : "coll.empty"), T(fav ? "fav.empty.d" : "coll.empty.d"));
            return;
        }

        float off = homeScroll.Begin(MakeId("home"), v), y = v.y - off + 16, y0 = y - 16;
        bool home = place == Place::Home && search.empty();
        std::vector<const HistoryItem*> cont;
        if (home) for (auto& h : lib.history) if (cont.size() < 12 && h.when && h.pos < h.len * kSeen) cont.push_back(&h);
        if (!cont.empty()) {
            ui.Label("cont", T("home.recent"), { m, y, inner - 90, 30 }, 20, ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            y += 42;
            float cw = 288, ch = 162, step = cw + 16, total = cont.size() * step - 16, maxX = std::max(0.f, total - inner);
            if (maxX > 0) {
                if (ui.IconButton(MakeId("c<"), { w.w - 28 - 76, y - 40, 34, 30 }, Glyph::ChevronLeft, ui.pal.text, contX > 1, T("scroll.left"), 12)) contX -= step * 2;
                if (ui.IconButton(MakeId("c>"), { w.w - 28 - 38, y - 40, 34, 30 }, Glyph::ChevronRight, ui.pal.text, contX < maxX - 1, T("scroll.right"), 12)) contX += step * 2;
            }
            contX = std::clamp(contX, 0.f, maxX);
            float cx = ui.Anim(MakeId("contx"), contX, 12.f);
            g.PushClip({ side, y - 4, w.w - side, ch + 56 });
            std::wstring open_;
            for (size_t i = 0; i < cont.size(); ++i) {
                RectF c{ m + i * step - cx, y, cw, ch };
                if (c.r() < side || c.x > w.w) continue;
                auto& h = *cont[i];
                float hv = 0; bool ctx = false;
                std::wstring name = StemOf(h.path);
                if (ui.Area(MakeId(h.path, 1), { c.x, c.y, c.w, c.h + 46 }, name + L", " + FormatTime(h.pos) + L" / " + FormatTime(h.len), &hv, &ctx)) open_ = h.path;
                DrawThumb(c, h.path, hv, L"", h.len);
                g.Text(name, { c.x + 2, c.b() + 8, c.w - 4, 20 }, 13.5f, ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
                g.Text(TF("left", { FormatTime(h.len - h.pos) }), { c.x + 2, c.b() + 28, c.w - 4, 18 }, 12.f, ui.pal.textFaint);
                if (ctx) shell.Menu(ui.mx, ui.my, { { T("media.play"), L"", Glyph::Play, [this, p = h.path] { PlayInFolder(p); } }, { T("play.start"), L"", Glyph::Refresh, [this, p = h.path] { PlayInFolder(p); Seek(0); } },
                    MenuItem::Sep(), FavItem(h.path), AddTo(h.path), { T("seen.mark"), L"", Glyph::Check, [this, p = h.path] { lib.MarkSeen(p); Filter(); } }, MenuItem::Sep(),
                    { T("location"), L"", Glyph::Folder, [p = h.path] { Files::ShowInExplorer(p); } }, { T("history.remove"), L"", Glyph::Delete, [this, p = h.path] { lib.Forget(p); Filter(); } } });
            }
            g.PopClip();
            if (!open_.empty()) { homeScroll.End(homeScroll.content); PlayInFolder(open_); return; }
            y += ch + 72;
        }

        if (!lib.items.empty() || inColl) {
            // Title, and below it how much there is and in what order.
            float tr = inColl ? CollectionTools(lib.colls, coll, w.w - 28, y - 2, vf, filled, gone) - 16 : w.w - 28;
            std::wstring to = at;
            bool path = false;
            if (!search.empty()) ui.Label("found", TF("search.title", { search }), { m, y, tr - m, 30 }, 20, ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            else if (place == Place::Folders) path = FolderPath(m, y, tr - m, 20, T("home.library"), roots, to);
            else if (inColl) path = FolderPath(m, y, tr - m, 20, fav ? T("fav.title") : lib.colls.Find(coll)->name, roots, to);
            else ui.Label("place", T(home ? "home.new" : place == Place::Seen ? "nav.seen" : "nav.unseen"), { m, y, tr - m, 30 }, 20, ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            if (path) { homeScroll.End(homeScroll.content); GoFolder(to); return; }
            y += 36;
            if (!home) {
                const char* sorts[] = { "sort.name", "sort.date", "sort.length", "sort.size" };
                int s = std::clamp(Settings::GetInt(L"sort", 0), 0, 3);
                std::wstring sl = T(sorts[s]), pl = T("play.everything");
                float bw = g.MeasureText(sl, 13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD) + 52, pw = g.MeasureText(pl, 13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD) + 52;
                RectF sb{ w.w - 28 - bw, y, bw, 32 }, pb{ sb.x - pw - 4, y, pw, 32 };
                if (ui.Button(MakeId("sort"), sb, sl, BtnStyle::Subtle, true, Glyph::Sort)) {
                    std::vector<MenuItem> mi;
                    for (int i = 0; i < 4; ++i) mi.push_back({ T(sorts[i]), L"", 0, [this, i] { Settings::SetInt(L"sort", i); Filter(); }, i == s });
                    shell.Menu(sb.x, sb.b() + 4, mi, 200);
                }
                if (ui.Button(MakeId("play-all"), pb, pl, BtnStyle::Subtle, !shown.empty() || !level.subs.empty(), Glyph::Play)) { homeScroll.End(homeScroll.content); PlayAll(); return; }
                std::wstring count = lib.scanning ? T("scanning") : lib.pending ? TF("reading", { std::to_wstring(lib.pending) }) :
                    (level.subs.empty() ? L"" : TN("folders", level.subs.size())) + (level.subs.empty() || shown.empty() ? L"" : L" · ") + (shown.empty() && !level.subs.empty() ? L"" : TN("videos", shown.size()));
                g.Text(count, { m, y, pb.x - m - 10, 32 }, 12.5f, ui.pal.textFaint);
                y += 42;
            } else y += 6;
            if (inColl && !lib.scanning) y = MissingNote(lib.colls, coll, missing, m, y, inner, [this] { Refilter(); });
            if (shown.empty() && level.subs.empty() && !lib.scanning && missing.empty()) {
                const char* none = !search.empty() ? "search.none" : place == Place::Unseen ? "unseen.none" : place == Place::Seen ? "seen.none" : "folder.none";
                g.Text(T(none), { m, y, inner, 40 }, 14, ui.pal.textDim, DWRITE_FONT_WEIGHT_NORMAL, Align::Left, true, true); y += 60;
            }
            float gap = 18;
            std::wstring dir; int menu = -1;
            y = FolderGrid(level.subs, m, y, inner, v, { 232, gap, 9 / 16.f, Glyph::Film }, [&](size_t i, bool* bad) { return thumbs.Get(g, lib.items[i].path, bad); }, [](size_t n) { return TN("videos", n); }, dir, menu);
            if (menu >= 0) {
                auto& f = level.subs[menu]; auto all = VideosOf(f); bool any = !all.empty();
                std::vector<MenuItem> mi{ { T("open"), L"", Glyph::Folder, [this, p = f.path] { GoFolder(p); } }, { T("folder.play"), L"", Glyph::Play, [this, all] { queue.Set(all, 0); Start(all[0].src); }, false, any },
                    { T("folder.queue"), L"", Glyph::Add, [this, all] { queue.Append(all); shell.Toast(TN("queue.added", all.size()), Glyph::Queue); }, false, any && !queue.items.empty() }, MenuItem::Sep(), AddTo(f.path) };
                if (inColl && at.empty()) mi.push_back({ T("coll.take"), L"", Glyph::Remove, [this, p = f.path] { lib.colls.Remove(coll, { p }); Filter(); } });
                mi.push_back({ T("location"), L"", Glyph::OpenIn, [p = f.path] { Files::ShowInExplorer(p); } });
                shell.Menu(ui.mx, ui.my, mi);
            }
            if (!dir.empty()) { homeScroll.End(y - y0 + 20); GoFolder(dir); return; }
            int cols = std::max(2, (int)((inner + gap) / (232 + gap)));
            float cw = (inner - gap * (cols - 1)) / cols, ch = cw * 9 / 16, rowH = ch + 62;
            int rows = ((int)shown.size() + cols - 1) / cols, first = std::max(0, (int)((v.y - y) / rowH)), last = std::min(rows, (int)((v.b() - y) / rowH) + 1), open_ = -1;
            const float base = g.Opacity(); struct Keep { Gfx& g; float o; ~Keep() { g.SetOpacity(o); } } keep{ g, base };
            for (int i = first * cols; i < std::min((int)shown.size(), last * cols); ++i) {
                const VideoItem& it = *shown[i];
                float e = Ui::Stagger(pageIn, i - first * cols); g.SetOpacity(base * e);
                RectF c{ m + (i % cols) * (cw + gap), y + (i / cols) * rowH + 18 * (1 - e), cw, ch };
                float hv = 0; bool ctx = false;
                std::wstring meta = it.meta.w ? Quality(it.meta.w, it.meta.h) + L" · " : L"";
                std::wstring ext = ExtOf(it.path); CharUpperBuffW(ext.data(), (DWORD)ext.size());
                meta += ext + L" · " + FormatBytes(it.size);
                if (!search.empty() || home) meta = FileNameOf(it.path.substr(0, it.path.find_last_of(L'\\'))) + L" · " + meta;
                if (ui.Area(MakeId(it.path, 2), { c.x, c.y, c.w, c.h + 46 }, it.name + L", " + meta + (it.meta.ms ? L", " + FormatTime(it.meta.ms) : L""), &hv, &ctx)) open_ = i;
                DrawThumb(c, it.path, hv, it.meta.ms > 0 ? FormatTime(it.meta.ms) : L"", it.meta.ms);
                if (HeartBadge(lib.colls, it.path, c, hv)) { open_ = -1; Refilter(); }
                g.Text(it.name, { c.x + 2, c.b() + 8, c.w - 4, 20 }, 13.5f, ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
                g.Text(meta, { c.x + 2, c.b() + 28, c.w - 4, 18 }, 12.f, ui.pal.textFaint);
                if (!ctx) continue;
                bool seen = Progress(it.path) >= kSeen;
                std::vector<MenuItem> mi{ { T("media.play"), L"", Glyph::Play, [this, p = it.path] { PlayInFolder(p); } }, { T("play.all"), L"", Glyph::Playlist, [this, i] { PlayShown(i); } },
                    { T("queue.add.this"), L"", Glyph::Add, [this, p = it.path] { queue.Append({ { p, L"" } }); shell.Toast(TN("queue.added", 1), Glyph::Queue); }, false, !queue.items.empty() }, MenuItem::Sep(),
                    FavItem(it.path), AddTo(it.path) };
                if (inColl && at.empty()) mi.push_back({ T("coll.take"), L"", Glyph::Remove, [this, p = it.path] { lib.colls.Remove(coll, { p }); Filter(); } });
                mi.push_back({ T(seen ? "seen.unmark" : "seen.mark"), L"", seen ? Glyph::Eye : Glyph::Check, [this, p = it.path, seen] { if (seen) lib.Forget(p); else lib.MarkSeen(p); Filter(); } });
                mi.insert(mi.end(), { MenuItem::Sep(), { T("info"), L"", Glyph::Info, [this, p = it.path] { Details(p); } }, { T("location"), L"", Glyph::Folder, [p = it.path] { Files::ShowInExplorer(p); } } });
                shell.Menu(ui.mx, ui.my, mi);
            }
            y += rows * rowH;
            // In a list, what plays next is the rest of the list; from a folder or the home page, the rest of the folder.
            if (open_ >= 0) { homeScroll.End(y - y0 + 20); if (place == Place::Folders || home) PlayInFolder(shown[open_]->path); else PlayShown(open_); return; }
        } else {
            y += 6;
            ui.Card({ m, y, inner, 76 }, 14);
            g.Text(T("home.addhint"), { m + 20, y, inner - 260, 76 }, 13.5f, ui.pal.textDim, DWRITE_FONT_WEIGHT_NORMAL, Align::Left, true, true);
            if (ui.Button(MakeId("addf"), { w.w - 28 - 210, y + 19, 190, 38 }, T("folder.add"), BtnStyle::Primary)) AddFolder();
            y += 90;
        }
        homeScroll.End(y - y0 + 20);
    }

    // Resting the pointer on a video shows a few moments of it, one after another.
    Workers hoverJobs{ 1 };
    std::wstring hoverPath; double hoverSince = 0; std::vector<ComPtr<ID2D1Bitmap>> hoverFrames; int hoverGen = 0; std::atomic<int> hoverToken{ 0 };
    ID2D1Bitmap* HoverFrame(const std::wstring& path, int64_t ms, float& fade, float& zoom, ID2D1Bitmap*& before) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        if (path != hoverPath || hoverGen != g.Generation()) {
            hoverJobs.Clear(); hoverFrames.clear(); hoverPath = path; hoverSince = ui.time; hoverGen = g.Generation();
            int tok = ++hoverToken;
            if (ms >= 8000) hoverJobs.Run([this, path, ms, tok] {
                for (double at : { 0.25, 0.45, 0.65, 0.85 }) {
                    Pixels p = VideoFrameAt(path, (int64_t)(ms * at), 360);
                    if (!p) return;
                    Host::Post([this, tok, p = std::move(p)] { if (tok == hoverToken) { hoverFrames.push_back(shell.gfx.CreateBitmapBGRA(p.w, p.h, p.px.data(), p.w * 4)); shell.needFrame = true; } });
                    if (tok != hoverToken) return;      // the pointer went to another video
                }
            });
        }
        ui.KeepAnimating();
        double t = ui.time - hoverSince - 0.6;
        if (t < 0 || hoverFrames.empty()) return nullptr;
        const double each = 1.2;
        int i = (int)(t / each) % (int)hoverFrames.size();
        double in = fmod(t, each);
        fade = (float)std::min(1.0, in / 0.35); zoom = 1.f + 0.04f * (float)(in / each);
        before = t >= each ? hoverFrames[(i + hoverFrames.size() - 1) % hoverFrames.size()].Get() : nullptr;
        return hoverFrames[i].Get();
    }
    void DrawThumb(const RectF& c, const std::wstring& path, float h, const std::wstring& badge, int64_t ms = 0) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        if (ui.Hover({ c.x, c.y, c.w, c.h + 46 })) ui.wantHand = true;
        RectF r = c.inset(-2 * h);
        if (h > 0.01f) g.SoftShadow(r, 12, WithAlpha(ui.pal.shadow, h), 14);
        g.FillRound(r, 12, ui.pal.surfaceHi);
        bool failed = false;
        ID2D1Bitmap* t = thumbs.Get(g, path, &failed);
        if (t) g.DrawBitmap(t, r, ui.Appear(MakeId(path, 9)), true, 12);
        else if (failed) g.Icon(Glyph::Film, r, 26, ui.pal.textFaint);
        bool moving = false;
        if (ms > 0 && ui.motion > 0 && ui.Hover({ c.x, c.y, c.w, c.h + 46 })) {
            float fade = 0, zoom = 1; ID2D1Bitmap* before = nullptr;
            if (ID2D1Bitmap* f = HoverFrame(path, ms, fade, zoom, before)) {
                moving = true;
                g.PushClip(r);
                if (before && fade < 1) g.DrawBitmap(before, r, 1.f, true, 12);
                RectF z{ r.x - r.w * (zoom - 1) / 2, r.y - r.h * (zoom - 1) / 2, r.w * zoom, r.h * zoom };
                g.DrawBitmap(f, z, fade, true, 12);
                g.PopClip();
            }
        }
        if (moving) h *= 0.35f;          // a lighter veil while it moves
        if (h > 0.01f) { float cx = r.x + r.w / 2, cy = r.y + r.h / 2; g.FillRound(r, 12, Rgba(0x000000, 0.25f * h)); g.FillEllipse(cx, cy, 22, 22, Rgba(0xFFFFFF, 0.95f * h)); g.Icon(Glyph::Play, { cx - 22, cy - 22, 45, 44 }, 17, Rgba(0x17181B, h)); }
        float f = Progress(path);
        if (f >= kSeen) { g.FillEllipse(c.x + 21, c.y + 21, 12, 12, Rgba(0x000000, 0.6f)); g.Icon(Glyph::Check, { c.x + 9, c.y + 9, 24, 24 }, 11, Rgba(0xFFFFFF)); }
        else if (f > 0.005f) { RectF pb{ c.x + 10, c.b() - 12, c.w - 20, 4 }; g.FillRound(pb, 2, Rgba(0xFFFFFF, 0.35f)); g.FillRound({ pb.x, pb.y, std::max(4.f, pb.w * f), 4 }, 2, ui.pal.accent); }
        if (!badge.empty()) {
            float bw = g.MeasureText(badge, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD) + 14;
            RectF b{ c.r() - bw - 8, c.b() - (f > 0.005f && f < kSeen ? 39 : 29), bw, 21 };
            g.FillRound(b, 6, Rgba(0x000000, 0.72f));
            g.Text(badge, b, 11.5f, Rgba(0xFFFFFF), DWRITE_FONT_WEIGHT_SEMI_BOLD, Align::Center);
        }
    }

    void PlayShown(int at) { std::vector<QueueItem> v; for (auto* i : shown) v.push_back({ i->path, L"" }); queue.Set(v, at); Start(v[at].src); }
    void Details(const std::wstring& path) {
        const VideoItem* i = lib.Find(path);
        if (!i) return;
        SYSTEMTIME u, s; FILETIME ft{ (DWORD)i->time, (DWORD)(i->time >> 32) };
        wchar_t d[64] = L"", t[32] = L"";
        FileTimeToSystemTime(&ft, &u); SystemTimeToTzSpecificLocalTime(nullptr, &u, &s);
        GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_LONGDATE, &s, nullptr, d, 64, nullptr); GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &s, nullptr, t, 32);
        std::wstring b = T("info.duration") + L": " + FormatTime(i->meta.ms) + L"\n" + T("info.resolution") + L": " + (i->meta.w ? std::to_wstring(i->meta.w) + L" × " + std::to_wstring(i->meta.h) : L"–") + L"\n" +
            T("info.format") + L": " + ExtOf(path) + L"\n" + T("info.size") + L": " + FormatBytes(i->size) + L"\n" + T("info.date") + L": " + d + L", " + t + L"\n" + T("info.location") + L": " + path.substr(0, path.find_last_of(L'\\'));
        shell.Dialog({ i->name, b, { { T("location"), BtnStyle::Secondary, [path] { Files::ShowInExplorer(path); } }, { T("close"), BtnStyle::Primary, nullptr } }, nullptr, 0, 480 });
    }
    void FolderMenu(float x, float y) {
        FoldersMenu(x, y, lib.folders, [this] { AddFolder(); }, [this] { lib.Scan(); }, [this](std::wstring f) { lib.RemoveFolder(f); shell.Toast(T("folder.removed"), Glyph::Info); });
    }

    // ---- Keyboard ----------------------------------------------------------

    bool Command(int c) override {
        if (view != View::Player) return false;
        switch (c) {
        case APPCOMMAND_MEDIA_PLAY_PAUSE: Toggle(); return true;
        case APPCOMMAND_MEDIA_PLAY: if (!Playing()) Toggle(); return true;
        case APPCOMMAND_MEDIA_PAUSE: if (Playing()) Toggle(); return true;
        case APPCOMMAND_MEDIA_STOP: GoHome(); return true;
        case APPCOMMAND_MEDIA_NEXTTRACK: Next(true); return true;
        case APPCOMMAND_MEDIA_PREVIOUSTRACK: Prev(); return true;
        }
        return false;
    }

    void LeaveSettings() {
        view = settingsFrom;
        if (view == View::Player) {
            if (Options() == started_) { Enter(); return; }
            // Subtitle look and decoding are fixed when the engine starts: reopen at the same point.
            int64_t at = engine.TimeMs();
            engine.Reconfigure(started_ = Options());
            engine.Open(current, at);
            sized = true; openedAt = shell.ui.time;
            Enter();
        }
    }
    EngineOptions started_;            // options of the file on screen

    std::vector<std::pair<std::wstring, const char*>> Shortcuts() override {
        return { { T("key.space"), "sc.play" }, { L"J  L", "sc.skip" }, { L"←  →", "sc.seek5" }, { L"↑  ↓", "sc.volume" }, { L"M", "sc.mute" }, { L"F", "sc.full" }, { L"N  P", "sc.nextprev" }, { L"A", "sc.audio" }, { L"S", "sc.subs" }, { L"G  H", "sc.subdelay" }, { L"+  −", "sc.speed" }, { L"E", "sc.frame" }, { L"C", "sc.snap" }, { L"Z", "sc.fill" }, { L"B", "sc.loop" }, { L"T", "sc.mini" }, { L"I", "sc.info" }, { L"Q", "sc.queue" }, { L"Esc", "sc.back" } };
    }
    void Key(UINT k, bool ctrl, bool shift, bool alt) override {
        if (alt) { if (k == VK_RETURN && view == View::Player) shell.ToggleFullscreen(); if (k == VK_LEFT && view == View::Home) Key(VK_BROWSER_BACK, false, false, false); return; }
        if (ctrl && k == 'O') { PickFiles(); return; }
        if (view == View::Settings) { if (k == VK_ESCAPE || k == VK_BROWSER_BACK) LeaveSettings(); return; }
        if (view == View::Home) {
            if (ctrl && k == 'F') shell.ui.FocusText(MakeId("search"), true);
            if (k == VK_F5) lib.Scan();
            if ((k == VK_ESCAPE || k == VK_BACK || k == VK_BROWSER_BACK) && !search.empty()) { search.clear(); Filter(); }
            else if (k == VK_BACK || k == VK_BROWSER_BACK) { if (!FolderTop(roots, at)) GoFolder(FolderUp(roots, at)); else if (place != Place::Home) Go(Place::Home); }
            return;
        }
        shell.lastMove = shell.ui.time;
        switch (k) {
        case VK_SPACE: case 'K': Toggle(); break;
        case VK_LEFT: Skip(ctrl ? -60 : -5); break;
        case VK_RIGHT: Skip(ctrl ? 60 : 5); break;
        case 'J': Skip(-10); break;
        case 'L': Skip(10); break;
        case VK_UP: SetVolume(volume + 5); break;
        case VK_DOWN: SetVolume(volume - 5); break;
        case VK_HOME: Seek(0); break;
        case 'M': Mute(); break;
        case 'F': case VK_F11: shell.ToggleFullscreen(); break;
        case 'N': case VK_NEXT: if (queue.items.size() > 1) Next(true); break;
        case 'P': case VK_PRIOR: Prev(); break;
        case 'S': Cycle(Engine::Kind::Subtitle); break;
        case 'A': Cycle(Engine::Kind::Audio); break;
        case 'G': Delay(Engine::Kind::Subtitle, -50); break;
        case 'H': Delay(Engine::Kind::Subtitle, 50); break;
        case 'E': engine.NextFrame(); break;
        case 'C': Snap(); break;
        case 'B': ABLoop(); break;
        case 'T': ToggleMini(); break;
        case 'Z': SetPicture(aspect, !fill); break;
        case 'I': ToggleInspector(); break;
        case 'Q': panel = !panel; inspect = false; break;
        case VK_OEM_PLUS: case VK_ADD: StepSpeed(1); break;
        case VK_OEM_MINUS: case VK_SUBTRACT: StepSpeed(-1); break;
        case VK_BACK: case VK_BROWSER_BACK: GoHome(); break;
        case VK_ESCAPE: if (panel || inspect) panel = inspect = false; else if (shell.fullscreen) shell.ToggleFullscreen(); else GoHome(); break;
        }
        shell.needFrame = true;
    }

    // ---- Preferences -------------------------------------------------------

    void DrawSettings(const RectF& w) {
        Ui& ui = shell.ui;
        shell.forceDark = false; shell.captionAlpha = 1; shell.cursorHidden = false; shell.toastBottom = 24;
        if (BackButton()) { LeaveSettings(); return; }
        ui.Label("st", T("settings"), { 56, 0, 300, kCap }, 13.5f, ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        RectF v{ 0, kCap, w.w, w.h - kCap };
        float W = std::min(720.f, w.w - 48), off = setScroll.Begin(MakeId("set"), v);
        Form f((w.w - W) / 2, W, v.y + 20 - off);
        float y0 = f.y;
        auto toggle = [&](const char* title, const char* desc, const wchar_t* key, bool def, wchar_t icon) {
            RectF c = f.Row(T(title), T(desc), 48, icon);
            bool b = Settings::GetBool(key, def);
            if (ui.Toggle(MakeId(title), c, b, T(title))) { Settings::SetBool(key, b); return true; }
            return false;
        };
        f.Title(T("set.playback"));
        f.Begin(5);
        toggle("set.resume", "set.resume.d", L"resume", true, Glyph::History);
        toggle("set.autoplay", "set.autoplay.d", L"autoplay", true, Glyph::Next);
        toggle("set.fit", "set.fit.d", L"fit.window", true, Glyph::Aspect);
        toggle("set.hw", "set.hw.d", L"hw", true, Glyph::Video);
        toggle("set.history", "set.history.d", L"history", true, Glyph::Clock);
        f.End();
        f.Title(T("subs"));
        f.Begin(3);
        RectF c = f.Row(T("set.subsize"), L"", 280, Glyph::Subtitles);
        int s = std::clamp(Settings::GetInt(L"sub.size", 1), 0, 2);
        if (ui.Segmented(MakeId("ss"), c, { T("size.small"), T("size.medium"), T("size.large") }, s)) Settings::SetInt(L"sub.size", s);
        c = f.Row(T("set.subcolor"), L"", 220, Glyph::Color);
        s = Settings::GetInt(L"sub.color", 0);
        if (ui.Segmented(MakeId("sc"), c, { T("color.white"), T("color.yellow") }, s)) Settings::SetInt(L"sub.color", s);
        toggle("set.subbox", "set.subbox.d", L"sub.box", false, Glyph::Library);
        f.End();
        f.Begin(1);
        c = f.Row(T("set.clearhistory"), TN("history.count", lib.history.size()), 120, Glyph::Clear);
        if (ui.Button(MakeId("ch"), c, T("delete"), BtnStyle::Secondary, !lib.history.empty()))
            shell.Confirm(T("set.clearhistory"), T("history.confirm"), T("delete"), true, [this] { lib.ClearHistory(); Filter(); });
        f.End();
        Updates::Form(f);
        AppearanceForm(f);
        AboutForm(f, { { L"libVLC", L"3.0.24", L"LGPL 2.1+" } });
        setScroll.End(f.y - y0 + 40);
    }
};
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    static Lummy app;
    return shell.Run(inst, show, &app);
}
