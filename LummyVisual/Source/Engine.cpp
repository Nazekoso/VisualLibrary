#include "Engine.h"
#include "../../Shared/CommonInfrastructure/Log.h"
#include <vlc/vlc.h>
#include <propsys.h>
#include <propkey.h>
#include <propvarutil.h>
#include <shlwapi.h>
#include <cstdarg>

void VlcEvent(const libvlc_event_t* e, void* data);

namespace {
std::string U8(const std::wstring& w) { return WideToUtf8(w); }

void LogCb(void* data, int level, const libvlc_log_t* ctx, const char* fmt, va_list args) {
    char buf[1024];
    vsnprintf(buf, sizeof(buf), fmt, args);
    const char *module = nullptr, *file = nullptr; unsigned line = 0;
    libvlc_log_get_context(ctx, &module, &file, &line);
    static_cast<Engine*>(data)->OnLog(level, module, buf);
}

std::vector<Track> ToTracks(libvlc_track_description_t* d) {
    std::vector<Track> v;
    for (auto* p = d; p; p = p->p_next) v.push_back({ p->i_id, Utf8ToWide(p->psz_name ? p->psz_name : "") });
    if (d) libvlc_track_description_list_release(d);
    return v;
}
bool Ratio(const std::wstring& s, double& r) {
    double a = 0, b = 0;
    if (swscanf_s(s.c_str(), L"%lf:%lf", &a, &b) != 2 || a <= 0 || b <= 0) return false;
    r = a / b;
    return true;
}
}

bool Engine::Create() {
    std::vector<std::string> a = {
        "--no-video-title-show", "--no-osd", "--no-snapshot-preview", "--no-lua", "--no-metadata-network-access",
        std::string("--avcodec-hw=") + (opts_.hardware ? "any" : "none"),
        "--freetype-rel-fontsize=" + std::to_string(opts_.subSize), "--freetype-color=" + std::to_string(opts_.subColor),
        "--freetype-outline-thickness=" + std::to_string(opts_.subBox ? 0 : 4), "--freetype-background-opacity=" + std::to_string(opts_.subBox ? 150 : 0),
    };
    if (!opts_.lang.empty()) { a.push_back("--sub-language=" + U8(opts_.lang)); a.push_back("--audio-language=" + U8(opts_.lang)); }
    std::vector<const char*> argv;
    for (auto& s : a) argv.push_back(s.c_str());
    vlc_ = libvlc_new((int)argv.size(), argv.data());
    if (!vlc_) return false;
    libvlc_set_app_id(vlc_, "LummyVisual", "1", "LummyVisual");
    libvlc_set_user_agent(vlc_, "Lummy Visual", "LummyVisual");
    libvlc_log_set(vlc_, LogCb, this);
    mp_ = libvlc_media_player_new(vlc_);
    if (!mp_) { libvlc_release(vlc_); vlc_ = nullptr; return false; }
    // Pointer and keys belong to the application window, never to libVLC's own.
    libvlc_video_set_mouse_input(mp_, 0);
    libvlc_video_set_key_input(mp_, 0);
    libvlc_media_player_set_hwnd(mp_, host_);
    auto* em = libvlc_media_player_event_manager(mp_);
    for (auto e : { libvlc_MediaPlayerOpening, libvlc_MediaPlayerPlaying, libvlc_MediaPlayerPaused, libvlc_MediaPlayerStopped, libvlc_MediaPlayerEndReached,
                    libvlc_MediaPlayerEncounteredError, libvlc_MediaPlayerTimeChanged, libvlc_MediaPlayerLengthChanged, libvlc_MediaPlayerVout,
                    libvlc_MediaPlayerESAdded, libvlc_MediaPlayerESDeleted, libvlc_MediaPlayerESSelected })
        libvlc_event_attach(em, e, VlcEvent, this);
    return true;
}

void Engine::Init(const EngineOptions& o, HWND host) {
    opts_ = o; host_ = host;
    thread_ = std::thread([this] {
        for (;;) {
            std::function<void()> fn;
            {
                std::unique_lock l(qMx_);
                qCv_.wait(l, [this] { return quit_ || !queue_.empty(); });
                if (queue_.empty()) return;
                fn = std::move(queue_.front()); queue_.pop_front();
            }
            fn();
        }
    });
    Post([this] {
        std::lock_guard l(mpMx_);
        failed_ = !Create();
        if (failed_) Log("vlc", "libvlc_new failed");
        if (onEvent) onEvent(EngineEvent::Ready);
    });
}

