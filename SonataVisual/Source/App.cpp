// Sonata Visual: music library, queue and now-playing view.
#include "../../Shared/Updates/Updates.h"
#include "Library.h"
#include "Audio.h"
#include "Lyrics.h"
#include "../../Shared/DesignSystem/Widgets.h"
#include "../../Shared/WindowsIntegration/Media.h"
#include "../../Shared/CommonInfrastructure/Queue.h"
#include <set>
#include <map>

const AppInfo kApp{ L"SonataVisual", L"Sonata Visual", APP_VERSION, 0xE85C93, 0xC02A63, 1240, 800, 640, 480, false, APP_CHANNEL };

namespace {
enum class Page { Songs, Albums, Artists, Genres, Folders, Favs, Recent, Most, History, Home, Playlist, Album, Group, Settings };
struct Place { Page page = Page::Home; std::wstring arg; int64_t id = 0; int kind = 0; bool operator==(const Place&) const = default; };

struct EqPreset { const char* name; std::array<float, 10> db; };
const EqPreset kPresets[] = {
    { "eq.flat", {} }, { "eq.bass", { 6, 5, 4, 2, 0, 0, 0, 0, 0, 0 } }, { "eq.treble", { 0, 0, 0, 0, 0, 1, 2, 4, 5, 6 } }, { "eq.voice", { -3, -2, 0, 1, 3, 4, 3, 1, 0, -1 } },
    { "eq.rock", { 4, 3, 2, 0, -1, -1, 1, 2, 3, 4 } }, { "eq.electronic", { 5, 4, 1, 0, -2, 1, 0, 1, 3, 5 } }, { "eq.acoustic", { 3, 3, 2, 0, 1, 1, 2, 2, 2, 1 } }, { "eq.classical", { 3, 2, 1, 0, 0, 0, 0, 1, 2, 3 } }, { "eq.night", { -6, -4, -1, 0, 1, 1, 0, -1, -3, -4 } } };
const wchar_t* kBand[] = { L"31", L"62", L"125", L"250", L"500", L"1k", L"2k", L"4k", L"8k", L"16k" };

// Most representative vivid colour of a cover, or 0 for greyish ones.
uint32_t VividColor(const Pixels& p) {
    struct Bin { double w = 0, r = 0, g = 0, b = 0; } bins[24];
    size_t step = std::max<size_t>(1, p.px.size() / 4 / 6000);
    double all = 0;
    for (size_t i = 0; i + 3 < p.px.size(); i += step * 4) {
        double b = p.px[i] / 255., g = p.px[i + 1] / 255., r = p.px[i + 2] / 255., mx = std::max({ r, g, b }), mn = std::min({ r, g, b }), d = mx - mn;
        ++all;
        if (mx < 0.18 || d / (mx + 1e-9) < 0.22) continue;
        double h = mx == r ? fmod((g - b) / d + 6, 6) : mx == g ? (b - r) / d + 2 : (r - g) / d + 4, w = d * d;
        Bin& k = bins[std::min(23, (int)(h * 4))]; k.w += w; k.r += r * w; k.g += g * w; k.b += b * w;
    }
    Bin* best = std::max_element(bins, bins + 24, [](auto& a, auto& b) { return a.w < b.w; });
    if (best->w < all * 0.002) return 0;
    auto c = [&](double v) { return (uint32_t)std::clamp((int)(v / best->w * 255 + 0.5), 0, 255); };
    return c(best->r) << 16 | c(best->g) << 8 | c(best->b);
}

std::mutex gColorMx; std::map<std::wstring, uint32_t> gColor;
Pixels LoadArt(const std::wstring& path, UINT size) { Pixels p = CoverPixels(path, size); uint32_t c = p ? VividColor(p) : 0; std::lock_guard l(gColorMx); gColor[path] = c; return p; }

struct Sonata : AppBase {
    Player audio;
    Library lib;
    Thumbs covers{ &CoverPixels, 260, 400, 2 }, art{ &LoadArt, 900, 6, 1 };
    Workers jobs{ 1 };

    PlayQueue queue;
    struct Playing { uint64_t id = 0; Track* t = nullptr; int index = -1; bool counted = false; };
    Playing cur, nxt;
    uint64_t serial = 0;
    int64_t resumeMs = 0;                 // restored session: where to start when Play is pressed
    bool restored = false;
    int fails = 0;
    float volume = 80; bool muted = false;
    int64_t seekHold = -1; double seekUntil = 0; bool seekPending = false;
    std::shared_ptr<std::vector<uint8_t>> coverBytes;

    Place at; std::vector<Place> back;
    std::wstring dir; FolderLevel level;  // folder on screen in Page::Folders
    std::wstring search;
    ScrollArea scroll, sideScroll, queueScroll;
    bool nowOpen = false, queueOpen = false;
    std::set<Track*> sel; Track* anchor = nullptr;
    int sortBy = 0; bool sortDesc = false;
    std::vector<Track*> view; std::vector<int> albumView;
    std::vector<int> homePlayed, homeAdded, homeMost, homeOld;     // albums for the shelves of the home page
    bool dirty = true;
    std::array<float, 10> eq{}; bool eqOn = false;
    TagEdit edit;
    std::wstring artNow, artBefore; double artAt = 0;
    Lyrics lyrics; bool lyricsReady = false; float lyricsW = 0; std::vector<float> lyricH;   // heights at width lyricsW
    float lyricsScroll = 0; double lyricsHand = -10;      // the person scrolled: follow the song again a moment later
    std::vector<AudioDevice> devices;
    float bars[48]{};

    // ---- Life cycle --------------------------------------------------------

    bool Init() override {
        volume = (float)Settings::GetInt(L"volume", 80); muted = Settings::GetBool(L"muted", false);
        eqOn = Settings::GetBool(L"eq.on", false);
        { std::wstring s = Settings::Get(L"eq.bands"); size_t p = 0; for (auto& b : eq) { b = std::clamp((float)_wtof(s.c_str() + p), -12.f, 12.f); p = s.find(L';', p); if (p == std::wstring::npos) break; ++p; } }
        audio.onEvent = [this](AudioEvent e, uint64_t id) { Host::Post([=, this] { OnAudio(e, id); }); };
        audio.Init(Settings::Get(L"out.device"), Settings::GetBool(L"out.exclusive", false));
        ApplyVolume(); audio.SetEq(eqOn, eq); audio.SetCrossfade(Settings::GetFloat(L"crossfade", 0));
        lib.changed = [this] { dirty = true; shell.needFrame = true; };
        if (!lib.Load(AppDataDir() + L"\\library.db")) { MessageBoxW(shell.hwnd, T("db.failed").c_str(), kApp.name, MB_ICONERROR); return false; }
        at.page = (Page)std::clamp(Settings::GetInt(L"page", (int)Page::Home), 0, (int)Page::Home);
        MediaActions a;
        a.play = [this] { if (audio.State() != PlayState::Playing) Toggle(); };
        a.pause = [this] { if (audio.State() == PlayState::Playing) Toggle(); };
        a.stop = [this] { if (audio.State() == PlayState::Playing) Toggle(); };
        a.next = [this] { Next(true); }; a.prev = [this] { Prev(); };
        a.seek = [this](int64_t ms) { Seek(ms); };
        MediaKeys::Init(shell.hwnd, a);
        UpdateTray();
        // The queue of the last session, paused where it was.
        queue.repeat = (Repeat)std::clamp(Settings::GetInt(L"repeat", 0), 0, 2);
        auto items = PlaylistFile::Read(AppDataDir() + L"\\queue.m3u8");
        std::erase_if(items, [](auto& i) { return !FileExists(i.src); });
        if (!items.empty()) {
            queue.Set(items, Settings::GetInt(L"queue.at", 0));
            if (Settings::GetBool(L"shuffle", false)) queue.SetShuffle(true);
            cur = { 0, lib.Get(queue.items[queue.current].src), queue.current };
            resumeMs = Settings::GetInt(L"queue.ms", 0); restored = true;
            TrackChanged(true);   // its words and cover too, not only the picture
        } else if (Settings::GetBool(L"shuffle", false)) queue.SetShuffle(true);
        Updates::Start();
        return true;
    }
    void Shutdown() override {
        static bool done = false;
        if (done) return;
        done = true;
        SaveSession();
        MediaKeys::Shutdown(); Tray::Show(shell.hwnd, L"", false);
        audio.Shutdown(); jobs.Stop(); covers.Stop(); art.Stop(); lib.Shutdown();
    }
    void SaveSession() {
        PlaylistFile::Write(AppDataDir() + L"\\queue.m3u8", queue.items);
        Settings::SetInt(L"queue.at", std::max(0, queue.current)); Settings::SetInt(L"queue.ms", (int)Time());
    }
    bool CanClose() override {
        if (shell.quitting || !Settings::GetBool(L"tray", false)) return true;
        ShowWindow(shell.hwnd, SW_HIDE);
        return false;
    }
    bool NoNotices() override { return nowOpen; }
    bool Working() override { return nowOpen || audio.State() == PlayState::Playing; }
    void Suspend(bool sleeping) override { if (sleeping) { if (audio.State() == PlayState::Playing) Toggle(); SaveSession(); } }
    void DevicesChanged() override { devices.clear(); shell.needFrame = true; }
    void LanguageChanged() override { UpdateMedia(); UpdateTray(); }
    void UpdateTray() { Tray::Show(shell.hwnd, cur.t ? cur.t->Title() + L" · " + cur.t->Artist() : kApp.name, Settings::GetBool(L"tray", false) || Settings::GetBool(L"notify", false)); }
    bool Message(UINT m, WPARAM w, LPARAM l, LRESULT& r) override {
        if (m == WM_TIMER && w == kSleepTimer) { SleepTick(); r = 0; return true; }
        if (m == Tray::kMessage) {
            if (LOWORD(l) == WM_LBUTTONUP || LOWORD(l) == NIN_KEYSELECT) shell.ShowFromTray();
            if (LOWORD(l) == WM_CONTEXTMENU || LOWORD(l) == WM_RBUTTONUP) TrayMenu();
            r = 0; return true;
        }
        return MediaKeys::Message(m, w);
    }
    void TrayMenu() {
        HMENU h = CreatePopupMenu(); POINT p; GetCursorPos(&p);
        AppendMenuW(h, MF_STRING, 1, T(audio.State() == PlayState::Playing ? "media.pause" : "media.play").c_str());
        AppendMenuW(h, MF_STRING, 2, T("media.next").c_str()); AppendMenuW(h, MF_STRING, 3, T("media.prev").c_str());
        AppendMenuW(h, MF_SEPARATOR, 0, nullptr); AppendMenuW(h, MF_STRING, 4, T("tray.open").c_str()); AppendMenuW(h, MF_STRING, 5, T("tray.exit").c_str());
        SetForegroundWindow(shell.hwnd);
        int c = TrackPopupMenu(h, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, shell.hwnd, nullptr);
        DestroyMenu(h);
        if (c == 1) Toggle(); if (c == 2) Next(true); if (c == 3) Prev(); if (c == 4) shell.ShowFromTray();
        if (c == 5) shell.Quit();
    }

    // ---- Playback ----------------------------------------------------------

    float GainOf(const Track* t) const {
        int mode = Settings::GetInt(L"gain", 0);
        if (!mode || !t) return 1;
        bool album = mode == 2 && t->hasRgAlbum;
        if (!album && !t->hasRgTrack) return 1;
        float g = powf(10.f, (album ? t->rgAlbum : t->rgTrack) / 20), pk = album ? t->rgAlbumPeak : t->rgTrackPeak;
        return std::min(g, pk > 0 ? 1 / pk : 1.f);        // never louder than the file allows without distortion
    }
    PlayItem Item(Playing& p, int index) {
        p = { ++serial, lib.Get(queue.items[index].src), index };
        return { p.t->path, GainOf(p.t), p.id };
    }
    void Start(int index, int64_t ms = 0, bool paused = false) {
        if (index < 0 || index >= (int)queue.items.size()) return;
        queue.Jump(index);
        restored = false; seekHold = -1;
        audio.Play(Item(cur, index), ms, paused);
        PlanNext(); TrackChanged();
    }
    void PlanNext() {
        nxt = {};
        int i = restored || queue.items.empty() ? -1 : queue.Next(false);
        if (i < 0 && !restored && !queue.items.empty() && Settings::GetBool(L"autoplay", true) && AppendSimilar()) i = queue.Next(false);
        if (i >= 0) audio.SetNext(Item(nxt, i)); else if (!restored) audio.SetNext(std::nullopt);
    }
    void PlayList(const std::vector<Track*>& v, int start, bool shuffle = false) {
        std::vector<QueueItem> q; for (Track* t : v) q.push_back({ t->path, t->Title() });
        if (q.empty()) return;
        if (shuffle) { start = rand() % (int)q.size(); if (!queue.Shuffle()) { queue.SetShuffle(true); Settings::SetBool(L"shuffle", true); } }
        queue.Set(q, start);
        fails = 0;
        Start(queue.current);
    }
    // At the end of the queue the music goes on with songs like the last ones: same artist, genre and years, not heard lately.
    bool AppendSimilar() {
        std::set<std::wstring> inQueue; for (auto& q : queue.items) inQueue.insert(q.src);
        std::vector<Track*> seeds; for (int k = (int)queue.items.size() - 1; k >= 0 && seeds.size() < 5; --k) if (Track* t = lib.Get(queue.items[k].src)) seeds.push_back(t);
        int64_t now = time(nullptr);
        std::vector<std::pair<float, Track*>> c;
        for (Track* t : lib.all) {
            if (inQueue.count(t->path)) continue;
            float s = 0;
            for (Track* d : seeds) {
                if (!t->Artist().empty() && t->Artist() == d->Artist()) s += 3; else if (!t->AlbumArtist().empty() && t->AlbumArtist() == d->AlbumArtist()) s += 2;
                if (!t->genre.empty() && _wcsicmp(t->genre.c_str(), d->genre.c_str()) == 0) s += 2;
                if (t->year && d->year && abs(t->year - d->year) <= 5) s += 1;
            }
            if (s <= 0) continue;
            if (t->fav) s += 1.5f;
            if (t->lastPlay && now - t->lastPlay < 3 * 3600) s -= 6;
            c.push_back({ s + (float)(rand() % 100) / 40.f, t });       // a little chance, so it is not always the same
        }
        std::sort(c.begin(), c.end(), [](auto& a, auto& b) { return a.first > b.first; });
        std::map<std::wstring, int> perAlbum; std::vector<QueueItem> add;
        for (auto& [s, t] : c) { if (add.size() >= 10) break; if (++perAlbum[t->album] > 3) continue; add.push_back({ t->path, t->Title() }); }
        if (add.empty()) return false;
        queue.Append(add);
        shell.Toast(T("autoplay.added"), Glyph::Sparkle);
        return true;
    }

