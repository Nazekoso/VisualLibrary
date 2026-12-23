#pragma once
// Video engine on libVLC 3 (LGPL). Commands that can block run on the engine's own thread.
#include "../../Shared/WindowsIntegration/Files.h"

struct libvlc_instance_t;
struct libvlc_media_player_t;
struct libvlc_event_t;

// Options fixed when the libVLC instance is created; changing them re-creates it before the next file.
struct EngineOptions {
    bool hardware = true;
    int subSize = 16;                 // freetype-rel-fontsize: lower is bigger
    uint32_t subColor = 0xFFFFFF;
    bool subBox = false;
    std::wstring lang;                // preferred track languages, e.g. "es,en"
    bool operator==(const EngineOptions&) const = default;
};

enum class PlayState { Idle, Opening, Playing, Paused, Stopped, Ended, Error };
struct Track { int id; std::wstring name; };
struct StreamInfo { int kind = 0; std::wstring codec, detail, language; };   // kind: 0 video, 1 audio, 2 text
enum class EngineEvent { State, Time, Length, Vout, Tracks, Ready };

class Engine {
public:
    void Init(const EngineOptions& o, HWND host);   // returns at once; EngineEvent::Ready follows
    void Shutdown();
    void Reconfigure(const EngineOptions& o);
    std::function<void(EngineEvent)> onEvent;       // called on libVLC threads

    void Open(const std::wstring& path, int64_t startMs, bool paused = false);
    void Stop();
    void Pause(bool p);
    void SeekMs(int64_t ms);
    void NextFrame();
    bool Snapshot(const std::wstring& pngPath);      // the frame on screen, at the video's own size

    bool Failed() const { return failed_; }         // libVLC could not start
    PlayState State() const { return state_; }
    int64_t TimeMs() const { return time_; }
    int64_t LengthMs() const { return length_; }
    bool HasVideo() const { return vout_ > 0; }
    bool Undecodable() const { return undecodable_; }   // libVLC reported a codec it cannot open
    std::wstring HwDecoder() const;

    void SetVolume(int v);
    void SetMuted(bool m);
    void SetRate(float r);

    enum class Kind { Audio, Video, Subtitle };
    std::vector<Track> Tracks(Kind k) const;
    int Current(Kind k) const;
    void Select(Kind k, int id);
    bool AddSubtitleFile(const std::wstring& path);
    void SetDelay(Kind k, int64_t us);

    // fill: the picture covers the view, cropping what does not fit. aspect: "" = as recorded, "16:9"...
    void SetPicture(const std::wstring& aspect, bool fill, int viewW, int viewH);
    bool DisplaySize(unsigned& w, unsigned& h) const;    // square pixels

    std::vector<Track> AudioDevices() const;             // id = position; names for the menu
    void SetAudioDevice(int index);                      // -1 = Windows default
    int Chapters() const;
    int Chapter() const;
    void SetChapter(int c);
    struct Mark { int64_t ms; std::wstring name; };
    std::vector<Mark> ChapterMarks() const;              // start of each chapter, for the seek bar
    // Picture adjustments; all 1 turns them off. brightness and contrast 0..2, saturation 0..3, gamma 0.01..10.
    void SetAdjust(float brightness, float contrast, float saturation, float gamma);
    std::vector<StreamInfo> Streams() const;

    void OnLog(int level, const char* module, const char* msg);
private:
    friend void VlcEvent(const libvlc_event_t*, void*);
    void Post(std::function<void()> fn);
    bool Create();
    void Geometry();
    bool Source(unsigned& w, unsigned& h, double& par) const;
    EngineOptions opts_;
    libvlc_instance_t* vlc_ = nullptr;
    libvlc_media_player_t* mp_ = nullptr;
    HWND host_ = nullptr;
    std::atomic<PlayState> state_{ PlayState::Idle };
    std::atomic<int64_t> time_{ 0 }, length_{ 0 };
    std::atomic<int> vout_{ 0 };
    std::atomic<bool> failed_{ false }, undecodable_{ false };
    std::atomic<int> volume_{ 100 };
    std::atomic<bool> muted_{ false };
    float rate_ = 1;
    std::wstring aspect_;
    bool fill_ = false;
    int vw_ = 0, vh_ = 0;
    mutable std::mutex mpMx_, logMx_;
    std::wstring hw_;
    std::thread thread_;
    std::mutex qMx_;
    std::condition_variable qCv_;
    std::deque<std::function<void()>> queue_;
    bool quit_ = false;
};

struct VideoMeta { int64_t ms = 0; int w = 0, h = 0; };
// Any thread with COM. Windows first, libVLC for formats Windows cannot read.
VideoMeta ReadVideoMeta(const std::wstring& path);
Pixels VideoThumbnail(const std::wstring& path, UINT size);
Pixels VideoFrameAt(const std::wstring& path, int64_t ms, UINT size);   // a picture near that moment, for the seek bar
void StopProbe();

bool IsVideoExt(const std::wstring& ext);
bool IsSubtitleExt(const std::wstring& ext);
const std::vector<std::wstring>& VideoExts();