void Engine::Shutdown() {
    if (!thread_.joinable()) return;
    onEvent = nullptr;
    Post([this] {
        if (mp_) libvlc_media_player_stop(mp_);
        std::lock_guard l(mpMx_);
        if (mp_) libvlc_media_player_release(mp_);
        if (vlc_) libvlc_release(vlc_);
        mp_ = nullptr; vlc_ = nullptr;
    });
    { std::lock_guard l(qMx_); quit_ = true; }
    qCv_.notify_all();
    thread_.join();
}

void Engine::Reconfigure(const EngineOptions& o) {
    Post([this, o] {
        if (o == opts_) return;
        if (mp_) libvlc_media_player_stop(mp_);
        std::lock_guard l(mpMx_);
        if (mp_) libvlc_media_player_release(mp_);
        if (vlc_) libvlc_release(vlc_);
        mp_ = nullptr; vlc_ = nullptr;
        opts_ = o; vout_ = 0; state_ = PlayState::Idle;
        failed_ = !Create();
    });
}

void Engine::Post(std::function<void()> fn) {
    { std::lock_guard l(qMx_); queue_.push_back(std::move(fn)); }
    qCv_.notify_one();
}

void VlcEvent(const libvlc_event_t* e, void* data) {
    // On a libVLC thread: record state only, never call libVLC back.
    auto* s = static_cast<Engine*>(data);
    EngineEvent ev = EngineEvent::State;
    switch (e->type) {
    case libvlc_MediaPlayerOpening: s->state_ = PlayState::Opening; break;
    case libvlc_MediaPlayerPlaying: s->state_ = PlayState::Playing; break;
    case libvlc_MediaPlayerPaused: s->state_ = PlayState::Paused; break;
    case libvlc_MediaPlayerStopped: if (s->state_ != PlayState::Ended && s->state_ != PlayState::Error) s->state_ = PlayState::Stopped; break;
    case libvlc_MediaPlayerEndReached: s->state_ = PlayState::Ended; break;
    case libvlc_MediaPlayerEncounteredError: s->state_ = PlayState::Error; break;
    case libvlc_MediaPlayerTimeChanged: s->time_ = e->u.media_player_time_changed.new_time; ev = EngineEvent::Time; break;
    case libvlc_MediaPlayerLengthChanged: s->length_ = e->u.media_player_length_changed.new_length; ev = EngineEvent::Length; break;
    case libvlc_MediaPlayerVout: s->vout_ = e->u.media_player_vout.new_count; ev = EngineEvent::Vout; break;
    default: ev = EngineEvent::Tracks; break;
    }
    if (s->onEvent) s->onEvent(ev);
}

void Engine::OnLog(int level, const char* module, const char* msg) {
    if (const char* u = strstr(msg, "Using D3D11VA")) { std::lock_guard l(logMx_); hw_ = L"D3D11VA"; (void)u; }
    else if (strstr(msg, "Using DXVA2")) { std::lock_guard l(logMx_); hw_ = L"DXVA2"; }
    if (level >= LIBVLC_ERROR) {
        if (strstr(msg, "could not decode") || strstr(msg, "cannot decode") || strstr(msg, "no suitable decoder")) undecodable_ = true;
        // Only the module: messages can contain file names.
        static std::atomic<int> n{ 0 };
        if (n++ < 200) Log("vlc", std::string("error in ") + (module ? module : "?"));
    }
}

std::wstring Engine::HwDecoder() const { std::lock_guard l(logMx_); return hw_; }