    // Sleep timer: the music fades out during the last seconds and stops.
    double sleepAt = 0; bool sleepEnd = false; float sleepFade = 1;   // sleepAt: GetTickCount64 in seconds
    static constexpr UINT_PTR kSleepTimer = 0x5150;
    void SetSleep(int minutes, bool endOfSong) {
        sleepAt = minutes ? GetTickCount64() / 1000.0 + minutes * 60 : 0; sleepEnd = endOfSong; sleepFade = 1; ApplyVolume();
        if (sleepAt || sleepEnd) SetTimer(shell.hwnd, kSleepTimer, 250, nullptr); else KillTimer(shell.hwnd, kSleepTimer);
        shell.Toast(sleepEnd ? T("sleep.song") : minutes ? TF("sleep.set", { std::to_wstring(minutes) }) : T("sleep.off"), Glyph::Clock);
    }
    void SleepTick() {
        double left = sleepEnd ? (Len() - Time()) / 1000.0 : sleepAt - GetTickCount64() / 1000.0;
        if (audio.State() != PlayState::Playing && !sleepEnd) { if (left <= 0) SetSleep(0, false); return; }
        float f = (float)std::clamp(left / 10.0, 0.0, 1.0);    // the last ten seconds
        if (f != sleepFade) { sleepFade = f; ApplyVolume(); }
        if (left <= 0.3 && audio.State() == PlayState::Playing) {
            audio.Pause(true); sleepAt = 0; sleepEnd = false; sleepFade = 1; ApplyVolume(); KillTimer(shell.hwnd, kSleepTimer);
            shell.Toast(T("sleep.done"), Glyph::Moon); shell.needFrame = true;
        }
    }
    std::vector<MenuItem> SleepMenu() {
        bool on = sleepAt > 0 || sleepEnd;
        std::vector<MenuItem> m{ { T("sleep.none"), L"", 0, [this] { SetSleep(0, false); }, !on } };
        for (int x : { 15, 30, 45, 60, 90 }) m.push_back({ TF("sleep.min", { std::to_wstring(x) }), L"", 0, [this, x] { SetSleep(x, false); } });
        m.push_back({ T("sleep.end"), L"", 0, [this] { SetSleep(0, true); }, sleepEnd });
        return m;
    }
    std::wstring SleepLeft() {
        if (sleepEnd) return T("sleep.end.short");
        int s = (int)std::max(0.0, sleepAt - GetTickCount64() / 1000.0);
        return std::to_wstring(s / 60) + L":" + (s % 60 < 10 ? L"0" : L"") + std::to_wstring(s % 60);
    }
    void Toggle() {
        if (queue.items.empty()) { if (!view.empty()) PlayList(view, 0); return; }
        if (restored) { Start(std::max(0, queue.current), resumeMs); return; }
        if (audio.State() == PlayState::Stopped) { Start(std::max(0, queue.current)); return; }
        audio.Pause(audio.State() == PlayState::Playing);
    }
    void Next(bool user) { int i = queue.Next(user); if (i >= 0) Start(i); }
    void Prev() { if (Time() > 4000) { Seek(0); return; } int i = queue.Prev(); if (i >= 0) Start(i); }
    int64_t Len() { int64_t l = restored ? 0 : audio.LenMs(); return l > 0 ? l : cur.t ? cur.t->ms : 0; }
    int64_t Time() { return restored ? resumeMs : seekHold >= 0 && shell.ui.time < seekUntil ? seekHold : audio.PosMs(); }
    void Seek(int64_t ms) {
        if (!cur.t) return;
        ms = std::clamp<int64_t>(ms, 0, std::max<int64_t>(0, Len() - 200));
        if (restored) resumeMs = ms;
        else { audio.Seek(ms); seekHold = ms; seekUntil = shell.ui.time + 0.35; }
        UpdateMedia(); shell.needFrame = true;
    }
    void ApplyVolume() { audio.SetVolume(muted ? 0 : volume / 100 * sleepFade * sleepFade); }
    void SetVolume(float v, bool osd = true) { volume = std::clamp(v, 0.f, 100.f); if (v > 0) muted = false; ApplyVolume(); Settings::SetInt(L"volume", (int)volume); Settings::SetBool(L"muted", muted); if (osd) shell.Osd(std::to_wstring((int)volume) + L" %", VolumeGlyph(), volume / 100); }
    void Mute() { muted = !muted; ApplyVolume(); Settings::SetBool(L"muted", muted); shell.needFrame = true; }
    wchar_t VolumeGlyph() const { return muted ? Glyph::Mute : volume < 1 ? Glyph::Volume0 : volume < 34 ? Glyph::Volume1 : volume < 67 ? Glyph::Volume2 : Glyph::Volume3; }
    void Shuffle() { queue.SetShuffle(!queue.Shuffle()); Settings::SetBool(L"shuffle", queue.Shuffle()); PlanNext(); shell.Osd(T(queue.Shuffle() ? "shuffle.on" : "shuffle.off"), Glyph::Shuffle); }
    void CycleRepeat() {
        queue.repeat = (Repeat)(((int)queue.repeat + 1) % 3); Settings::SetInt(L"repeat", (int)queue.repeat); PlanNext();
        shell.Osd(T(queue.repeat == Repeat::Off ? "repeat.off" : queue.repeat == Repeat::All ? "repeat.all" : "repeat.one"), queue.repeat == Repeat::One ? Glyph::RepeatOne : Glyph::RepeatAll);
    }

    void OnAudio(AudioEvent e, uint64_t id) {
        if (e == AudioEvent::Track) {
            fails = 0;
            if (id == nxt.id && nxt.t) { cur = nxt; if (cur.index < (int)queue.items.size()) queue.Jump(cur.index); PlanNext(); TrackChanged(); }
        }
        if (e == AudioEvent::Ended && id == cur.id) { int i = queue.Next(false); if (i >= 0) Start(i); }
        if (e == AudioEvent::Failed) {
            Track* t = id == cur.id ? cur.t : id == nxt.id ? nxt.t : nullptr;
            if (!t) return;
            shell.Toast(TF("track.failed", { t->Title() }), Glyph::Warning);
            // Skip damaged files, but never spin through a whole broken queue.
            int bad = id == cur.id ? cur.index : nxt.index;
            if (++fails < std::min<int>(20, (int)queue.items.size()) && bad >= 0) {
                if (id == cur.id) { int i = queue.Next(true); if (i >= 0 && i != bad) Start(i); }
                else { int keep = queue.current; queue.Jump(bad); int i = queue.Next(true); queue.Jump(keep); nxt = {}; if (i >= 0 && i != bad) audio.SetNext(Item(nxt, i)); }
            }
        }
        if (e == AudioEvent::Device) devices.clear();
        UpdateMedia();
        shell.needFrame = true;
    }
    void TrackChanged(bool quiet = false) {   // quiet: a song put back from last time, not one that just started
        if (!cur.t) return;
        shell.SetTitle(cur.t->Title() + (cur.t->Artist().empty() ? L"" : L" · " + cur.t->Artist()));
        ArtChanged();
        coverBytes.reset(); lyrics = {}; lyricsReady = false; lyricH.clear(); lyricsHand = -10;
        jobs.Clear();
        bool tell = !quiet && Settings::GetBool(L"notify", false) && GetForegroundWindow() != shell.hwnd;
        jobs.Run([this, path = cur.t->path, id = cur.id, tell, title = cur.t->Title(), text = cur.t->Artist()] {
            auto d = std::make_shared<std::vector<uint8_t>>(CoverData(path));
            auto ly = std::make_shared<Lyrics>(LoadLyrics(path));
            HBITMAP bmp = nullptr;
            if (tell && !d->empty()) if (Pixels p = DecodeImageMemory(d->data(), d->size(), 256)) bmp = CreateBitmap((int)p.w, (int)p.h, 1, 32, p.px.data());
            Host::Post([=, this] { if (id != cur.id) { if (bmp) DeleteObject(bmp); return; } lyrics = std::move(*ly); lyricsReady = true; lyricH.clear(); coverBytes = d->empty() ? nullptr : d; UpdateMedia(); if (tell) Tray::Notify(title, text, bmp); });
        });
        UpdateMedia(); UpdateTray();
        shell.needFrame = true;
    }
    void ArtChanged() { if (cur.t && cur.t->path != artNow) { artBefore = artNow; artNow = cur.t->path; artAt = shell.ui.time; } }
    void UpdateMedia() {
        MediaState s;
        s.any = cur.t != nullptr; s.playing = audio.State() == PlayState::Playing;
        if (cur.t) { s.title = cur.t->Title(); s.artist = cur.t->Artist(); s.album = cur.t->album; }
        s.canNext = queue.items.size() > 1; s.canPrev = cur.t != nullptr;
        s.posMs = Time(); s.lenMs = Len(); s.cover = coverBytes;
        MediaKeys::Update(s);
    }

    Assoc::Types FileTypes() override {
        std::vector<std::wstring> e = AudioExts(); e.insert(e.end(), { L"m3u", L"m3u8", L"pls" });
        return { T("assoc.kind"), T("assoc.desc"), e, { { L"enqueue", T("assoc.enqueue"), L"--enqueue" } }, L"audio", { { L"play", T("assoc.folder"), L"" } } };
    }
    void Open(const std::vector<std::wstring>& v, bool enqueue) override {
        std::vector<Track*> t;
        std::vector<std::wstring> dirs;
        for (auto& p : v) {
            if (IsDirectory(p)) {
                dirs.push_back(p);
                std::vector<FoundFile> f; std::atomic<bool> no{ false }; FindFilesIn(p, IsAudioExt, f, no);
                std::sort(f.begin(), f.end(), [](auto& a, auto& b) { return CompareNatural(a.path, b.path) < 0; });
                for (auto& x : f) t.push_back(lib.Get(x.path));
            } else if (PlaylistFile::IsPlaylist(p)) { for (auto& i : PlaylistFile::Read(p)) if (IsAudioExt(ExtOf(i.src)) && FileExists(i.src)) t.push_back(lib.Get(i.src)); }
            else if (IsAudioExt(ExtOf(p)) && FileExists(p)) t.push_back(lib.Get(p));
        }
        if (t.empty()) { shell.Toast(T("open.none"), Glyph::Music); return; }
        if (enqueue && !queue.items.empty()) AddToQueue(t); else PlayList(t, 0);
        if (dirs.size() == 1 && v.size() == 1 && !InFolders(lib.folders, dirs[0])) shell.Toast(TF("folder.offer", { FileNameOf(dirs[0]) }), Glyph::Folder, T("add"), [this, d = dirs[0]] { lib.AddFolder(d); }, 8);
    }
    void AddToQueue(const std::vector<Track*>& v, bool next = false) {
        if (next) for (auto i = v.rbegin(); i != v.rend(); ++i) queue.InsertNext({ (*i)->path, (*i)->Title() });
        else { std::vector<QueueItem> q; for (Track* t : v) q.push_back({ t->path, t->Title() }); queue.Append(q); }
        if (!cur.t) { cur = { 0, v[0], 0 }; restored = true; resumeMs = 0; TrackChanged(true); }
        PlanNext();
        shell.Toast(TN("queue.added", v.size()), Glyph::Queue);
    }

    // ---- Navigation --------------------------------------------------------

    void Go(const Place& p) {
        nowOpen = false;
        if (p == at && search.empty()) return;
        back.push_back(at); if (back.size() > 40) back.erase(back.begin());
        at = p; search.clear();
        Entered();
        if (p.page <= Page::Home) Settings::SetInt(L"page", (int)p.page);
    }
    void Back() {
        if (nowOpen) { nowOpen = false; shell.needFrame = true; return; }
        if (!search.empty()) { search.clear(); Entered(); return; }
        if (back.empty()) return;
        at = back.back(); back.pop_back(); Entered();
    }
    void Entered() { scroll.target = 0; sel.clear(); anchor = nullptr; sortBy = 0; sortDesc = false; dirty = true; shell.ui.AnimSet(MakeId("page"), 0); shell.needFrame = true; }

