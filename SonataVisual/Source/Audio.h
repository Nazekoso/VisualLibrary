#pragma once
#include "../../Shared/CommonInfrastructure/Common.h"
#include "Dsp.h"
#include <optional>

// ---- Sources: every format becomes interleaved stereo float ------------------

struct Decoder {
    virtual ~Decoder() = default;
    int rate = 44100, channels = 2, bits = 0;
    int64_t frames = 0;                                 // 0 = unknown
    std::wstring codec;
    virtual int Read(float* stereo, int n) = 0;         // frames read; 0 at the end or on error
    virtual bool Seek(int64_t frame) = 0;
};
std::unique_ptr<Decoder> OpenDecoder(const std::wstring& path);
const std::vector<std::wstring>& AudioExts();
bool IsAudioExt(const std::wstring& ext);

// ---- Mixer: current track, next one, gapless joins, crossfade, equaliser -----

struct PlayItem { std::wstring path; float gain = 1; uint64_t id = 0; };

class Mixer {
public:
    struct Mark { int64_t frame; uint64_t id; int64_t srcMs, lenMs; bool failed = false; };   // from this output frame on, this track sounds
    struct Info { std::wstring codec; int rate = 0, channels = 0, bits = 0; };

    void SetRate(int out);                              // call Start again afterwards
    int Rate() const { return out_; }
    bool Start(const PlayItem& it, int64_t ms);
    void SetNext(std::optional<PlayItem> n);
    void SetCrossfade(float seconds) { fade_ = seconds; }
    void SetEq(bool on, const std::array<float, 10>& db) { eqOn_ = on; eqDb_ = db; eq_.Set(out_, on, db); }
    void Stop();
    int Render(float* stereo, int n);                   // fewer than n: nothing left to play
    bool Active() const { return cur_ != nullptr; }
    std::vector<Mark> marks;                            // new ones, taken by the player; frames count from Start
    Info info() const { return info_; }
private:
    struct Voice {
        std::unique_ptr<Decoder> d;
        Resampler rs;
        std::vector<float> pend; size_t at = 0;
        PlayItem item;
        int64_t made = 0, total = 0;                    // output frames; total 0 = unknown
        bool eof = false, hold = false;                 // hold: the converter goes on with the next track (no seam)
        std::vector<float> first;                       // source samples decoded while opening
        bool Fill();
        int Read(float* out, int n);
    };
    std::unique_ptr<Voice> Open(const PlayItem& it, int64_t ms);
    void Announce(const Voice& v, int64_t frame, int64_t ms);
    std::unique_ptr<Voice> cur_, in_, pre_;
    std::optional<PlayItem> next_;
    Equalizer eq_; bool eqOn_ = false; std::array<float, 10> eqDb_{};
    int out_ = 48000;
    float fade_ = 0;
    int64_t made_ = 0, fadePos_ = 0, fadeLen_ = 0;
    Info info_;
    std::vector<float> tmp_;
};

// ---- Player: output device, decoding thread, commands --------------------------

enum class PlayState { Stopped, Playing, Paused };
enum class AudioEvent { Track, State, Ended, Failed, Device };
struct AudioDevice { std::wstring id, name; };

class Player {
public:
    Player(); ~Player();
    std::function<void(AudioEvent, uint64_t id)> onEvent;   // from the engine thread
    void Init(const std::wstring& device, bool exclusive);
    void Shutdown();
    void Play(const PlayItem& it, int64_t ms = 0, bool paused = false);
    void SetNext(std::optional<PlayItem> n);
    void Pause(bool on);
    void Seek(int64_t ms);
    void Stop();
    void SetVolume(float v) { volume_ = v; }            // 0..1, perceptual curve applied inside
    void SetCrossfade(float s);
    void SetEq(bool on, const std::array<float, 10>& db);
    void SetOutput(const std::wstring& device, bool exclusive);
    std::vector<AudioDevice> Devices();

    PlayState State() const { return state_; }
    int64_t PosMs();
    int64_t LenMs();
    bool HasDevice() const { return hasDevice_; }
    bool ExclusiveActive() const { return exclusiveOn_; }
    int OutRate() const { return outRate_; }
    Mixer::Info Info();
    void Scope(float* mono, int n);                     // the last samples heard
private:
    struct Impl;
    std::unique_ptr<Impl> p_;
    void Cmd(std::function<void()> f);
    void Loop();
    void Run(const PlayItem& it, int64_t ms, bool paused);
    bool OpenDevice(int trackRate);
    void CloseDevice();
    void Flush();
    void Fire(AudioEvent e, uint64_t id = 0) { if (onEvent) onEvent(e, id); }
    std::atomic<PlayState> state_{ PlayState::Stopped };
    std::atomic<float> volume_{ 1 };
    std::atomic<bool> hasDevice_{ false }, exclusiveOn_{ false };
    std::atomic<int> outRate_{ 0 };
};