void Engine::Open(const std::wstring& path, int64_t startMs, bool paused) {
    time_ = startMs; length_ = 0; vout_ = 0; undecodable_ = false;
    state_ = PlayState::Opening;
    { std::lock_guard l(logMx_); hw_.clear(); }
    Post([this, path, startMs, paused] {
        if (!mp_) { state_ = PlayState::Error; if (onEvent) onEvent(EngineEvent::State); return; }
        libvlc_media_player_stop(mp_);
        libvlc_media_t* m = libvlc_media_new_path(vlc_, U8(path).c_str());
        if (!m) { state_ = PlayState::Error; if (onEvent) onEvent(EngineEvent::State); return; }
        if (startMs > 0) libvlc_media_add_option(m, (":start-time=" + std::to_string(startMs / 1000.0)).c_str());
        if (paused) libvlc_media_add_option(m, ":start-paused");
        std::lock_guard l(mpMx_);
        state_ = PlayState::Opening;
        libvlc_media_player_set_media(mp_, m);
        libvlc_media_release(m);
        libvlc_audio_set_volume(mp_, volume_);
        libvlc_audio_set_mute(mp_, muted_);
        libvlc_media_player_set_rate(mp_, rate_);
        if (libvlc_media_player_play(mp_) != 0) { state_ = PlayState::Error; if (onEvent) onEvent(EngineEvent::State); }
    });
}
void Engine::Stop() { state_ = PlayState::Stopped; Post([this] { if (mp_) libvlc_media_player_stop(mp_); }); }

#define MP std::lock_guard mpl_(mpMx_); if (!mp_)
void Engine::Pause(bool p) { MP return; libvlc_media_player_set_pause(mp_, p ? 1 : 0); }
void Engine::SeekMs(int64_t ms) {
    ms = std::max<int64_t>(0, ms);
    if (length_ > 0) ms = std::min<int64_t>(ms, std::max<int64_t>(0, length_ - 200));
    time_ = ms;
    MP return;
    libvlc_media_player_set_time(mp_, ms);
}
void Engine::NextFrame() { MP return; libvlc_media_player_next_frame(mp_); }
bool Engine::Snapshot(const std::wstring& p) { MP return false; return libvlc_video_take_snapshot(mp_, 0, U8(p).c_str(), 0, 0) == 0; }
void Engine::SetVolume(int v) { volume_ = std::clamp(v, 0, 100); MP return; libvlc_audio_set_volume(mp_, volume_); }
void Engine::SetMuted(bool m) { muted_ = m; MP return; libvlc_audio_set_mute(mp_, m ? 1 : 0); }
void Engine::SetRate(float r) { rate_ = r; MP return; libvlc_media_player_set_rate(mp_, r); }

std::vector<Track> Engine::Tracks(Kind k) const {
    MP return {};
    return ToTracks(k == Kind::Audio ? libvlc_audio_get_track_description(mp_) : k == Kind::Video ? libvlc_video_get_track_description(mp_) : libvlc_video_get_spu_description(mp_));
}
int Engine::Current(Kind k) const { MP return -1; return k == Kind::Audio ? libvlc_audio_get_track(mp_) : k == Kind::Video ? libvlc_video_get_track(mp_) : libvlc_video_get_spu(mp_); }
void Engine::Select(Kind k, int id) { MP return; k == Kind::Audio ? libvlc_audio_set_track(mp_, id) : k == Kind::Video ? libvlc_video_set_track(mp_, id) : libvlc_video_set_spu(mp_, id); }
bool Engine::AddSubtitleFile(const std::wstring& path) {
    wchar_t url[4096]; DWORD n = 4096;
    if (FAILED(UrlCreateFromPathW(path.c_str(), url, &n, 0))) return false;
    MP return false;
    return libvlc_media_player_add_slave(mp_, libvlc_media_slave_type_subtitle, U8(url).c_str(), true) == 0;
}
void Engine::SetDelay(Kind k, int64_t us) { MP return; if (k == Kind::Audio) libvlc_audio_set_delay(mp_, us); else libvlc_video_set_spu_delay(mp_, us); }

void Engine::SetPicture(const std::wstring& a, bool fill, int w, int h) { MP return; aspect_ = a; fill_ = fill; vw_ = w; vh_ = h; Geometry(); }