    void Rebuild() {
        dirty = false;
        view.clear(); albumView.clear();
        if (!search.empty()) {
            // Every word must appear somewhere in title, artist, album or genre.
            std::vector<std::wstring> w; std::wstring q = ToLower(search); size_t p = 0;
            while (p < q.size()) { size_t e = std::min(q.find(L' ', p), q.size()); if (e > p) w.push_back(q.substr(p, e - p)); p = e + 1; }
            auto hit = [&](const std::wstring& k) { for (auto& x : w) if (k.find(x) == std::wstring::npos) return false; return true; };
            for (Track* t : lib.all) if (hit(t->key)) view.push_back(t);
            for (size_t i = 0; i < lib.albums.size(); ++i) if (hit(ToLower(lib.albums[i].name + L"\n" + lib.albums[i].artist))) albumView.push_back((int)i);
        } else switch (at.page) {
        case Page::Songs: view = lib.all; break;
        case Page::Favs: view = lib.Favourites(); break;
        case Page::Recent: view = lib.Recent(); break;
        case Page::Most: view = lib.MostPlayed(); break;
        case Page::History: view = lib.History(); break;
        case Page::Playlist: if (auto* p = lib.PlaylistById(at.id)) for (auto& s : p->paths) view.push_back(lib.Get(s)); break;
        case Page::Album: for (auto& a : lib.albums) if (a.key == at.arg) view = a.tracks; break;
        case Page::Group: for (auto& g : at.kind == 0 ? lib.artists : lib.genres) if (g.name == at.arg) view = g.tracks; break;
        case Page::Folders: {
            std::vector<std::wstring> p;
            for (Track* t : lib.all) p.push_back(t->path);
            dir = at.arg; level = ListFolder(p, lib.folders, dir);
            for (size_t i : level.files) view.push_back(lib.all[i]);
            break;
        }
        case Page::Albums: for (size_t i = 0; i < lib.albums.size(); ++i) albumView.push_back((int)i); break;
        case Page::Home: {
            std::map<const Track*, int> of; std::vector<int> plays(lib.albums.size());
            for (size_t i = 0; i < lib.albums.size(); ++i) for (Track* t : lib.albums[i].tracks) { of[t] = (int)i; plays[i] += t->plays; }
            homePlayed.clear(); homeAdded.clear(); homeMost.clear(); homeOld.clear();
            std::set<int> seen;
            for (Track* t : lib.History()) if (auto it = of.find(t); it != of.end() && seen.insert(it->second).second) homePlayed.push_back(it->second);
            for (size_t i = 0; i < lib.albums.size(); ++i) { homeAdded.push_back((int)i); if (plays[i] > 0) homeMost.push_back((int)i); }
            std::stable_sort(homeAdded.begin(), homeAdded.end(), [&](int a, int b) { return lib.albums[a].added > lib.albums[b].added; });
            std::stable_sort(homeMost.begin(), homeMost.end(), [&](int a, int b) { return plays[a] > plays[b]; });
            // Albums not heard for a month or never, in a new order each time the page opens.
            int64_t month = time(nullptr) - 30 * 86400;
            for (size_t i = 0; i < lib.albums.size(); ++i) { int64_t last = 0; for (Track* t : lib.albums[i].tracks) last = std::max(last, t->lastPlay); if (last < month && !seen.count((int)i)) homeOld.push_back((int)i); }
            for (size_t i = homeOld.size(); i > 1; --i) std::swap(homeOld[i - 1], homeOld[rand() % i]);
            view = lib.all;          // what the play button and the space bar play from here
            break;
        }
        default: break;
        }
        if (at.page == Page::Group && search.empty()) for (size_t i = 0; i < lib.albums.size(); ++i) { auto& a = lib.albums[i]; for (Track* t : a.tracks) if ((at.kind == 0 ? t->AlbumArtist() : t->genre) == at.arg) { albumView.push_back((int)i); break; } }
        if (sortBy) std::stable_sort(view.begin(), view.end(), [this](Track* a, Track* b) {
            if (sortDesc) std::swap(a, b);
            switch (sortBy) {
            case 1: return CompareNatural(a->Title(), b->Title()) < 0;
            case 2: return CompareNatural(a->Artist(), b->Artist()) < 0;
            case 3: return CompareNatural(a->album, b->album) < 0;
            case 4: return a->year < b->year;
            default: return a->ms < b->ms;
            }
        });
        int as = Settings::GetInt(L"sort.albums", 0);
        if (as) std::stable_sort(albumView.begin(), albumView.end(), [&](int x, int y) { auto &a = lib.albums[x], &b = lib.albums[y]; return as == 1 ? CompareNatural(a.artist, b.artist) < 0 : as == 2 ? a.year > b.year : a.added > b.added; });
        std::erase_if(sel, [this](Track* t) { return std::find(view.begin(), view.end(), t) == view.end(); });
    }

    // ---- Frame -------------------------------------------------------------

    float side = 224;
    bool DarkCaption() override { return nowOpen; }

    void Draw(const RectF& w) override {
        Ui& ui = shell.ui;
        shell.toastBottom = cur.t ? 124.f : 24.f;
        Accent();
        if (dirty) Rebuild();
        if (shell.mini) { DrawMini(w); if (audio.State() == PlayState::Playing) shell.WakeIn(0.25); return; }
        float n = ui.Anim(MakeId("now"), nowOpen ? 1.f : 0.f, 13.f);
        shell.forceDark = n > 0.5f;
        if (n < 0.995f) {
            if (n > 0.01f) ui.BlockRect({ 0, 0, w.w, w.h });
            side = SideBar::Width(w);
            DrawSide({ 0, 0, side, w.h });
            DrawPage({ side, kCap, w.w - side, w.h - kCap });
            DrawTop(w);
            if (cur.t) DrawBar(w);
        }
        if (n > 0.01f) DrawNow(w, n);
        float q = ui.Anim(MakeId("queue"), queueOpen ? 1.f : 0.f, 14.f);
        if (q > 0.01f) DrawQueue(w, q);
        if (audio.State() == PlayState::Playing) {
            if (!cur.counted && cur.t && Len() > 0 && Time() > std::min<int64_t>(30000, std::max<int64_t>(1000, Len() / 2))) { cur.counted = true; lib.Played(cur.t); }
            if (nowOpen && Settings::GetBool(L"visual", true) && ui.motion > 0) ui.KeepAnimating(); else shell.WakeIn(0.25);
        }
    }
    void Accent() {
        Ui& ui = shell.ui;
        uint32_t want = 0;
        if (cur.t && Settings::GetBool(L"cover.color", true)) { std::lock_guard l(gColorMx); auto i = gColor.find(cur.t->path); if (i != gColor.end()) want = i->second; }
        shell.accentOverride = 0;
        uint32_t base = shell.AccentRgb(), t = want ? want : base, c = 0;
        for (int i = 0; i < 3; ++i) c |= (uint32_t)std::clamp((int)std::lround(ui.Anim(MakeId("ac", i), (float)((t >> (i * 8)) & 255), 5.f)), 0, 255) << (i * 8);
        if (cur.t) art.Get(shell.gfx, cur.t->path);
        if (c != base) shell.accentOverride = c;
    }

    std::wstring CoverKey(const Track* t) { auto* a = lib.AlbumOf(t); return a ? a->tracks[0]->path : t->path; }
    void Cover(const RectF& r, const std::wstring& path, float rad, float op = 1) {
        Ui& ui = shell.ui; bool fail = false;
        shell.gfx.FillRound(r, rad, WithAlpha(LerpColor(ui.pal.surfaceHi, ui.pal.accent, 0.18f), op));
        ID2D1Bitmap* b = covers.Get(shell.gfx, path, &fail);
        if (b) shell.gfx.DrawBitmap(b, r, op, true, rad);
        else if (fail) shell.gfx.Icon(Glyph::Music, r, std::min(r.w * 0.34f, 54.f), WithAlpha(ui.pal.textFaint, op));
    }

    void DrawTop(const RectF& w) {
        Ui& ui = shell.ui;
        RectF b{ side + 10, 4, 34, 32 };
        shell.CaptionHole(b);
        if (ui.IconButton(MakeId("back"), b, Glyph::Back, ui.pal.text, !back.empty() || !search.empty(), T("back"), 14)) Back();
        float sw = std::min(380.f, w.w - side - 54 - 200);
        RectF s{ side + 52, 4, sw, 32 };
        shell.CaptionHole(s);
        std::wstring before = search;
        ui.TextBox(MakeId("search"), s, search, T("search"), Glyph::Search);
        if (search != before) { dirty = true; scroll.target = 0; sel.clear(); }
    }

    void DrawSide(const RectF& r) {
        Ui& ui = shell.ui;
        SideBar b(sideScroll, r);
        auto item = [&](const std::wstring& label, wchar_t icon, const Place& p, bool* ctx = nullptr) {
            bool on = (at == p || (p.page == Page::Folders && at.page == p.page)) && search.empty();
            if (b.Item((uint64_t)p.page * 100 + p.id, label, icon, on, ctx)) Go(p);
        };
        item(T("nav.home"), Glyph::Home, { Page::Home }); item(T("nav.albums"), Glyph::Album, { Page::Albums }); item(T("nav.songs"), Glyph::Music, { Page::Songs }); item(T("nav.artists"), Glyph::Person, { Page::Artists });
        item(T("nav.genres"), Glyph::Tag, { Page::Genres }); item(T("nav.folders"), Glyph::Folder, { Page::Folders });
        b.Head("nav.smart");
        item(T("nav.favs"), Glyph::Heart, { Page::Favs }); item(T("nav.recent"), Glyph::Clock, { Page::Recent }); item(T("nav.most"), Glyph::Up, { Page::Most }); item(T("nav.history"), Glyph::History, { Page::History });
        if (b.Head("nav.playlists", "playlist.new")) NewPlaylist({});
        for (auto p : lib.playlists) { bool ctx = false; item(p.name, Glyph::Playlist, { Page::Playlist, L"", p.id }, &ctx); if (ctx) shell.Menu(ui.mx, ui.my, PlaylistMenu(p.id), 200); }
        if (lib.playlists.empty()) b.Note(T("playlist.none"));
        b.Head("nav.app");
        item(T("settings"), Glyph::Gear, { Page::Settings });
        b.End(cur.t ? 116.f : 12.f);
    }

    std::wstring Total(const std::vector<Track*>& v) { int64_t ms = 0; for (Track* t : v) ms += t->ms; return TN("songs", v.size()) + (ms ? L" · " + FormatTime(ms) : L""); }

    void DrawPage(const RectF& r) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        float in = ui.Appear(MakeId("page"), 11.f);
        g.SetOpacity(0.25f + 0.75f * in);
        RectF v = r;
        float m = 28, off = scroll.Begin(MakeId("main"), v), y0 = v.y - off, y = y0 + 14 + 14 * (1 - in), W = r.w - 2 * m;
        float x = r.x + m, pad = cur.t ? 124.f : 24.f;
        auto title = [&](const std::wstring& t, const std::wstring& sub = L"") {
            ui.Label("pt", t, { x, y, W - 200, 38 }, 26, ui.pal.text, DWRITE_FONT_WEIGHT_BOLD);
            if (!sub.empty()) g.Text(sub, { x, y + 38, W, 20 }, 12.5f, ui.pal.textFaint);
            y += sub.empty() ? 52 : 70;
        };
        bool empty = lib.all.empty();
        if (at.page == Page::Settings && search.empty()) { y = DrawSettings(x, y, W); }
        else if (empty && at.page != Page::Playlist && at.page != Page::Favs && at.page != Page::History && at.page != Page::Most) {
            if (lib.scanning) { ui.Spinner(r.x + r.w / 2, r.y + r.h / 2 - 40, 18, ui.pal.accentText); g.Text(T("scanning"), { r.x, r.y + r.h / 2 - 10, r.w, 30 }, 14, ui.pal.textDim, DWRITE_FONT_WEIGHT_NORMAL, Align::Center); ui.KeepAnimating(); }
            else {
                bool has = !lib.folders.empty();
                int k = EmptyState({ r.x, r.y, r.w, r.h - pad }, Glyph::Music, T(has ? "home.none" : "home.empty"), T(has ? "home.none.d" : "home.empty.d"), T("folder.add"), T("open.files"));
                if (k == 1) AddFolder(); if (k == 2) PickFiles();
            }
        } else if (!search.empty()) {
            title(TF("search.title", { search }), TN("songs", view.size()));
            if (view.empty() && albumView.empty()) g.Text(T("search.none"), { x, y, W, 30 }, 14, ui.pal.textDim);
            if (!albumView.empty()) { int cols = std::max(2, (int)((W + 18) / 186)); auto a = albumView; if ((int)a.size() > cols) a.resize(cols); y = AlbumGrid(a, x, y, W, v) + 10; }
            if (!view.empty()) y = TrackTable(view, x, y, W, v, false);
        } else switch (at.page) {
        case Page::Albums: {
            title(T("nav.albums"), lib.scanning && lib.scanTotal ? TF("scan.progress", { std::to_wstring(lib.scanDone), std::to_wstring(lib.scanTotal) }) : TN("albums", lib.albums.size()));
            const char* s[] = { "sort.name", "sort.artist", "sort.year", "sort.added" }; int k = std::clamp(Settings::GetInt(L"sort.albums", 0), 0, 3);
            std::wstring sl = T(s[k]); float bw = g.MeasureText(sl, 13, DWRITE_FONT_WEIGHT_SEMI_BOLD) + 58; RectF b{ x + W - bw, y - 64, bw, 34 };
            if (ui.Button(MakeId("as"), b, sl, BtnStyle::Subtle, true, Glyph::Sort)) { std::vector<MenuItem> mi; for (int i = 0; i < 4; ++i) mi.push_back({ T(s[i]), L"", 0, [this, i] { Settings::SetInt(L"sort.albums", i); dirty = true; }, i == k }); shell.Menu(b.x, b.b() + 4, mi, 180); }
            if (lib.albums.empty()) g.Text(T("albums.none"), { x, y, W, 40 }, 14, ui.pal.textDim);
            y = AlbumGrid(albumView, x, y, W, v); break;
        }
        case Page::Home: y = DrawHome(x, y, W, v); break;
        case Page::Songs: Header(T("nav.songs"), Total(view), x, y, W, L"", 0); y = TrackTable(view, x, y, W, v, false); break;
        case Page::Favs: Simple("nav.favs", "favs.none", Glyph::HeartFill, x, y, W, v); break;
        case Page::Recent: Simple("nav.recent", "home.none.d", Glyph::Clock, x, y, W, v); break;
        case Page::Most: Simple("nav.most", "most.none", Glyph::Up, x, y, W, v); break;
        case Page::History: Simple("nav.history", "history.none", Glyph::History, x, y, W, v); break;
        case Page::Artists: title(T("nav.artists"), TN("artists", lib.artists.size())); y = GroupGrid(lib.artists, 0, x, y, W, v); break;
        case Page::Genres: title(T("nav.genres"), TN("genres", lib.genres.size())); y = GroupGrid(lib.genres, 1, x, y, W, v); break;
        case Page::Folders: y = DrawFolder(x, y, W, v); break;
        case Page::Album: {
            const Album* a = nullptr; for (auto& q : lib.albums) if (q.key == at.arg) a = &q;
            if (!a) { g.Text(T("gone"), { x, y, W, 30 }, 14, ui.pal.textDim); break; }
            Header(a->name, (a->artist == L"\x1" ? T("various") : a->artist) + (a->year ? L" · " + std::to_wstring(a->year) : L"") + L" · " + Total(view), x, y, W, a->tracks[0]->path, 0);
            y = TrackTable(view, x, y, W, v, true); break;
        }
        case Page::Group:
            Header(at.arg, Total(view), x, y, W, view.empty() ? L"" : CoverKey(view[0]), at.kind == 0 ? Glyph::Person : Glyph::Tag);
            if (!albumView.empty()) y = AlbumGrid(albumView, x, y, W, v) + 6;
            y = TrackTable(view, x, y, W, v, false); break;
        case Page::Playlist: {
            auto* p = lib.PlaylistById(at.id);
            if (!p) { g.Text(T("gone"), { x, y, W, 30 }, 14, ui.pal.textDim); break; }
            Header(p->name, Total(view), x, y, W, view.empty() ? L"" : CoverKey(view[0]), Glyph::Playlist);
            if (view.empty()) g.Text(T("playlist.empty"), { x, y, W, 40 }, 14, ui.pal.textDim, DWRITE_FONT_WEIGHT_NORMAL, Align::Left, false, true);
            else y = TrackTable(view, x, y, W, v, false);
            break;
        }
        default: break;
        }
        g.SetOpacity(1);
        scroll.End(y - y0 + pad);
    }
    void Simple(const char* title, const char* none, wchar_t icon, float x, float& y, float W, const RectF& v) {
        Header(T(title), Total(view), x, y, W, L"", icon);
        if (view.empty()) shell.gfx.Text(T(none), { x, y, W, 40 }, 14, shell.ui.pal.textDim); else y = TrackTable(view, x, y, W, v, false);
    }