bool Engine::Source(unsigned& w, unsigned& h, double& par) const {
    w = h = 0; par = 1;
    if (libvlc_video_get_size(mp_, 0, &w, &h) != 0 || !w || !h) return false;
    bool turned = false;
    if (libvlc_media_t* m = libvlc_media_player_get_media(mp_)) {
        libvlc_media_track_t** tr = nullptr;
        unsigned n = libvlc_media_tracks_get(m, &tr);
        for (unsigned i = 0; i < n; ++i) if (tr[i]->i_type == libvlc_track_video) {
            if (tr[i]->video->i_sar_num && tr[i]->video->i_sar_den) par = (double)tr[i]->video->i_sar_num / tr[i]->video->i_sar_den;
            turned = tr[i]->video->i_orientation >= libvlc_video_orient_left_top;   // phone videos stored sideways
            break;
        }
        if (n) libvlc_media_tracks_release(tr, n);
        libvlc_media_release(m);
    }
    if (turned) { std::swap(w, h); par = 1 / par; }
    double forced = 0;
    if (Ratio(aspect_, forced)) par = forced * h / w;
    return true;
}
bool Engine::DisplaySize(unsigned& w, unsigned& h) const {
    MP return false;
    double par = 1;
    if (!Source(w, h, par)) return false;
    w = (unsigned)std::lround(w * par);
    return w > 0;
}
void Engine::Geometry() {
    libvlc_video_set_aspect_ratio(mp_, aspect_.empty() ? nullptr : U8(aspect_).c_str());
    float scale = 0;
    unsigned w = 0, h = 0; double par = 1;
    // Fill uses libVLC's zoom: the window clips the overflow evenly on both sides.
    if (fill_ && vw_ > 0 && vh_ > 0 && Source(w, h, par)) scale = (float)(std::max(vw_ / (w * par), (double)vh_ / h) * 1.002);
    libvlc_video_set_scale(mp_, scale);
}

std::vector<Track> Engine::AudioDevices() const {
    std::vector<Track> v;
    MP return v;
    auto* list = libvlc_audio_output_device_enum(mp_);
    int i = 0;
    for (auto* d = list; d; d = d->p_next, ++i) if (d->psz_device && *d->psz_device) v.push_back({ i, Utf8ToWide(d->psz_description ? d->psz_description : "") });
    if (list) libvlc_audio_output_device_list_release(list);
    return v;
}
void Engine::SetAudioDevice(int index) {
    MP return;
    auto* list = libvlc_audio_output_device_enum(mp_);
    std::string id;
    int i = 0;
    for (auto* d = list; d; d = d->p_next, ++i) if (i == index && d->psz_device) id = d->psz_device;
    if (list) libvlc_audio_output_device_list_release(list);
    libvlc_audio_output_device_set(mp_, nullptr, id.c_str());
}
int Engine::Chapters() const { MP return 0; return std::max(0, libvlc_media_player_get_chapter_count(mp_)); }
int Engine::Chapter() const { MP return -1; return libvlc_media_player_get_chapter(mp_); }
void Engine::SetChapter(int c) { MP return; libvlc_media_player_set_chapter(mp_, c); }
std::vector<Engine::Mark> Engine::ChapterMarks() const {
    std::vector<Mark> v;
    MP return v;
    libvlc_chapter_description_t** list = nullptr;
    int n = libvlc_media_player_get_full_chapter_descriptions(mp_, -1, &list);
    for (int i = 0; i < n; ++i) v.push_back({ list[i]->i_time_offset, Utf8ToWide(list[i]->psz_name ? list[i]->psz_name : "") });
    if (list) libvlc_chapter_descriptions_release(list, (unsigned)std::max(0, n));
    return v;
}
void Engine::SetAdjust(float b, float c, float s, float gm) {
    MP return;
    bool on = b != 1 || c != 1 || s != 1 || gm != 1;
    libvlc_video_set_adjust_int(mp_, libvlc_adjust_Enable, on);
    if (!on) return;
    libvlc_video_set_adjust_float(mp_, libvlc_adjust_Brightness, b);
    libvlc_video_set_adjust_float(mp_, libvlc_adjust_Contrast, c);
    libvlc_video_set_adjust_float(mp_, libvlc_adjust_Saturation, s);
    libvlc_video_set_adjust_float(mp_, libvlc_adjust_Gamma, gm);
}