    void Header(const std::wstring& t, const std::wstring& sub, float x, float& y, float W, const std::wstring& cover, wchar_t icon) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        float cs = cover.empty() ? 0.f : 164.f, tx = x + (cs ? cs + 24 : 0);
        if (cs) { g.SoftShadow({ x, y, cs, cs }, 14, ui.pal.shadow, 18); Cover({ x, y, cs, cs }, cover, 14); }
        float ty = y + (cs ? 34.f : 0.f);
        ui.Label("ht", t, { tx, ty, W - (tx - x), 40 }, cs ? 30.f : 26.f, ui.pal.text, DWRITE_FONT_WEIGHT_BOLD);
        g.Text(sub, { tx, ty + 42, W - (tx - x), 20 }, 13, ui.pal.textDim);
        float bx = tx, by = ty + 74;
        bool any = !view.empty();
        auto btn = [&](const char* id, const std::wstring& l, BtnStyle s, wchar_t ic) { float bw = g.MeasureText(l, 13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD) + 56; bool k = ui.Button(MakeId(id), { bx, by, bw, 36 }, l, s, any, ic); bx += bw + 10; return k; };
        if (btn("h-play", T("media.play"), BtnStyle::Primary, Glyph::Play)) PlayList(view, 0);
        if (btn("h-shuf", T("shuffle"), BtnStyle::Secondary, Glyph::Shuffle)) PlayList(view, 0, true);
        if (at.page == Page::Playlist) {
            any = true;   // also in an empty one
            float x0 = bx;
            if (btn("h-add", T("coll.fill"), BtnStyle::Secondary, Glyph::Add)) { auto m = PlaylistMenu(at.id); m.resize(2); shell.Menu(x0, by + 40, m, 220); }
            any = !view.empty();
        }
        if (at.page == Page::Playlist && ui.IconButton(MakeId("h-more"), { bx, by, 36, 36 }, Glyph::More, ui.pal.text, true, T("more"))) shell.Menu(bx, by + 40, PlaylistMenu(at.id), 200);
        if (at.page == Page::History && any && btn("h-clr", T("history.clear"), BtnStyle::Subtle, Glyph::Clear)) shell.Confirm(T("history.clear"), T("history.confirm"), T("delete"), true, [this] { lib.ClearHistory(); });
        (void)icon;
        y += cs ? cs + 28 : 134.f;
    }

    // Home: a greeting and shelves of albums, so the first thing seen is the person's own music.
    float DrawHome(float x, float y, float W, const RectF& clip) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        SYSTEMTIME st; GetLocalTime(&st);
        const char* hello = st.wHour < 6 ? "home.night" : st.wHour < 13 ? "home.morning" : st.wHour < 21 ? "home.afternoon" : "home.night";
        ui.Label("home-h", T(hello), { x, y, W - 200, 40 }, 30, ui.pal.text, DWRITE_FONT_WEIGHT_BOLD);
        g.Text(TN("songs", lib.all.size()) + L" · " + TN("albums", lib.albums.size()), { x, y + 40, W, 20 }, 12.5f, ui.pal.textFaint);
        if (ui.Button(MakeId("home-mix"), { x + W - 170, y + 4, 170, 36 }, T("home.mix"), BtnStyle::Primary, !lib.all.empty(), Glyph::Shuffle)) PlayList(lib.all, 0, true);
        y += 84;
        int cols = std::max(2, (int)((W + 18) / 186));
        auto shelf = [&](const char* name, std::vector<int> v) {
            if (v.empty()) return;
            if ((int)v.size() > cols) v.resize(cols);
            ui.Label(name, T(name), { x, y, W, 28 }, 19, ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD); y += 38;
            y = AlbumGrid(v, x, y, W, clip) + 18;
        };
        shelf("home.played", homePlayed);
        shelf("home.added", homeAdded);
        shelf("home.most", homeMost);
        if (lib.artists.size() > 1) {
            // Artists with the most songs first: the ones the library is really about.
            std::vector<Group> a = lib.artists; std::stable_sort(a.begin(), a.end(), [](auto& p, auto& q) { return p.tracks.size() > q.tracks.size(); });
            if ((int)a.size() > cols) a.resize(cols);
            ui.Label("home.artists", T("home.artists"), { x, y, W, 28 }, 19, ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD); y += 38;
            y = GroupGrid(a, 0, x, y, W, clip) + 18;
        }
        shelf("home.rediscover", homeOld);
        return y;
    }
    float AlbumGrid(const std::vector<int>& v, float x, float y, float W, const RectF& clip) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        float gap = 18; int cols = std::max(2, (int)((W + gap) / (168 + gap))); float cw = (W - gap * (cols - 1)) / cols, rh = cw + 60;
        int rows = ((int)v.size() + cols - 1) / cols, a = std::max(0, (int)((clip.y - y) / rh)), b = std::min(rows, (int)((clip.b() - y) / rh) + 1);
        const float base = g.Opacity(); struct Keep { Gfx& g; float o; ~Keep() { g.SetOpacity(o); } } keep{ g, base };
        for (int i = a * cols; i < std::min((int)v.size(), b * cols); ++i) {
            const Album& al = lib.albums[v[i]];
            float e = Ui::Stagger(ui.Peek(MakeId("page")), i - a * cols); g.SetOpacity(base * e);
            RectF c{ x + (i % cols) * (cw + gap), y + (i / cols) * rh + 18 * (1 - e), cw, cw };
            float h = 0; bool ctx = false;
            std::wstring who = al.artist == L"\x1" ? T("various") : al.artist;
            RectF pb{ c.r() - 54, c.b() - 54, 44, 44 };
            bool play = false;
            if (ui.Area(MakeId(al.key, 3), { c.x, c.y, c.w, c.h + 46 }, al.name + L", " + who, &h, &ctx)) { if (pb.contains(ui.mx, ui.my) && ui.released) play = true; else { Go({ Page::Album, al.key }); return y + rows * rh; } }
            if (ui.Hover({ c.x, c.y, c.w, c.h + 46 })) ui.wantHand = true;
            RectF q = c.inset(-2 * h);
            if (h > 0.01f) g.SoftShadow(q, 12, WithAlpha(ui.pal.shadow, h), 16);
            Cover(q, al.tracks[0]->path, 12);
            if (h > 0.01f) { g.FillEllipse(pb.x + 22, pb.y + 22, 22 * (0.8f + 0.2f * h), 22 * (0.8f + 0.2f * h), WithAlpha(ui.pal.accent, h)); g.Icon(Glyph::Play, { pb.x + 1, pb.y, 44, 44 }, 17, WithAlpha(ui.pal.onAccent, h)); }
            g.Text(al.name, { c.x + 2, c.b() + 8, c.w - 4, 20 }, 13.5f, ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            g.Text(who, { c.x + 2, c.b() + 28, c.w - 4, 18 }, 12.5f, ui.pal.textFaint);
            if (play) PlayList(al.tracks, 0);
            if (ctx) { auto tr = al.tracks; shell.Menu(ui.mx, ui.my, { { T("media.play"), L"", Glyph::Play, [this, tr] { PlayList(tr, 0); } }, { T("play.next"), L"", Glyph::Next, [this, tr] { AddToQueue(tr, true); } }, { T("queue.add"), L"", Glyph::Queue, [this, tr] { AddToQueue(tr); } }, PlaylistSub(tr) }, 220); }
        }
        return y + rows * rh;
    }
    float GroupGrid(const std::vector<Group>& v, int kind, float x, float y, float W, const RectF& clip) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        float gap = 18; int cols = std::max(2, (int)((W + gap) / (150 + gap))); float cw = (W - gap * (cols - 1)) / cols, rh = cw + 58;
        int rows = ((int)v.size() + cols - 1) / cols, a = std::max(0, (int)((clip.y - y) / rh)), b = std::min(rows, (int)((clip.b() - y) / rh) + 1);
        const float base = g.Opacity(); struct Keep { Gfx& g; float o; ~Keep() { g.SetOpacity(o); } } keep{ g, base };
        for (int i = a * cols; i < std::min((int)v.size(), b * cols); ++i) {
            const Group& q = v[i];
            float e = Ui::Stagger(ui.Peek(MakeId("page")), i - a * cols); g.SetOpacity(base * e);
            RectF c{ x + (i % cols) * (cw + gap), y + (i / cols) * rh + 18 * (1 - e), cw, cw };
            float h = 0;
            if (ui.Area(MakeId(q.name, 4 + kind), { c.x, c.y, c.w, c.h + 44 }, q.name, &h)) { Go({ Page::Group, q.name, 0, kind }); return y + rows * rh; }
            if (ui.Hover({ c.x, c.y, c.w, c.h + 44 })) ui.wantHand = true;
            Cover(c.inset(4 - 3 * h), CoverKey(q.tracks[0]), kind == 0 ? cw / 2 : 16);
            g.Text(q.name, { c.x, c.b() + 4, c.w, 20 }, 13.5f, ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD, Align::Center);
            g.Text(TN("songs", q.tracks.size()), { c.x, c.b() + 24, c.w, 18 }, 12, ui.pal.textFaint, DWRITE_FONT_WEIGHT_NORMAL, Align::Center);
        }
        return y + rows * rh;
    }
    // One folder as it is on disk: its subfolders, then its own songs.
    std::vector<Track*> TracksOf(const std::vector<size_t>& files) {
        std::vector<Track*> v;
        for (size_t i : files) v.push_back(lib.all[i]);
        auto dirOf = [](Track* t) { return t->path.substr(0, t->path.find_last_of(L'\\')); };
        std::stable_sort(v.begin(), v.end(), [&](Track* a, Track* b) { return CompareNatural(dirOf(a), dirOf(b)) < 0; });   // inside a folder, album order
        return v;
    }
    float DrawFolder(float x, float y, float W, const RectF& clip) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        std::wstring to = dir;
        if (FolderPath(x, y, W, 26, T("nav.folders"), lib.folders, to, false)) { Go({ Page::Folders, to }); return y; }
        std::vector<size_t> below = level.files;
        for (auto& s : level.subs) below.insert(below.end(), s.files.begin(), s.files.end());
        std::wstring n = level.subs.empty() ? L"" : TN("folders", level.subs.size()) + L" · ";
        g.Text(n + TN("songs", below.size()), { x, y + 42, W, 20 }, 13, ui.pal.textDim);
        float bx = x, by = y + 74;
        auto btn = [&](const char* id, const std::wstring& l, BtnStyle s, wchar_t ic) { float bw = g.MeasureText(l, 13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD) + 56; bool k = ui.Button(MakeId(id), { bx, by, bw, 36 }, l, s, !below.empty(), ic); bx += bw + 10; return k; };
        if (btn("h-play", T("media.play"), BtnStyle::Primary, Glyph::Play)) PlayList(TracksOf(below), 0);
        if (btn("h-shuf", T("shuffle"), BtnStyle::Secondary, Glyph::Shuffle)) PlayList(TracksOf(below), 0, true);
        y += 134;
        if (below.empty()) { g.Text(T(lib.scanning ? "scanning" : "folder.none"), { x, y, W, 30 }, 14, ui.pal.textDim); return y + 40; }
        std::wstring open; int menu = -1;
        y = FolderGrid(level.subs, x, y, W, clip, { 168, 18, 1, Glyph::Music }, [&](size_t i, bool* bad) { return covers.Get(g, CoverKey(lib.all[i]), bad); }, [](size_t k) { return TN("songs", k); }, open, menu);
        if (menu >= 0) {
            auto tr = TracksOf(level.subs[menu].files); bool any = !tr.empty();
            shell.Menu(ui.mx, ui.my, { { T("open"), L"", Glyph::Folder, [this, p = level.subs[menu].path] { Go({ Page::Folders, p }); } }, { T("media.play"), L"", Glyph::Play, [this, tr] { PlayList(tr, 0); }, false, any },
                { T("play.next"), L"", Glyph::Next, [this, tr] { AddToQueue(tr, true); }, false, any }, { T("queue.add"), L"", Glyph::Queue, [this, tr] { AddToQueue(tr); }, false, any }, PlaylistSub(tr), MenuItem::Sep(),
                { T("location"), L"", Glyph::OpenIn, [p = level.subs[menu].path] { Files::ShowInExplorer(p); } } }, 220);
        }
        if (!open.empty()) { Go({ Page::Folders, open }); return y; }
        return view.empty() ? y : TrackTable(view, x, y, W, clip, false);
    }

    // Three little bars that dance while the song plays; a pause sign when it is paused.
    void PlayingMark(const RectF& r, D2D1_COLOR_F c) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        if (audio.State() != PlayState::Playing) { g.Icon(Glyph::Pause, r, 13, c); return; }
        float cx = r.x + r.w / 2, base = r.y + r.h / 2 + 7;
        for (int i = 0; i < 3; ++i) {
            float h = ui.motion ? 4 + 10 * (0.5f + 0.5f * std::sin((float)ui.time * (5.3f + 1.7f * i) + i * 1.9f)) : 6.f + 3 * i;
            g.FillRound({ cx - 7 + i * 5.f, base - h, 3.5f, h }, 1.5f, c);
        }
        if (ui.motion) ui.KeepAnimating();
    }
    float TrackTable(const std::vector<Track*>& v, float x, float y, float W, const RectF& clip, bool album) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        const float rh = album ? 46.f : 54.f;
        bool wide = W > 620, showYear = W > 820 && !album;
        float dur = 64, heart = 40, yr = showYear ? 60.f : 0, alb = wide && !album ? W * 0.27f : 0, lead = album ? 46.f : 58.f, tw = W - lead - dur - heart - yr - alb - 12;
        auto col = [&](const char* k, int s, float cx, float cw, Align al = Align::Left) {
            RectF q{ cx, y, cw, 28 }; float h = 0;
            if (at.page != Page::Playlist && !album) { if (ui.Area(MakeId(k), q, TF("sort.by", { T(k) }), &h)) { if (sortBy == s) { if (sortDesc) { sortBy = 0; sortDesc = false; } else sortDesc = true; } else { sortBy = s; sortDesc = false; } dirty = true; } if (ui.Hover(q)) ui.wantHand = true; }
            g.Text(T(k) + (sortBy == s ? (sortDesc ? L"  ↓" : L"  ↑") : L""), q, 12, LerpColor(ui.pal.textFaint, ui.pal.text, std::max(h, sortBy == s ? 1.f : 0.f)), DWRITE_FONT_WEIGHT_SEMI_BOLD, al);
        };
        col("col.title", 1, x + lead + 4, 76); if (!album) col("col.artist", 2, x + lead + std::max(80.f, g.MeasureText(T("col.title"), 12) + 40), 100);
        if (alb) col("col.album", 3, x + lead + tw + 6, alb - 12);
        if (yr) col("col.year", 4, x + lead + tw + alb, yr);
        col("col.time", 5, x + W - dur - 8, dur, Align::Right);
        y += 32;
        g.FillRect({ x, y - 3, W, 1 }, ui.pal.stroke);
        int a = std::max(0, (int)((clip.y - y) / rh)), b = std::min((int)v.size(), (int)((clip.b() - y) / rh) + 1), play = -1;
        for (int i = a; i < b; ++i) {
            Track* t = v[i];
            RectF q{ x, y + i * rh, W, rh - 2 };
            float h = 0; bool ctx = false, dbl = false, isCur = cur.t == t, s = sel.count(t) > 0;
            RectF hr{ x + W - dur - heart - 4, q.y, heart, q.h }, lr{ x, q.y, lead, q.h };
            bool overHeart = ui.Hover(hr), overLead = ui.Hover(lr);
            // The heart is its own button; the row takes the rest.
            bool clicked = ui.Area(MakeId(t->path, 10 + i), q, t->Title() + L", " + t->Artist() + L", " + FormatTime(t->ms), &h, &ctx, &dbl);
            ui.acc.back().selected = s;
            if (clicked && overHeart && ui.released) lib.SetFav(t, !t->fav);
            else if (clicked && (!ui.released || overLead)) play = i;          // Enter, or a click on the cover
            else if (clicked) {
                if (ui.shift && anchor) { auto p = std::find(v.begin(), v.end(), anchor) - v.begin(); if (!ui.ctrl) sel.clear(); for (int k = std::min((int)p, i); k <= std::max((int)p, i) && k < (int)v.size(); ++k) sel.insert(v[k]); }
                else if (ui.ctrl) { if (!sel.erase(t)) sel.insert(t); anchor = t; }
                else { sel = { t }; anchor = t; }
                shell.needFrame = true;
            }
            if (dbl && !overHeart) play = i;
            if (ctx) { if (!s) { sel = { t }; anchor = t; } std::vector<Track*> pick; for (Track* k : v) if (sel.count(k)) pick.push_back(k); shell.Menu(ui.mx, ui.my, TrackMenu(pick, i), 230); }
            g.FillRound(q, 8, s ? WithAlpha(ui.pal.accent, 0.20f) : WithAlpha(ui.pal.text, 0.055f * h));
            const auto main = isCur ? ui.pal.accentText : ui.pal.text;
            if (album) { if (h < 0.5f || !overLead) { if (isCur) PlayingMark(lr, main); else g.Text(t->no ? std::to_wstring(t->no) : L"·", lr, 13, ui.pal.textFaint, DWRITE_FONT_WEIGHT_NORMAL, Align::Center); } }
            else { RectF c{ x + 8, q.y + 6, q.h - 12, q.h - 12 }; Cover(c, CoverKey(t), 6); if (isCur) { g.FillRound(c, 6, Rgba(0x000000, 0.5f)); PlayingMark(c, Rgba(0xFFFFFF)); } }
            if (overLead) { ui.wantHand = true; RectF c = album ? lr : RectF{ x + 8, q.y + 6, q.h - 12, q.h - 12 }; if (!album) g.FillRound(c, 6, Rgba(0x000000, 0.45f)); g.Icon(Glyph::Play, c, 14, album ? ui.pal.accentText : Rgba(0xFFFFFF)); }
            float tx = x + lead + 4;
            if (album && t->artist == t->AlbumArtist()) g.Text(t->Title(), { tx, q.y, tw - 8, q.h }, 13.5f, main, isCur ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
            else { float o = (q.h - 38) / 2; g.Text(t->Title(), { tx, q.y + o, tw - 8, 20 }, 13.5f, main, isCur ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL); g.Text(t->Artist().empty() ? T("unknown") : t->Artist(), { tx, q.y + o + 19, tw - 8, 18 }, 12, ui.pal.textFaint); }
            if (alb) g.Text(t->album, { x + lead + tw + 6, q.y, alb - 12, q.h }, 13, ui.pal.textDim);
            if (yr && t->year) g.Text(std::to_wstring(t->year), { x + lead + tw + alb, q.y, yr, q.h }, 13, ui.pal.textDim);
            if (t->fav || h > 0.3f) { g.Icon(t->fav ? Glyph::HeartFill : Glyph::Heart, hr, 14, t->fav ? ui.pal.accentText : overHeart ? ui.pal.text : ui.pal.textFaint); if (overHeart) { ui.wantHand = true; ui.ShowTip(MakeId("hh", i), hr, T(t->fav ? "fav.remove" : "fav.add")); } }
            g.Text(FormatTime(t->ms), { x + W - dur - 8, q.y, dur, q.h }, 12.5f, ui.pal.textDim, DWRITE_FONT_WEIGHT_NORMAL, Align::Right);
        }
        if (play >= 0) { auto copy = v; PlayList(copy, play); }
        return y + v.size() * rh;
    }

    // ---- Menus -------------------------------------------------------------

    MenuItem PlaylistSub(const std::vector<Track*>& v) {
        MenuItem m{ T("playlist.add"), L"", Glyph::Playlist };
        m.sub.push_back({ T("playlist.new"), L"", Glyph::Add, [this, v] { NewPlaylist(v); } });
        if (!lib.playlists.empty()) m.sub.push_back(MenuItem::Sep());
        for (auto& p : lib.playlists) m.sub.push_back({ p.name, L"", 0, [this, id = p.id, v] { if (auto* q = lib.PlaylistById(id)) { for (Track* t : v) q->paths.push_back(t->path); lib.SavePlaylist(*q); dirty = true; shell.Toast(TF("playlist.added", { q->name }), Glyph::Playlist); } } });
        return m;
    }
    std::vector<MenuItem> TrackMenu(const std::vector<Track*>& v, int row) {
        std::vector<MenuItem> m; Track* t = v.empty() ? nullptr : v[0];
        if (!t) return m;
        bool one = v.size() == 1;
        m.push_back({ T("media.play"), L"", Glyph::Play, [this, v] { PlayList(v, 0); } });
        m.push_back({ T("play.next"), L"", Glyph::Next, [this, v] { AddToQueue(v, true); } });
        m.push_back({ T("queue.add"), L"", Glyph::Queue, [this, v] { AddToQueue(v); } });
        m.push_back(PlaylistSub(v));
        bool fav = true; for (Track* k : v) fav = fav && k->fav;
        m.push_back({ T(fav ? "fav.remove" : "fav.add"), L"", fav ? Glyph::HeartFill : Glyph::Heart, [this, v, fav] { for (Track* k : v) lib.SetFav(k, !fav); } });
        m.push_back(MenuItem::Sep());
        if (one && !t->album.empty() && t->inLibrary) m.push_back({ T("go.album"), L"", Glyph::Album, [this, t] { Go({ Page::Album, Library::AlbumKey(*t) }); } });
        if (one && !t->AlbumArtist().empty() && t->inLibrary) m.push_back({ T("go.artist"), L"", Glyph::Person, [this, t] { Go({ Page::Group, t->AlbumArtist(), 0, 0 }); } });
        if (one) m.push_back({ T("info"), L"", Glyph::Info, [this, t] { Details(t); } });
        if (one) m.push_back({ T("tags.edit"), L"", Glyph::Edit, [this, t] { EditTags(t); } });
        if (one) m.push_back({ T("location"), L"", Glyph::Folder, [t] { Files::ShowInExplorer(t->path); } });
        if (at.page == Page::Playlist && search.empty() && row >= 0) {
            m.push_back(MenuItem::Sep());
            if (one) { m.push_back({ T("move.up"), L"", Glyph::Up, [this, row] { MoveIn(row, row - 1); }, false, row > 0 }); m.push_back({ T("move.down"), L"", Glyph::Down, [this, row] { MoveIn(row, row + 1); }, false, row + 1 < (int)view.size() }); }
            m.push_back({ T("playlist.remove"), L"", Glyph::Delete, [this, row, one] { RemoveFromPlaylist(one ? row : -1); } });
        }
        return m;
    }
    void MoveIn(int a, int b) { if (auto* p = lib.PlaylistById(at.id); p && a >= 0 && b >= 0 && a < (int)p->paths.size() && b < (int)p->paths.size()) { std::swap(p->paths[a], p->paths[b]); lib.SavePlaylist(*p); dirty = true; } }
    void RemoveFromPlaylist(int row) {
        auto* p = lib.PlaylistById(at.id); if (!p) return;
        if (row >= 0 && row < (int)p->paths.size()) p->paths.erase(p->paths.begin() + row);
        else { std::vector<std::wstring> keep; for (size_t i = 0; i < p->paths.size() && i < view.size(); ++i) if (!sel.count(view[i])) keep.push_back(p->paths[i]); p->paths = keep; }
        lib.SavePlaylist(*p); sel.clear(); dirty = true;
    }
    void NewPlaylist(const std::vector<Track*>& v) {
        shell.Prompt(T("playlist.name"), v.empty() ? T("playlist.default") : v[0]->album.empty() ? T("playlist.default") : v[0]->album, T("create"), [this, v](std::wstring n) {
            std::vector<std::wstring> p; for (Track* t : v) p.push_back(t->path);
            int64_t id = lib.CreatePlaylist(n, p); Go({ Page::Playlist, L"", id });
        });
    }
    // Only the addresses are kept, so the songs may be anywhere on the disk.
    void FillPlaylist(int64_t id, const std::vector<std::wstring>& from) {
        std::vector<std::wstring> add;
        for (auto& p : from) {
            if (!IsDirectory(p)) { if (IsAudioExt(ExtOf(p))) add.push_back(p); continue; }
            std::vector<FoundFile> f; std::atomic<bool> no{ false }; FindFilesIn(p, IsAudioExt, f, no);
            std::sort(f.begin(), f.end(), [](auto& a, auto& b) { return CompareNatural(a.path, b.path) < 0; });
            for (auto& x : f) add.push_back(x.path);
        }
        auto* q = lib.PlaylistById(id);
        if (!q || from.empty()) return;
        if (add.empty()) { shell.Toast(T("open.none"), Glyph::Music); return; }
        q->paths.insert(q->paths.end(), add.begin(), add.end());
        lib.SavePlaylist(*q); dirty = true;
        shell.Toast(TF("playlist.added", { q->name }), Glyph::Playlist);
    }
    std::vector<MenuItem> PlaylistMenu(int64_t id) {
        return { { T("playlist.addfiles"), L"", Glyph::Add, [this, id] { FillPlaylist(id, Files::PickFiles({ { T("filter.music"), Files::SpecOf(AudioExts()) } })); } },
            { T("playlist.addfolder"), L"", Glyph::Folder, [this, id] { auto d = Files::PickFolder(T("playlist.addfolder")); if (!d.empty()) FillPlaylist(id, { d }); } }, MenuItem::Sep(),
            { T("playlist.rename"), L"", Glyph::Edit, [this, id] { if (auto* p = lib.PlaylistById(id)) shell.Prompt(T("playlist.name"), p->name, T("save"), [this, id](std::wstring n) { if (auto* q = lib.PlaylistById(id)) { q->name = n; lib.SavePlaylist(*q); } }); } },
            { T("playlist.export"), L"", Glyph::Save, [this, id] { if (auto* p = lib.PlaylistById(id)) { auto f = Files::PickSave({ T("filter.playlists"), L"*.m3u8" }, p->name + L".m3u8", L"m3u8"); if (f.empty()) return; std::vector<QueueItem> q; for (auto& s : p->paths) q.push_back({ s, L"" }); shell.Toast(T(PlaylistFile::Write(f, q) ? "playlist.exported" : "save.failed"), Glyph::Save); } } },
            { T("playlist.import"), L"", Glyph::OpenFile, [this] { ImportPlaylist(); } }, MenuItem::Sep(),
            { T("playlist.delete"), L"", Glyph::Delete, [this, id] { if (auto* p = lib.PlaylistById(id)) shell.Confirm(TF("playlist.delete.t", { p->name }), T("playlist.delete.d"), T("delete"), true, [this, id] { lib.DeletePlaylist(id); if (at.page == Page::Playlist && at.id == id) { at = { Page::Albums }; back.clear(); Entered(); } }); } } };
    }
    void ImportPlaylist() {
        auto f = Files::PickFiles({ { T("filter.playlists"), L"*.m3u8;*.m3u;*.pls" } }, false); if (f.empty()) return;
        std::vector<std::wstring> p; for (auto& i : PlaylistFile::Read(f[0])) if (IsAudioExt(ExtOf(i.src))) p.push_back(i.src);
        if (p.empty()) { shell.Toast(T("open.none"), Glyph::Music); return; }
        Go({ Page::Playlist, L"", lib.CreatePlaylist(StemOf(f[0]), p) });
    }

    void Details(Track* t) {
        std::wstring b = T("col.artist") + L": " + (t->Artist().empty() ? T("unknown") : t->Artist()) + L"\n" + T("col.album") + L": " + t->album + L"\n" + T("info.genre") + L": " + t->genre + L"\n" + T("col.time") + L": " + FormatTime(t->ms) + L"\n" +
            T("info.format") + L": " + Quality(t) + L"\n" + T("info.size") + L": " + FormatBytes(t->size) + L"\n" + T("info.gain") + L": " + (t->hasRgTrack ? std::to_wstring(t->rgTrack).substr(0, t->rgTrack < 0 ? 5 : 4) + L" dB" : T("info.nogain")) + L"\n" + T("info.plays") + L": " + std::to_wstring(t->plays) + L"\n" + t->path;
        shell.Dialog({ t->Title(), b, { { T("tags.edit"), BtnStyle::Secondary, [this, t] { EditTags(t); } }, { T("close"), BtnStyle::Primary, nullptr } }, nullptr, 0, 480 });
    }
    static std::wstring Quality(const Track* t) {
        std::wstring s = t->codec; wchar_t b[32];
        if (t->bits && t->rate) { swprintf_s(b, L" · %d bit / %.4g kHz", t->bits, t->rate / 1000.0); s += b; } else { if (t->kbps) s += L" · " + std::to_wstring(t->kbps) + L" kbps"; if (t->rate) { swprintf_s(b, L" · %.4g kHz", t->rate / 1000.0); s += b; } }
        return s;
    }
    void EditTags(Track* t) {
        edit = { t->title, t->artist, t->albumArtist, t->album, t->genre, t->year ? std::to_wstring(t->year) : L"", t->no ? std::to_wstring(t->no) : L"" };
        DialogSpec d; d.title = T("tags.edit"); d.body = FileNameOf(t->path); d.width = 520; d.contentH = 6 * 46;
        d.content = [this](const RectF& r) {
            Ui& ui = shell.ui; float y = r.y; int i = 0;
            auto row = [&](const char* k, std::wstring& v, float x, float w) { ui.g.Text(T(k), { x, y, 110, 36 }, 13, ui.pal.textDim); ui.TextBox(MakeId("tag", i++), { x + 112, y, w - 112, 36 }, v, T(k)); };
            row("col.title", edit.title, r.x, r.w); y += 46; row("col.artist", edit.artist, r.x, r.w); y += 46; row("col.album", edit.album, r.x, r.w); y += 46;
            row("tags.albumartist", edit.albumArtist, r.x, r.w); y += 46; row("info.genre", edit.genre, r.x, r.w); y += 46;
            row("col.year", edit.year, r.x, r.w / 2 - 8); row("tags.no", edit.no, r.x + r.w / 2 + 8, r.w / 2 - 8);
        };
        d.buttons = { { T("cancel"), BtnStyle::Secondary, nullptr }, { T("save"), BtnStyle::Primary, [this, t] { SaveTags(t); } } };
        shell.Dialog(std::move(d));
    }
    void SaveTags(Track* t) {
        for (auto* n : { &edit.year, &edit.no }) std::erase_if(*n, [](wchar_t c) { return c < L'0' || c > L'9'; });
        // The engine keeps its files open: let go of this one while it is written.
        bool mine = !restored && (cur.t == t || nxt.t == t); int64_t pos = Time(); bool playing = audio.State() == PlayState::Playing;
        if (mine) { audio.Stop(); for (int i = 0; i < 60 && audio.State() != PlayState::Stopped; ++i) Sleep(10); Sleep(20); }
        bool ok = WriteTags(t->path, edit);
        if (ok) lib.Reload(t);
        if (mine) Start(cur.index, pos, !playing);
        shell.Toast(T(ok ? "tags.saved" : "tags.failed"), ok ? Glyph::Check : Glyph::Warning);
    }

    void EqDialog() {
        DialogSpec d; d.title = T("eq"); d.width = 600; d.contentH = 292;
        d.content = [this](const RectF& r) {
            Ui& ui = shell.ui; Gfx& g = shell.gfx; bool ch = false;
            if (ui.Toggle(MakeId("eq-on"), { r.x, r.y, 48, 32 }, eqOn, T("eq"))) ch = true;
            g.Text(T(eqOn ? "eq.on" : "eq.off"), { r.x + 60, r.y, 200, 32 }, 13.5f, ui.pal.text);
            int p = -1; for (int i = 0; i < (int)std::size(kPresets); ++i) if (kPresets[i].db == eq) p = i;
            RectF b{ r.r() - 180, r.y - 2, 180, 36 };
            if (ui.Button(MakeId("eq-p"), b, p >= 0 ? T(kPresets[p].name) : T("eq.custom"), BtnStyle::Secondary, true, Glyph::ChevronDown)) {
                std::vector<MenuItem> m; for (int i = 0; i < (int)std::size(kPresets); ++i) m.push_back({ T(kPresets[i].name), L"", 0, [this, i] { eq = kPresets[i].db; eqOn = i != 0 || eqOn; ApplyEq(); }, i == p });
                shell.Menu(b.x, b.b() + 4, m, 180);
            }
            float cw = r.w / 10;
            for (int i = 0; i < 10; ++i) {
                wchar_t t[16]; swprintf_s(t, L"%+.0f", eq[i]);
                g.Text(eq[i] == 0 ? L"0" : t, { r.x + i * cw, r.y + 48, cw, 18 }, 12, eqOn ? ui.pal.text : ui.pal.textFaint, DWRITE_FONT_WEIGHT_SEMI_BOLD, Align::Center);
                float v = eq[i];
                if (ui.VSlider(MakeId("eqb", i), { r.x + i * cw + cw / 2 - 12, r.y + 74, 24, 180 }, v, -12, 12, std::wstring(kBand[i]) + L" Hz", std::wstring(t) + L" dB")) { eq[i] = std::round(v); if (!eqOn) eqOn = true; ch = true; }
                g.Text(kBand[i], { r.x + i * cw, r.y + 264, cw, 18 }, 12, ui.pal.textFaint, DWRITE_FONT_WEIGHT_NORMAL, Align::Center);
            }
            if (ch) ApplyEq();
        };
        d.buttons = { { T("close"), BtnStyle::Primary, nullptr } };
        shell.Dialog(std::move(d));
    }
    void ApplyEq() {
        audio.SetEq(eqOn, eq);
        std::wstring s; for (float b : eq) s += std::to_wstring((int)b) + L";";
        Settings::Set(L"eq.bands", s); Settings::SetBool(L"eq.on", eqOn); shell.needFrame = true;
    }

    // ---- Player bar --------------------------------------------------------

    void Timeline(const RectF& r, D2D1_COLOR_F fg, const char* id) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        int64_t len = Len(), t = std::min(Time(), len); float v = len > 0 ? (float)((double)t / len) : 0, hov = -1;
        RectF s{ r.x + 52, r.y, r.w - 104, r.h };
        if (ui.Slider(MakeId(id), s, v, 0, 1, T("position"), &hov, len > 0 ? 5000.f / len : 0.05f, 4, FormatTime(t) + L" / " + FormatTime(len)) && len > 0) {
            seekHold = (int64_t)(v * len); seekUntil = ui.time + 5; t = seekHold; seekPending = true;
            if (!ui.mouseDown) { seekPending = false; Seek(seekHold); }
        }
        if (seekPending && !ui.mouseDown) { seekPending = false; Seek(seekHold); }
        g.Text(FormatTime(t), { r.x, r.y, 44, r.h }, 11.5f, WithAlpha(fg, 0.8f), DWRITE_FONT_WEIGHT_SEMI_BOLD, Align::Right);
        g.Text(FormatTime(len), { s.r() + 8, r.y, 44, r.h }, 11.5f, WithAlpha(fg, 0.8f), DWRITE_FONT_WEIGHT_SEMI_BOLD);
        if (hov >= 0 && len > 0) ui.ShowTip(MakeId(id, 9), { s.x + hov * s.w - 1, s.y, 2, s.h }, FormatTime((int64_t)(hov * len)));
    }
    void Transport(float cx, float cy, float rad, D2D1_COLOR_F fg, const char* pre) {
        Ui& ui = shell.ui; bool playing = audio.State() == PlayState::Playing; uint64_t k = MakeId(pre); float s = rad / 20, d = 38 * s;
        auto b = [&](const char* id, float x, wchar_t ic, const std::wstring& tip, bool on = false, bool en = true) { return ui.IconButton(MakeId(id, k), { x - 18 * s, cy - 18 * s, 36 * s, 36 * s }, ic, fg, en, tip, 15 * s, on); };
        if (b("shuf", cx - rad - d * 1.85f, Glyph::Shuffle, T("shuffle"), queue.Shuffle())) Shuffle();
        if (b("prev", cx - rad - d * 0.75f, Glyph::Prev, T("media.prev"))) Prev();
        if (ui.RoundPrimary(MakeId("play", k), cx, cy, rad, playing ? Glyph::Pause : Glyph::Play, T(playing ? "media.pause" : "media.play"), 17 * s)) Toggle();
        if (b("next", cx + rad + d * 0.75f, Glyph::Next, T("media.next"), false, queue.items.size() > 1)) Next(true);
        if (b("rep", cx + rad + d * 1.85f, queue.repeat == Repeat::One ? Glyph::RepeatOne : Glyph::RepeatAll, T("repeat"), queue.repeat != Repeat::Off)) CycleRepeat();
    }
    void Volume(const RectF& r, D2D1_COLOR_F fg, const char* id) {
        Ui& ui = shell.ui;
        if (ui.IconButton(MakeId("mute", MakeId(id)), { r.x, r.y, 34, r.h }, VolumeGlyph(), fg, true, T(muted ? "unmute" : "mute"))) Mute();
        float v = muted ? 0 : volume;
        if (ui.Slider(MakeId(id), { r.x + 40, r.y, r.w - 40, r.h }, v, 0, 100, T("volume"))) SetVolume(v, false);
        if (ui.Hover(r) && ui.wheel != 0) SetVolume(volume + ui.wheel * 4, false);
    }

    void ToggleMini() { queueOpen = false; shell.SetMini(!shell.mini, 400, 124); }
    // A small player above the other windows: cover, song, controls and time.
    void DrawMini(const RectF& w) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx; Track* t = cur.t;
        g.FillRoundGradient(w, 0, WithAlpha(LerpColor(ui.pal.popup, ui.pal.accent, 0.22f), 0.85f), WithAlpha(ui.pal.popup, 0.6f), true);
        shell.CaptionHole({ w.w - 44, 0, 44, kCap });
        if (ui.IconButton(MakeId("m-exit"), { w.w - 40, 6, 34, 30 }, Glyph::OpenIn, ui.pal.text, true, T("mini.exit") + L"  (T)", 14)) { ToggleMini(); return; }
        if (!t) { g.Text(T("mini.idle"), { 16, 0, w.w - 60, w.h }, 13.5f, ui.pal.textDim); return; }
        float s = std::min(w.h - 24, 100.f), in = ui.Appear(MakeId(t->path, 31), 8.f);
        RectF c{ 12, (w.h - s) / 2, s, s };
        g.SoftShadow(c, 10, ui.pal.shadow, 12);
        Cover(c.inset(4 * (1 - in)), CoverKey(t), 10, in);
        float x = c.r() + 14, tw = w.w - x - 48;
        g.Text(t->Title(), { x, 12, tw, 20 }, 13.5f, ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        g.Text(t->Artist().empty() ? T("unknown") : t->Artist(), { x, 32, tw, 18 }, 12, ui.pal.textDim);
        float right = w.w - 12;
        Transport(x + (right - x) / 2, w.h - 54, 17, ui.pal.text, "mini");
        Timeline({ x, w.h - 30, right - x, 20 }, ui.pal.text, "m-seek");
    }
    void DrawBar(const RectF& w) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx; Track* t = cur.t;
        RectF r{ 14, w.h - 100, w.w - 28, 86 };
        g.SoftShadow(r, 20, ui.pal.shadow, 16);
        g.Glass(r, 20, WithAlpha(LerpColor(ui.pal.popup, ui.pal.accent, 0.10f), 0.62f), LerpColor(ui.pal.popup, ui.pal.accent, 0.06f));
        g.StrokeRound(r, 20, ui.pal.stroke);
        ui.BeginOverlay(); ui.BlockRect(r);
        bool wide = r.w > 860;
        RectF c{ r.x + 13, r.y + 13, 60, 60 };
        float h = 0; bool ctx = false; float tw = wide ? (r.w - 440) / 2 - 90 : r.w * 0.5f - 210;
        RectF open{ c.x, c.y, 60 + 14 + std::max(0.f, tw - 40), 60 };
        if (ui.Area(MakeId("open-now"), open, T("now.open") + L": " + t->Title() + L", " + t->Artist(), &h, &ctx)) nowOpen = true;
        if (ui.Hover(open)) { ui.wantHand = true; }
        if (ctx) shell.Menu(ui.mx, ui.my, TrackMenu({ t }, -1), 230, true);
        Cover(c, CoverKey(t), 10);
        if (h > 0.01f) { g.FillRound(c, 10, Rgba(0x000000, 0.45f * h)); g.Icon(Glyph::ChevronUp, c, 18, Rgba(0xFFFFFF, h)); }
        if (tw > 60) {
            g.Text(t->Title(), { c.r() + 14, r.y + 22, tw - 44, 22 }, 14, ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            g.Text(t->Artist().empty() ? T("unknown") : t->Artist(), { c.r() + 14, r.y + 43, tw - 44, 20 }, 12.5f, ui.pal.textDim);
            if (ui.IconButton(MakeId("bar-fav"), { c.r() + tw - 28, r.y + 26, 34, 34 }, t->fav ? Glyph::HeartFill : Glyph::Heart, t->fav ? ui.pal.accentText : ui.pal.textDim, true, T(t->fav ? "fav.remove" : "fav.add"), 15)) lib.SetFav(t, !t->fav);
        }
        float cx = r.x + r.w / 2;
        Transport(cx, r.y + 32, 20, ui.pal.text, "bar");
        float tl = wide ? 440.f : std::min(360.f, r.w - 330); Timeline({ cx - tl / 2, r.y + 56, tl, 22 }, ui.pal.text, "seek");
        float x = r.r() - 14 - 36;
        if (ui.IconButton(MakeId("b-queue"), { x, r.y + 25, 36, 36 }, Glyph::Queue, ui.pal.text, true, T("queue"), 15, queueOpen)) queueOpen = !queueOpen;
        x -= 38; if (ui.IconButton(MakeId("b-eq"), { x, r.y + 25, 36, 36 }, Glyph::Equalizer, ui.pal.text, true, T("eq"), 15, eqOn)) EqDialog();
        x -= 38; if (ui.IconButton(MakeId("b-mini"), { x, r.y + 25, 36, 36 }, Glyph::Mini, ui.pal.text, true, T("mini") + L"  (T)", 15)) ToggleMini();
        if (wide) Volume({ x - 156, r.y + 25, 142, 36 }, ui.pal.text, "vol");
        else { x -= 38; if (ui.IconButton(MakeId("b-mute"), { x, r.y + 25, 36, 36 }, VolumeGlyph(), ui.pal.text, true, T(muted ? "unmute" : "mute"))) Mute(); }
        ui.EndOverlay();
    }

    // ---- Now playing -------------------------------------------------------

    struct Wash { std::wstring path; ComPtr<ID2D1Bitmap> b; int gen = 0; } backs[2];
    ID2D1Bitmap* BackOf(const std::wstring& p, int slot) {
        if (p.empty()) return nullptr;
        Wash& k = backs[slot];
        if (k.path != p || k.gen != shell.gfx.Generation()) { if (k.path != p) k = {}; ID2D1Bitmap* a = art.Get(shell.gfx, p); if (!a) return nullptr; k = { p, shell.gfx.Blurred(a, 160, 12), shell.gfx.Generation() }; }
        return k.b.Get();
    }
    void DrawNow(const RectF& w, float n) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx; Track* t = cur.t;
        if (!t) { nowOpen = false; return; }
        UpdateBars();
        ui.BeginOverlay(); if (nowOpen) ui.BlockRect(w);
        g.SetOpacity(n);
        float mix = ui.motion > 0 ? Clamp01((float)(ui.time - artAt) / 0.7f) : 1.f; if (mix < 1) ui.KeepAnimating();
        mix = mix * mix * (3 - 2 * mix);
        g.FillRect(w, LerpColor(Rgba(0x101013), WithAlpha(ui.pal.accent, 1), 0.22f));
        if (auto* b = BackOf(artBefore, 1); b && mix < 1) g.DrawBitmap(b, w, n);
        if (auto* b = BackOf(artNow, 0)) g.DrawBitmap(b, w, n * mix);
        g.FillRect(w, Rgba(0x0B0B0D, 0.52f)); g.FillRoundGradient({ 0, w.h * 0.45f, w.w, w.h * 0.55f }, 0, Rgba(0x0B0B0D, 0), Rgba(0x0B0B0D, 0.55f), false);
        const auto fg = Rgba(0xFFFFFF);
        RectF bk{ 14, 8, 38, 34 }; shell.CaptionHole(bk);
        if (ui.IconButton(MakeId("now-x"), bk, Glyph::ChevronDown, fg, true, T("now.close"), 15)) nowOpen = false;
        float right = queueOpen ? 356.f : 0.f, W = w.w - right, H = w.h;
        bool wide = W > 860, words = Settings::GetBool(L"lyrics", false);
        float side = Clamp01(ui.Anim(MakeId("now-lyr"), words ? 1.f : 0.f, 9.f));   // 1: the words take the right half
        float cs = wide ? std::min({ H - 230.f, W * 0.42f, 520.f }) : std::min(H - 350.f, W - 120.f); cs = std::max(cs, 120.f);
        float slide = 40 * (1 - n);
        float bw = wide ? cs + 60 + std::min(480.f, W - cs - 180) : std::max(cs, std::min(W - 60, 480.f));
        float x = (W - bw) / 2, top = wide ? (H - cs) / 2 - 10 + slide : 56 + slide;
        RectF c{ wide ? x : (W - cs) / 2, top, cs, cs };
        RectF lyr{};
        if (wide && side > 0) {
            // Cover, title and controls in a column on the left; the words fill the rest.
            float colW = std::min(W * 0.4f, 460.f), cs2 = std::max(120.f, std::min(colW - 80, H - 330.f));
            RectF c2{ (colW - cs2) / 2 + 30, (H - cs2 - 210) / 2 + slide, cs2, cs2 };
            c = { Lerp(c.x, c2.x, side), Lerp(c.y, c2.y, side), Lerp(cs, cs2, side), Lerp(cs, cs2, side) }; cs = c.w;
            lyr = { colW + 40, 64, W - colW - 90, H - 140 };
        } else if (!wide && side > 0) lyr = { 30, 56 + slide, W - 60, cs };
        float coverA = wide ? 1.f : 1 - side;          // on a narrow window the words take the cover's place
        g.SetOpacity(n * coverA);
        // The cover breathes with the music while it plays.
        float beat = audio.State() == PlayState::Playing && ui.motion > 0 ? std::min(1.f, bars[1] * 0.7f + bars[3] * 0.3f) : 0.f;
        float pulse = ui.Anim(MakeId("now-beat"), beat, 10.f) * 0.012f * cs;
        RectF cv{ c.x - pulse, c.y - pulse, c.w + 2 * pulse, c.h + 2 * pulse };
        g.SoftShadow(cv, 20, Rgba(0x000000, 0.5f), 34 + pulse * 3);
        g.FillRound(cv, 20, Rgba(0xFFFFFF, 0.08f));
        bool none = false; ID2D1Bitmap* a = art.Get(g, t->path, &none);
        if (!artBefore.empty() && mix < 1) if (auto* o = art.Get(g, artBefore)) g.DrawBitmap(o, cv, n * coverA * (1 - mix), true, 20);
        if (a) g.DrawBitmap(a, cv, n * coverA * mix, true, 20); else if (none) g.Icon(Glyph::Music, cv, cs * 0.3f, Rgba(0xFFFFFF, 0.5f));
        g.SetOpacity(n);
        if (side > 0) { g.SetOpacity(n * side); DrawLyrics(lyr, side); g.SetOpacity(n); }
        bool column = wide && side > 0.5f;          // title and controls under the cover
        float ix = column ? c.x - 20 : wide ? c.r() + 60 : x, iw = column ? c.w + 40 : wide ? bw - cs - 60 : bw, iy = column ? c.b() + 24 : wide ? top + cs / 2 - 130 : c.b() + 20;
        if (wide && side > 0 && !column) g.SetOpacity(n * (1 - side * 2));
        else if (column) g.SetOpacity(n * (side * 2 - 1));
        Align al = wide && !column ? Align::Left : Align::Center;
        bool big = wide && !column;
        float th = 0; g.MeasureText(t->Title(), 32, DWRITE_FONT_WEIGHT_BOLD, iw, &th); th = std::min(th, big ? 86.f : 44.f);
        g.PushClip({ ix, iy, iw, th + 2 }); g.Text(t->Title(), { ix, iy, iw, th }, big ? 32.f : 24.f, fg, DWRITE_FONT_WEIGHT_BOLD, al, !big, big); g.PopClip();
        ui.AccText(MakeId("now-t"), { ix, iy, iw, th }, t->Title());
        iy += th + 6;
        ui.Label("now-a", t->Artist().empty() ? T("unknown") : t->Artist(), { ix, iy, iw, 26 }, 17, Rgba(0xFFFFFF, 0.88f), DWRITE_FONT_WEIGHT_SEMI_BOLD, al); iy += 27;
        ui.Label("now-b", t->album + (t->year ? (t->album.empty() ? L"" : L" · ") + std::to_wstring(t->year) : L""), { ix, iy, iw, 22 }, 14, Rgba(0xFFFFFF, 0.72f), DWRITE_FONT_WEIGHT_NORMAL, al); iy += big ? 40 : 30;
        if (big && Settings::GetBool(L"visual", true)) { Visualizer({ ix, iy, iw, 44 }); iy += 58; }
        Timeline({ ix - (big ? 52 : 0), iy, iw + (big ? 104 : 0), 26 }, fg, "seek2"); iy += 58;
        Transport(wide ? ix + iw / 2 : W / 2, iy, 27, fg, "now"); iy += 50;
        g.SetOpacity(n);
        float by = H - 56;
        RectF line{ 24, by, W - 48, 36 };
        if (ui.IconButton(MakeId("n-fav"), { line.x, by, 36, 36 }, t->fav ? Glyph::HeartFill : Glyph::Heart, fg, true, T(t->fav ? "fav.remove" : "fav.add"), 16)) lib.SetFav(t, !t->fav);
        if (ui.IconButton(MakeId("n-more"), { line.x + 40, by, 36, 36 }, Glyph::More, fg, true, T("more"), 16)) shell.Menu(line.x + 40, by - 4, TrackMenu({ t }, -1), 230, true);
        g.Text(Quality(t) + (audio.ExclusiveActive() ? L" · " + T("exclusive.short") : L""), { line.x + 90, by, line.w - 460, 36 }, 12.5f, Rgba(0xFFFFFF, 0.7f));
        if (ui.IconButton(MakeId("n-queue"), { line.r() - 36, by, 36, 36 }, Glyph::Queue, fg, true, T("queue"), 16, queueOpen)) queueOpen = !queueOpen;
        if (ui.IconButton(MakeId("n-eq"), { line.r() - 76, by, 36, 36 }, Glyph::Equalizer, fg, true, T("eq"), 16, eqOn)) EqDialog();
        if (ui.IconButton(MakeId("n-lyr"), { line.r() - 116, by, 36, 36 }, Glyph::Lyrics, fg, true, T("lyrics"), 16, words)) Settings::SetBool(L"lyrics", !words);
        bool sleeping = sleepAt > 0 || sleepEnd;
        if (ui.IconButton(MakeId("n-sleep"), { line.r() - 156, by, 36, 36 }, Glyph::Moon, fg, true, sleeping ? T("sleep") + L" · " + SleepLeft() : T("sleep"), 16, sleeping)) shell.Menu(line.r() - 156, by - 4, SleepMenu(), 220, true);
        if (sleeping) { g.Text(SleepLeft(), { line.r() - 246, by, 84, 36 }, 12.5f, Rgba(0xFFFFFF, 0.8f), DWRITE_FONT_WEIGHT_SEMI_BOLD, Align::Right); ui.KeepAnimating(); }
        Volume({ line.r() - (sleeping ? 420.f : 330.f), by, 160, 36 }, fg, "vol2");
        g.SetOpacity(1);
        ui.EndOverlay();
    }
    // Words of the song: the line being sung is bright and stays a little above the middle; click a line to go there.
    void DrawLyrics(const RectF& r, float shown) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx; const float size = r.w > 560 ? 30.f : 24.f, gap = size * 0.55f;
        if (!lyricsReady) return;
        if (lyrics.empty()) {
            ui.Label("lyr-none", T("lyrics.none"), { r.x, r.y + r.h / 2 - 40, r.w, 30 }, 18, Rgba(0xFFFFFF, 0.85f), DWRITE_FONT_WEIGHT_SEMI_BOLD, Align::Center);
            g.Text(T("lyrics.how"), { r.x + 20, r.y + r.h / 2 - 6, r.w - 40, 60 }, 13.5f, Rgba(0xFFFFFF, 0.62f), DWRITE_FONT_WEIGHT_NORMAL, Align::Center, false, true);
            return;
        }
        if (lyricsW != r.w || lyricH.size() != lyrics.lines.size()) {
            lyricsW = r.w; lyricH.clear();
            for (auto& l : lyrics.lines) { float h = 0; g.MeasureText(l.text.empty() ? L"\u266A" : l.text, size, DWRITE_FONT_WEIGHT_BOLD, r.w, &h); lyricH.push_back(std::max(h, size * 1.3f)); }
        }
        int now = lyrics.At((int)Time() + 250);         // a little early: the eye reads before the voice sings
        float total = 0, focus = 0;
        for (size_t i = 0; i < lyricH.size(); ++i) { if ((int)i == now) focus = total + lyricH[i] / 2; total += lyricH[i] + gap; }
        bool hand = ui.time - lyricsHand < 3.5;
        if (ui.Hover(r) && ui.wheel != 0) { lyricsScroll = std::clamp(lyricsScroll - ui.wheel * 90, -r.h * 0.35f, std::max(0.f, total - r.h * 0.35f)); ui.wheel = 0; lyricsHand = ui.time; hand = true; }
        if (!hand) lyricsScroll = lyrics.timed && now >= 0 ? focus - r.h * 0.35f : lyrics.timed ? -r.h * 0.35f : std::clamp(lyricsScroll, -r.h * 0.1f, std::max(0.f, total - r.h * 0.6f));
        float sc = ui.Anim(MakeId("lyr-scroll"), lyricsScroll, hand ? 18.f : 5.5f);
        g.PushClip(r);
        float y = r.y - sc;
        for (size_t i = 0; i < lyrics.lines.size(); ++i) {
            const auto& l = lyrics.lines[i]; float h = lyricH[i];
            if (y + h > r.y - 40 && y < r.b() + 40) {
                bool on = (int)i == now;
                float e = lyrics.timed ? ui.Anim(MakeId("lyr-l") + i, on ? 1.f : 0.f, 7.f) : 1.f;
                float edge = std::min(Clamp01((y + h - r.y) / 70.f), Clamp01((r.b() - y) / 70.f));   // fades out at the top and bottom
                RectF lr{ r.x + 6 * e, y, r.w - 6, h };
                bool hot = lyrics.timed && l.ms >= 0 && ui.Hover(lr) && !ui.Blocked();
                float alpha = (0.34f + 0.66f * e + (hot ? 0.18f : 0.f)) * edge;
                g.SetOpacity(shown * std::min(1.f, alpha));
                g.Text(l.text.empty() ? L"\u266A" : l.text, lr, size, Rgba(0xFFFFFF), DWRITE_FONT_WEIGHT_BOLD, Align::Left, false, true);
                g.SetOpacity(shown);
                if (lyrics.timed && l.ms >= 0 && ui.Area(MakeId("lyr-a") + i, lr, l.text, nullptr, nullptr, nullptr, AccRole::Button, false)) { Seek(l.ms); lyricsHand = -10; }
            }
            y += h + gap;
        }
        g.PopClip();
        if (audio.State() == PlayState::Playing) ui.KeepAnimating();
    }
    void UpdateBars() {          // once a frame while the screen is open: the bars and the cover's pulse
        static float mono[2048];
        const int n = 48; float now[48];
        audio.Scope(mono, 2048); Spectrum(mono, std::max(8000, audio.OutRate()), now, n);
        bool on = audio.State() == PlayState::Playing;
        for (int i = 0; i < n; ++i) { float v = on ? now[i] : 0; bars[i] = v > bars[i] ? Lerp(bars[i], v, 0.55f) : std::max(v, bars[i] - shell.ui.dt * 1.6f); }
    }
    void Visualizer(const RectF& r) {
        const int n = 48; float bw = r.w / n;
        for (int i = 0; i < n; ++i) {
            float h = 3 + (r.h - 3) * bars[i];
            shell.gfx.FillRound({ r.x + i * bw + 1.5f, r.b() - h, bw - 3, h }, std::min(2.f, (bw - 3) / 2), LerpColor(Rgba(0xFFFFFF, 0.55f), shell.ui.pal.accentText, 0.6f));
        }
    }

    // ---- Queue -------------------------------------------------------------

    void DrawQueue(const RectF& w, float p) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        RectF r{ w.w - 340 - 14 + 40 * (1 - p), kCap + 10, 340, w.h - kCap - 10 - (nowOpen ? 20.f : cur.t ? 112.f : 20.f) };
        ui.BeginOverlay(); if (queueOpen) ui.BlockRect(r);
        g.SetOpacity(p);
        g.Glass(r, 18, WithAlpha(ui.pal.popup, 0.66f), ui.pal.popup); g.StrokeRound(r, 18, ui.pal.stroke);
        ui.Label("q-t", T("queue"), { r.x + 18, r.y + 12, 180, 30 }, 16, ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        if (ui.IconButton(MakeId("q-save"), { r.r() - 112, r.y + 11, 32, 32 }, Glyph::Save, ui.pal.text, !queue.items.empty(), T("queue.save"), 14)) { std::vector<Track*> v; for (auto& i : queue.items) v.push_back(lib.Get(i.src)); NewPlaylist(v); }
        if (ui.IconButton(MakeId("q-clr"), { r.r() - 78, r.y + 11, 32, 32 }, Glyph::Delete, ui.pal.text, queue.items.size() > 1, T("queue.clear"), 14)) { if (queue.Current()) queue.Set({ *queue.Current() }, 0); cur.index = 0; PlanNext(); }
        if (ui.IconButton(MakeId("q-x"), { r.r() - 44, r.y + 11, 32, 32 }, Glyph::Cancel, ui.pal.text, true, T("close"), 12)) queueOpen = false;
        RectF v{ r.x + 8, r.y + 54, r.w - 16, r.h - 64 }; const float rh = 52;
        if (queue.items.empty()) { g.Text(T("queue.empty"), { v.x + 12, v.y, v.w - 24, 60 }, 13, ui.pal.textDim, DWRITE_FONT_WEIGHT_NORMAL, Align::Left, false, true); g.SetOpacity(1); ui.EndOverlay(); return; }
        float off = queueScroll.Begin(MakeId("q-s"), v);
        int a = std::max(0, (int)(off / rh)), b = std::min((int)queue.items.size(), (int)((off + v.h) / rh) + 1), rem = -1, play = -1;
        for (int i = a; i < b; ++i) {
            Track* t = lib.Get(queue.items[i].src); RectF q{ v.x, v.y + i * rh - off, v.w - 8, rh - 4 };
            float h = 0; bool ctx = false, on = i == queue.current;
            if (ui.Area(MakeId("q", i), q, t->Title() + L", " + t->Artist(), &h, &ctx)) play = i;
            ui.acc.back().selected = on;
            if (ui.Hover(q)) ui.wantHand = true;
            g.FillRound(q, 10, on ? WithAlpha(ui.pal.accent, 0.22f) : WithAlpha(ui.pal.text, 0.07f * h));
            Cover({ q.x + 6, q.y + 6, 36, 36 }, CoverKey(t), 6, p);
            g.Text(t->Title(), { q.x + 52, q.y + 6, q.w - 92, 19 }, 13, on ? ui.pal.accentText : ui.pal.text, on ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
            g.Text(t->Artist(), { q.x + 52, q.y + 24, q.w - 92, 18 }, 12, ui.pal.textFaint);
            if (h > 0.3f && !on && ui.IconButton(MakeId("q-r", i), { q.r() - 36, q.y + 8, 32, 32 }, Glyph::Cancel, ui.pal.text, true, T("remove"), 10)) { rem = i; play = -1; }
            if (ctx) shell.Menu(ui.mx, ui.my, { { T("media.play"), L"", Glyph::Play, [this, i] { Start(i); } }, { T("move.up"), L"", Glyph::Up, [this, i] { MoveQueue(i, i - 1); }, false, i > 0 }, { T("move.down"), L"", Glyph::Down, [this, i] { MoveQueue(i, i + 1); }, false, i + 1 < (int)queue.items.size() },
                { T("remove"), L"", Glyph::Delete, [this, i] { RemoveQueue(i); }, false, !on } }, 180);
        }
        queueScroll.End(queue.items.size() * rh);
        if (rem >= 0) RemoveQueue(rem); else if (play >= 0) { if (play == queue.current && !restored && audio.State() != PlayState::Stopped) Toggle(); else Start(play); }
        g.SetOpacity(1);
        ui.EndOverlay();
    }
    void MoveQueue(int a, int b) { queue.Move(a, b); cur.index = queue.current; PlanNext(); }
    void RemoveQueue(int i) { if (i == queue.current) return; queue.Remove(i); cur.index = queue.current; PlanNext(); }

    // ---- Preferences -------------------------------------------------------

    void AddFolder() { auto d = Files::PickFolder(T("folder.add")); if (!d.empty()) { lib.AddFolder(d); Go({ Page::Folders, d }); } }
    void PickFiles() { auto v = Files::PickFiles({ { T("filter.music"), Files::SpecOf(AudioExts()) + L";*.m3u8;*.m3u;*.pls" }, { T("filter.all"), L"*.*" } }); if (!v.empty()) Open(v, false); }

    float DrawSettings(float x, float y, float W) {
        Ui& ui = shell.ui;
        float fw = std::min(720.f, W); Form f(x + (W - fw) / 2, fw, y);
        auto toggle = [&](const char* k, const char* d, const wchar_t* key, bool def, wchar_t ic) { RectF c = f.Row(T(k), T(d), 48, ic); bool b = Settings::GetBool(key, def); if (ui.Toggle(MakeId(k), c, b, T(k))) { Settings::SetBool(key, b); return true; } return false; };
        f.Title(T("set.library"));
        f.Begin((int)lib.folders.size() + 1);
        for (auto d : lib.folders) { RectF c = f.Row(FileNameOf(d).empty() ? d : FileNameOf(d), d, 90, Glyph::Folder); if (ui.Button(MakeId(d, 1), c, T("remove"), BtnStyle::Subtle)) { lib.RemoveFolder(d); shell.Toast(T("folder.removed"), Glyph::Info); } }
        RectF c = f.Row(lib.scanning ? T("scanning") : TN("songs", lib.all.size()), T("set.folders.d"), 250, Glyph::Library);
        if (ui.Button(MakeId("f-add"), { c.r() - 140, c.y, 140, c.h }, T("folder.add"), BtnStyle::Primary)) AddFolder();
        if (ui.Button(MakeId("f-scan"), { c.r() - 250, c.y, 102, c.h }, T("rescan"), BtnStyle::Secondary, !lib.scanning && !lib.folders.empty())) lib.Scan();
        f.End();
        f.Title(T("set.sound"));
        f.Begin(6);
        c = f.Row(T("out.device"), audio.HasDevice() ? T("out.device.d") : T("out.none"), 280, Glyph::Speaker);
        if (devices.empty()) devices = audio.Devices();
        std::wstring want = Settings::Get(L"out.device"), name = T("out.default"); for (auto& d : devices) if (d.id == want) name = d.name;
        if (ui.Button(MakeId("dev"), c, name, BtnStyle::Secondary, true, Glyph::ChevronDown)) {
            devices = audio.Devices();
            std::vector<MenuItem> m{ { T("out.default"), L"", 0, [this] { SetDevice(L""); }, want.empty() } };
            for (auto& d : devices) m.push_back({ d.name, L"", 0, [this, id = d.id] { SetDevice(id); }, d.id == want });
            shell.Menu(c.x, c.b() + 4, m, c.w);
        }
        std::wstring exd = !Settings::GetBool(L"out.exclusive", false) ? T("out.exclusive.d") : audio.ExclusiveActive() ? TF("out.exclusive.on", { std::to_wstring(audio.OutRate()) }) : T("out.exclusive.wait");
        c = f.Row(T("out.exclusive"), exd, 48, Glyph::Pin); bool ex = Settings::GetBool(L"out.exclusive", false);
        if (ui.Toggle(MakeId("ex"), c, ex, T("out.exclusive"))) { Settings::SetBool(L"out.exclusive", ex); audio.SetOutput(want, ex); }
        float cf = Settings::GetFloat(L"crossfade", 0); std::wstring cft = cf < 0.5f ? T("off") : std::to_wstring((int)cf) + L" s";
        c = f.Row(T("set.crossfade"), T("set.crossfade.d"), 240, Glyph::Sync);
        if (ui.Slider(MakeId("cf"), { c.x, c.y, c.w - 80, c.h }, cf, 0, 12, T("set.crossfade"), nullptr, 1 / 12.f, 4, cft)) { cf = std::round(cf); Settings::SetFloat(L"crossfade", cf); audio.SetCrossfade(cf); }
        ui.g.Text(cft, { c.r() - 74, c.y, 74, c.h }, 13, ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD, Align::Right);
        c = f.Row(T("set.gain"), T("set.gain.d"), 270, Glyph::Volume2); int gm = Settings::GetInt(L"gain", 0);
        if (ui.Segmented(MakeId("gain"), c, { T("off"), T("gain.track"), T("gain.album") }, gm)) { Settings::SetInt(L"gain", gm); if (cur.t && !restored && audio.State() != PlayState::Stopped) Start(cur.index, Time(), audio.State() == PlayState::Paused); }
        toggle("set.autoplay", "set.autoplay.d", L"autoplay", true, Glyph::Sparkle);
        c = f.Row(T("eq"), T(eqOn ? "eq.on" : "eq.off"), 110, Glyph::Equalizer);
        if (ui.Button(MakeId("eqb"), c, T("open"))) EqDialog();
        f.End();
        f.Title(T("set.window"));
        f.Begin(4);
        toggle("set.color", "set.color.d", L"cover.color", true, Glyph::Color);
        toggle("set.visual", "set.visual.d", L"visual", true, Glyph::Equalizer);
        if (toggle("set.notify", "set.notify.d", L"notify", false, Glyph::Info)) UpdateTray();
        if (toggle("set.tray", "set.tray.d", L"tray", false, Glyph::Down)) UpdateTray();
        f.End();
        Updates::Form(f);
        AppearanceForm(f);
        AboutForm(f, { { L"miniaudio", L"0.11.26", L"MIT-0" }, { L"TagLib", L"2.3", L"LGPL 2.1 / MPL 1.1" }, { L"libogg, libvorbis", L"1.3", L"BSD" }, { L"libopus, opusfile", L"1", L"BSD" } });
        return f.y;
    }
    void SetDevice(const std::wstring& id) { Settings::Set(L"out.device", id); audio.SetOutput(id, Settings::GetBool(L"out.exclusive", false)); }

    // ---- Keyboard ----------------------------------------------------------

    bool Command(int c) override {
        switch (c) {
        case APPCOMMAND_MEDIA_PLAY_PAUSE: Toggle(); return true;
        case APPCOMMAND_MEDIA_PLAY: if (audio.State() != PlayState::Playing) Toggle(); return true;
        case APPCOMMAND_MEDIA_PAUSE: case APPCOMMAND_MEDIA_STOP: if (audio.State() == PlayState::Playing) Toggle(); return true;
        case APPCOMMAND_MEDIA_NEXTTRACK: Next(true); return true;
        case APPCOMMAND_MEDIA_PREVIOUSTRACK: Prev(); return true;
        case APPCOMMAND_BROWSER_BACKWARD: Back(); return true;
        }
        return false;
    }
    std::vector<std::pair<std::wstring, const char*>> Shortcuts() override {
        return { { T("key.space"), "sc.play" }, { L"←  →", "sc.seek5" }, { L"Ctrl  ←  →", "sc.nextprev" }, { L"Ctrl  ↑  ↓", "sc.volume" }, { L"M", "sc.mute" }, { L"S", "sc.shuffle" }, { L"R", "sc.repeat" }, { L"N", "sc.now" }, { L"L", "sc.lyrics" }, { L"Q", "sc.queue" }, { L"T", "sc.mini" }, { L"Ctrl  F", "sc.search" }, { L"Ctrl  E", "sc.eq" }, { L"Ctrl  O", "sc.open" }, { L"F5", "sc.scan" }, { L"Esc", "sc.back" } };
    }
    void Key(UINT k, bool ctrl, bool shift, bool alt) override {
        if (alt) { if (k == VK_LEFT) Back(); return; }
        if (ctrl) switch (k) {
        case 'F': nowOpen = false; shell.ui.FocusText(MakeId("search"), true); return;
        case 'O': PickFiles(); return;
        case 'A': sel = { view.begin(), view.end() }; shell.needFrame = true; return;
        case 'E': EqDialog(); return;
        case VK_LEFT: Prev(); return;
        case VK_RIGHT: Next(true); return;
        case VK_UP: SetVolume(volume + 5); return;
        case VK_DOWN: SetVolume(volume - 5); return;
        default: return;
        }
        switch (k) {
        case VK_SPACE: Toggle(); break;
        case VK_LEFT: Seek(Time() - 5000); break;
        case VK_RIGHT: Seek(Time() + 5000); break;
        case 'M': Mute(); break;
        case 'S': Shuffle(); break;
        case 'R': CycleRepeat(); break;
        case 'Q': queueOpen = !queueOpen; break;
        case 'T': ToggleMini(); break;
        case 'N': if (cur.t) nowOpen = !nowOpen; break;
        case 'L': if (cur.t) { bool on = !(nowOpen && Settings::GetBool(L"lyrics", false)); Settings::SetBool(L"lyrics", on); nowOpen = on || nowOpen; } break;
        case VK_F5: lib.Scan(); break;
        case VK_F11: shell.ToggleFullscreen(); break;
        case VK_DELETE: if (at.page == Page::Playlist && !sel.empty() && search.empty()) RemoveFromPlaylist(-1); break;
        case VK_BACK: case VK_BROWSER_BACK: Back(); break;
        case VK_ESCAPE: if (shell.fullscreen) shell.ToggleFullscreen(); else if (queueOpen) queueOpen = false; else if (!sel.empty() && !nowOpen) sel.clear(); else Back(); break;
        }
        shell.needFrame = true;
    }
};
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    static Sonata app;
    return shell.Run(inst, show, &app);
}