std::vector<StreamInfo> Engine::Streams() const {
    std::vector<StreamInfo> v;
    MP return v;
    libvlc_media_t* m = libvlc_media_player_get_media(mp_);
    if (!m) return v;
    libvlc_media_track_t** tr = nullptr;
    unsigned n = libvlc_media_tracks_get(m, &tr);
    for (unsigned i = 0; i < n; ++i) {
        auto* t = tr[i];
        StreamInfo s;
        const char* d = libvlc_media_get_codec_description(t->i_type, t->i_codec);
        s.codec = Utf8ToWide(d ? d : "");
        wchar_t b[128] = L"";
        if (t->i_type == libvlc_track_video && t->video) {
            double fps = t->video->i_frame_rate_den ? (double)t->video->i_frame_rate_num / t->video->i_frame_rate_den : 0;
            swprintf_s(b, fps > 0 ? L"%u × %u · %.4g fps" : L"%u × %u", t->video->i_width, t->video->i_height, fps);
        } else if (t->i_type == libvlc_track_audio && t->audio) {
            s.kind = 1;
            swprintf_s(b, L"%u ch · %.4g kHz", t->audio->i_channels, t->audio->i_rate / 1000.0);
        } else s.kind = 2;
        s.detail = b;
        if (t->i_bitrate) s.detail += L" · " + std::to_wstring(t->i_bitrate / 1000) + L" kb/s";
        if (t->psz_language && strcmp(t->psz_language, "und")) s.language = Utf8ToWide(t->psz_language);
        if (t->psz_description && *t->psz_description) s.language += (s.language.empty() ? L"" : L" · ") + Utf8ToWide(t->psz_description);
        v.push_back(std::move(s));
    }
    if (tr) libvlc_media_tracks_release(tr, n);
    libvlc_media_release(m);
    return v;
}

// ---- Library probe ---------------------------------------------------------

namespace {
std::mutex g_probeMx;
libvlc_instance_t* g_probe = nullptr;
bool g_probeStop = false;

libvlc_instance_t* Probe() {
    if (!g_probe && !g_probeStop) {
        const char* a[] = { "--no-audio", "--no-spu", "--no-osd", "--no-lua", "--avcodec-hw=none", "--quiet", "--no-metadata-network-access" };
        g_probe = libvlc_new(7, a);
    }
    return g_probe;
}
struct Grab { std::vector<uint8_t> px; UINT w, h; std::mutex mx; std::condition_variable cv; int frames = 0; };
}

void StopProbe() { std::lock_guard l(g_probeMx); g_probeStop = true; if (g_probe) { libvlc_release(g_probe); g_probe = nullptr; } }

VideoMeta ReadVideoMeta(const std::wstring& path) {
    VideoMeta m;
    ComPtr<IPropertyStore> ps;
    if (SUCCEEDED(SHGetPropertyStoreFromParsingName(path.c_str(), nullptr, GPS_DEFAULT, IID_PPV_ARGS(&ps)))) {
        auto num = [&](const PROPERTYKEY& k) { PROPVARIANT v; PropVariantInit(&v); ULONGLONG u = 0; if (SUCCEEDED(ps->GetValue(k, &v)) && v.vt != VT_EMPTY) PropVariantToUInt64(v, &u); PropVariantClear(&v); return u; };
        m.ms = (int64_t)(num(PKEY_Media_Duration) / 10000);
        m.w = (int)num(PKEY_Video_FrameWidth); m.h = (int)num(PKEY_Video_FrameHeight);
    }
    if (m.ms > 0 && m.w > 0) return m;
    std::lock_guard l(g_probeMx);
    libvlc_instance_t* vlc = Probe();
    if (!vlc) return m;
    libvlc_media_t* md = libvlc_media_new_path(vlc, U8(path).c_str());
    if (!md) return m;
    if (libvlc_media_parse_with_options(md, libvlc_media_parse_local, 4000) == 0)
        for (int i = 0; i < 90 && libvlc_media_get_parsed_status(md) == 0; ++i) Sleep(50);
    if (int64_t d = libvlc_media_get_duration(md); d > 0) m.ms = d;
    libvlc_media_track_t** tr = nullptr;
    unsigned n = libvlc_media_tracks_get(md, &tr);
    for (unsigned i = 0; i < n; ++i) if (tr[i]->i_type == libvlc_track_video && tr[i]->video) { m.w = tr[i]->video->i_width; m.h = tr[i]->video->i_height; }
    if (n) libvlc_media_tracks_release(tr, n);
    libvlc_media_release(md);
    return m;
}

static Pixels GrabFrame(const std::wstring& path, int64_t atMs, UINT size);
Pixels VideoThumbnail(const std::wstring& path, UINT size) {
    Pixels p = ShellThumbnail(path, size);
    return p ? p : GrabFrame(path, -1, size);
}
Pixels VideoFrameAt(const std::wstring& path, int64_t ms, UINT size) { return GrabFrame(path, std::max<int64_t>(0, ms), size); }

// atMs < 0: at 15 % of the video, the usual cover of a file.
static Pixels GrabFrame(const std::wstring& path, int64_t atMs, UINT size) {
    Pixels p;
    std::lock_guard l(g_probeMx);
    libvlc_instance_t* vlc = Probe();
    libvlc_media_t* md = vlc ? libvlc_media_new_path(vlc, U8(path).c_str()) : nullptr;
    if (!md) return p;
    libvlc_media_parse_with_options(md, libvlc_media_parse_local, 3000);
    for (int i = 0; i < 70 && libvlc_media_get_parsed_status(md) == 0; ++i) Sleep(50);
    int64_t len = libvlc_media_get_duration(md);
    UINT vw = 0, vh = 0;
    libvlc_media_track_t** tr = nullptr;
    unsigned n = libvlc_media_tracks_get(md, &tr);
    for (unsigned i = 0; i < n; ++i) if (tr[i]->i_type == libvlc_track_video && tr[i]->video) { vw = tr[i]->video->i_width; vh = tr[i]->video->i_height; }
    if (n) libvlc_media_tracks_release(tr, n);
    if (vw && vh) {
        Grab g;
        double k = std::min(1.0, (double)size / std::max(vw, vh));
        g.w = std::max(2u, (UINT)(vw * k)) & ~1u; g.h = std::max(2u, (UINT)(vh * k)) & ~1u;
        g.px.resize((size_t)g.w * g.h * 4);
        libvlc_media_add_option(md, (":start-time=" + std::to_string(atMs >= 0 ? atMs / 1000.0 : len > 0 ? len * 0.15 / 1000 : 0)).c_str());
        libvlc_media_player_t* mp = libvlc_media_player_new_from_media(md);
        libvlc_video_set_callbacks(mp,
            [](void* o, void** planes) -> void* { auto* q = (Grab*)o; q->mx.lock(); planes[0] = q->px.data(); return nullptr; },
            [](void* o, void*, void* const*) { ((Grab*)o)->mx.unlock(); },
            [](void* o, void*) { auto* q = (Grab*)o; { std::lock_guard g2(q->mx); ++q->frames; } q->cv.notify_all(); }, &g);
        libvlc_video_set_format(mp, "RV32", g.w, g.h, g.w * 4);
        libvlc_media_player_play(mp);
        bool ok;
        { std::unique_lock u(g.mx); ok = g.cv.wait_for(u, std::chrono::seconds(4), [&] { return g.frames >= 2; }) || g.frames > 0; }
        libvlc_media_player_stop(mp);
        libvlc_media_player_release(mp);
        if (ok) { p.w = g.w; p.h = g.h; p.px = std::move(g.px); for (size_t i = 3; i < p.px.size(); i += 4) p.px[i] = 255; }
    }
    libvlc_media_release(md);
    return p;
}

const std::vector<std::wstring>& VideoExts() {
    static const std::vector<std::wstring> v = { L"mp4", L"m4v", L"mkv", L"webm", L"mov", L"avi", L"wmv", L"asf", L"flv", L"f4v", L"mpg", L"mpeg", L"mpe", L"m2v", L"mpv",
        L"ts", L"m2ts", L"mts", L"vob", L"3gp", L"3g2", L"ogv", L"ogm", L"divx", L"rm", L"rmvb", L"mxf", L"dv", L"nut", L"y4m" };
    return v;
}
bool IsVideoExt(const std::wstring& e) { return std::find(VideoExts().begin(), VideoExts().end(), e) != VideoExts().end(); }
bool IsSubtitleExt(const std::wstring& e) { for (auto x : { L"srt", L"ass", L"ssa", L"vtt", L"sub", L"smi", L"ttml", L"stl" }) if (e == x) return true; return false; }
