#include "Audio.h"
#include "../../Shared/CommonInfrastructure/Log.h"
#define MINIAUDIO_IMPLEMENTATION
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_ENGINE
#define MA_NO_NODE_GRAPH
#define MA_NO_RESOURCE_MANAGER
#define MA_ENABLE_ONLY_SPECIFIC_BACKENDS
#define MA_ENABLE_WASAPI
#pragma warning(push, 0)
#include <miniaudio.h>
#pragma warning(pop)

struct Player::Impl {
    static constexpr uint64_t kCap = 1 << 17;           // stereo frames; more than half a second at 192 kHz
    std::vector<float> ring = std::vector<float>(kCap * 2);
    std::atomic<uint64_t> w{ 0 }, r{ 0 };
    std::atomic<bool> paused{ true }, flush{ false }, lost{ false }, running{ false };
    float env = 0, vol = 0;                             // audio thread only
    std::vector<float> scope = std::vector<float>(8192);
    std::atomic<uint32_t> scopeAt{ 0 };

    ma_context ctx{}; bool ctxOk = false;
    ma_device dev{}; bool devOk = false;
    std::wstring wantId; bool wantExclusive = false;

    Mixer mix;
    struct Seg { uint64_t start; Mixer::Mark m; PlayItem item; };
    std::mutex segMx; std::deque<Seg> segs;
    uint64_t base = 0, announced = 0;                   // ring frame where the mixer's frame 0 sits
    PlayItem cur; std::optional<PlayItem> next;
    bool draining = false;
    double pausedAt = 0, retryAt = 0;

    std::thread t;
    std::mutex mx; std::condition_variable cv; std::deque<std::function<void()>> cmds; bool quit = false;

    static void Data(ma_device* d, void* out, const void*, ma_uint32 n) { ((Player*)d->pUserData)->p_->Fill((Player*)d->pUserData, (float*)out, n); }
    static void Notify(const ma_device_notification* n) {
        auto* p = ((Player*)n->pDevice->pUserData)->p_.get();
        if (n->type == ma_device_notification_type_rerouted || (n->type == ma_device_notification_type_stopped && p->running)) { p->lost = true; p->cv.notify_one(); }
    }
    void Fill(Player* pl, float* out, uint32_t n) {
        float step = 1.f / (dev.sampleRate * 0.008f), v = pl->volume_; v = v * v * v;   // the ear hears loudness roughly on a cube curve
        uint64_t rp = r.load(std::memory_order_relaxed), wp = w.load(std::memory_order_acquire);
        bool fl = flush, stop = paused || fl;
        uint32_t sc = scopeAt;
        for (uint32_t i = 0; i < n; ++i) {
            env = stop ? std::max(0.f, env - step) : std::min(1.f, env + step);
            vol += (v - vol) * 0.002f;
            float l = 0, rr = 0;
            if ((env > 0 || !stop) && rp < wp) { size_t k = (rp % kCap) * 2; l = ring[k] * env; rr = ring[k + 1] * env; ++rp; }
            scope[sc++ & 8191] = (l + rr) * 0.5f;
            out[i * 2] = std::clamp(l * vol, -1.f, 1.f); out[i * 2 + 1] = std::clamp(rr * vol, -1.f, 1.f);
        }
        scopeAt = sc;
        if (fl && (env <= 0 || rp >= wp)) { rp = wp; env = 0; r.store(rp, std::memory_order_release); flush = false; }
        else r.store(rp, std::memory_order_release);
    }
};

static double Now() { return GetTickCount64() / 1000.0; }

Player::Player() : p_(std::make_unique<Impl>()) {}
Player::~Player() { Shutdown(); }

void Player::Init(const std::wstring& device, bool exclusive) {
    p_->wantId = device; p_->wantExclusive = exclusive;
    p_->t = std::thread([this] { CoInitializeEx(nullptr, COINIT_MULTITHREADED); Loop(); CoUninitialize(); });
}
void Player::Shutdown() {
    if (!p_->t.joinable()) return;
    { std::lock_guard l(p_->mx); p_->quit = true; }
    p_->cv.notify_one(); p_->t.join();
}
void Player::Cmd(std::function<void()> f) { { std::lock_guard l(p_->mx); p_->cmds.push_back(std::move(f)); } p_->cv.notify_one(); }

// ---- Device ----------------------------------------------------------------

static std::wstring IdText(const ma_device_id& id) { return id.wasapi; }

std::vector<AudioDevice> Player::Devices() {
    std::vector<AudioDevice> v;
    ma_backend b = ma_backend_wasapi; ma_context c; ma_device_info* pi; ma_uint32 n;
    if (ma_context_init(&b, 1, nullptr, &c) != MA_SUCCESS) return v;
    if (ma_context_get_devices(&c, &pi, &n, nullptr, nullptr) == MA_SUCCESS)
        for (ma_uint32 i = 0; i < n; ++i) v.push_back({ IdText(pi[i].id), Utf8ToWide(pi[i].name) });
    ma_context_uninit(&c);
    return v;
}

void Player::CloseDevice() {
    p_->running = false;
    if (p_->devOk) { ma_device_uninit(&p_->dev); p_->devOk = false; }
    p_->flush = false; p_->env = 0;
}

bool Player::OpenDevice(int trackRate) {
    CloseDevice();
    p_->lost = false;
    if (!p_->ctxOk) { ma_backend b = ma_backend_wasapi; p_->ctxOk = ma_context_init(&b, 1, nullptr, &p_->ctx) == MA_SUCCESS; }
    if (!p_->ctxOk) return false;
    ma_device_id id{}; bool named = false;
    if (!p_->wantId.empty()) for (auto& d : Devices()) if (d.id == p_->wantId) { wcscpy_s(id.wasapi, d.id.c_str()); named = true; }   // a missing device falls back to the default one
    auto open = [&](bool ex, int rate) {
        ma_device_config c = ma_device_config_init(ma_device_type_playback);
        c.playback.pDeviceID = named ? &id : nullptr;
        c.playback.format = ma_format_f32; c.playback.channels = 2;
        c.playback.shareMode = ex ? ma_share_mode_exclusive : ma_share_mode_shared;
        c.sampleRate = rate; c.dataCallback = Impl::Data; c.notificationCallback = Impl::Notify; c.pUserData = this;
        c.periodSizeInMilliseconds = ex ? 10 : 0; c.noClip = MA_TRUE; c.noPreSilencedOutputBuffer = MA_TRUE;
        c.wasapi.usage = ma_wasapi_usage_default;
        return p_->devOk = ma_device_init(&p_->ctx, &c, &p_->dev) == MA_SUCCESS;
    };
    bool ex = false;
    if (p_->wantExclusive && trackRate > 0) {
        ex = open(true, trackRate);
        if (ex && (int)p_->dev.playback.internalSampleRate != trackRate) { int r = p_->dev.playback.internalSampleRate; ma_device_uninit(&p_->dev); ex = open(true, r); }
        if (!ex) Log("audio", "exclusive mode not available");
    }
    if (!ex) open(false, 0);
    if (p_->devOk && !ex && p_->dev.playback.internalSampleRate != p_->dev.sampleRate) { int r = p_->dev.playback.internalSampleRate; ma_device_uninit(&p_->dev); open(false, r); }
    exclusiveOn_ = ex && p_->devOk;
    hasDevice_ = p_->devOk;
    outRate_ = p_->devOk ? (int)p_->dev.sampleRate : 0;
    if (p_->devOk) p_->mix.SetRate((int)p_->dev.sampleRate); else Log("audio", "no output device");
    Fire(AudioEvent::Device);
    return p_->devOk;
}

// Empties what is waiting to sound, with a short fade.
void Player::Flush() {
    if (p_->devOk && p_->running) {
        p_->flush = true;
        for (int i = 0; i < 40 && p_->flush; ++i) Sleep(5);
    }
    if (p_->flush || !p_->running) { p_->flush = false; p_->r = p_->w.load(); }
    std::lock_guard l(p_->segMx);
    p_->segs.clear();
}

// ---- Commands ----------------------------------------------------------------

void Player::Run(const PlayItem& it, int64_t ms, bool paused) {
    Flush();
    p_->draining = false; p_->next.reset();
    p_->cur = it;
    if (!p_->devOk || p_->wantExclusive) {
        int rate = 0;
        if (p_->wantExclusive) if (auto d = OpenDecoder(it.path)) rate = d->rate;
        if (!p_->devOk || (rate && rate != outRate_)) if (!OpenDevice(rate)) { state_ = PlayState::Paused; p_->paused = true; Fire(AudioEvent::State, it.id); return; }
    }
    if (!p_->mix.Start(it, ms)) { state_ = PlayState::Stopped; p_->mix.Stop(); Log("audio", "cannot open track"); Fire(AudioEvent::Failed, it.id); return; }
    p_->base = p_->w; p_->announced = 0;
    p_->paused = paused; p_->pausedAt = Now();
    state_ = paused ? PlayState::Paused : PlayState::Playing;
    if (!paused && !p_->running) p_->running = ma_device_start(&p_->dev) == MA_SUCCESS;
    Fire(AudioEvent::State, it.id);
}
void Player::Play(const PlayItem& it, int64_t ms, bool paused) { Cmd([=, this] { Run(it, ms, paused); }); }
void Player::SetNext(std::optional<PlayItem> n) { Cmd([=, this] { p_->next = n; p_->mix.SetNext(n); if (n && p_->draining) p_->draining = false; }); }
void Player::Pause(bool on) {
    Cmd([=, this] {
        if (state_ == PlayState::Stopped) return;
        if (!on && !p_->devOk) { Run(p_->cur, PosMs(), false); return; }
        p_->paused = on; p_->pausedAt = Now();
        state_ = on ? PlayState::Paused : PlayState::Playing;
        if (!on && !p_->running) p_->running = ma_device_start(&p_->dev) == MA_SUCCESS;
        Fire(AudioEvent::State);
    });
}
void Player::Seek(int64_t ms) {
    Cmd([=, this] {
        if (state_ == PlayState::Stopped) return;
        PlayItem it = p_->cur; auto n = p_->next;
        { std::lock_guard l(p_->segMx); uint64_t r = p_->r; for (auto& s : p_->segs) if (s.start <= r) { it = s.item; } if (it.id != p_->cur.id) n = p_->cur; }
        Run(it, ms, state_ == PlayState::Paused);
        if (n) { p_->next = n; p_->mix.SetNext(n); }
    });
}
void Player::Stop() { Cmd([this] { Flush(); p_->mix.Stop(); p_->next.reset(); p_->draining = false; state_ = PlayState::Stopped; p_->paused = true; p_->pausedAt = Now(); Fire(AudioEvent::State); }); }
void Player::SetCrossfade(float s) { Cmd([=, this] { p_->mix.SetCrossfade(s); }); }
void Player::SetEq(bool on, const std::array<float, 10>& db) { Cmd([=, this] { p_->mix.SetEq(on, db); }); }
void Player::SetOutput(const std::wstring& device, bool exclusive) {
    Cmd([=, this] {
        if (p_->wantId == device && p_->wantExclusive == exclusive) return;
        p_->wantId = device; p_->wantExclusive = exclusive;
        p_->lost = true;
    });
}

// ---- Engine thread -------------------------------------------------------------

void Player::Loop() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    OpenDevice(0);
    std::vector<float> block(2048 * 2);
    for (;;) {
        std::deque<std::function<void()>> run;
        {
            std::unique_lock l(p_->mx);
            bool busy = state_ == PlayState::Playing;
            p_->cv.wait_for(l, std::chrono::milliseconds(busy ? 10 : 500), [&] { return p_->quit || !p_->cmds.empty() || p_->lost; });
            if (p_->quit) break;
            run.swap(p_->cmds);
        }
        for (auto& f : run) f();

        // The device disappeared, or Windows changed the default one: continue on the new one at the same point.
        if (p_->lost || (!p_->devOk && Now() > p_->retryAt)) {
            p_->retryAt = Now() + 3;
            int64_t at = PosMs(); PlayState s = state_;
            PlayItem it = p_->cur; auto n = p_->next;
            { std::lock_guard l(p_->segMx); uint64_t r = p_->r; for (auto& g : p_->segs) if (g.start <= r) it = g.item; if (it.id != p_->cur.id) n = p_->cur; }
            CloseDevice();
            p_->lost = false;
            if (OpenDevice(s != PlayState::Stopped && p_->wantExclusive ? p_->mix.info().rate : 0) && s != PlayState::Stopped) {
                Run(it, at, s == PlayState::Paused);
                if (n) { p_->next = n; p_->mix.SetNext(n); }
            } else if (s == PlayState::Playing) { state_ = PlayState::Paused; Fire(AudioEvent::State); }
        }

        if (p_->devOk && state_ != PlayState::Stopped) {
            uint64_t fill = (uint64_t)(outRate_ * 2 / 5);
            while (!p_->draining && p_->w - p_->r < fill && p_->mix.Active()) {
                int got = p_->mix.Render(block.data(), 2048);
                uint64_t w = p_->w;
                for (int i = 0; i < got; ++i) { size_t k = ((w + i) % Impl::kCap) * 2; p_->ring[k] = block[(size_t)i * 2]; p_->ring[k + 1] = block[(size_t)i * 2 + 1]; }
                for (auto& m : p_->mix.marks) {
                    if (m.failed) { p_->next.reset(); Fire(AudioEvent::Failed, m.id); continue; }
                    if (p_->next && p_->next->id == m.id) { p_->cur = *p_->next; p_->next.reset(); }
                    std::lock_guard l(p_->segMx);
                    p_->segs.push_back({ p_->base + (uint64_t)m.frame, m, p_->cur });
                }
                p_->mix.marks.clear();
                p_->w.store(w + got, std::memory_order_release);
                if (got < 2048) p_->draining = true;
            }
            uint64_t heard = 0;
            { std::lock_guard l(p_->segMx); uint64_t r = p_->r;
              for (auto& s : p_->segs) if (s.start <= r) heard = s.m.id;
              while (p_->segs.size() > 1 && p_->segs[1].start <= r) p_->segs.pop_front(); }
            if (heard && heard != p_->announced) { p_->announced = heard; Fire(AudioEvent::Track, heard); }
            if (p_->draining && p_->r >= p_->w && !p_->mix.Active()) {
                p_->draining = false; p_->paused = true; p_->pausedAt = Now();
                state_ = PlayState::Stopped;
                Fire(AudioEvent::Ended, p_->announced);
            }
        }
        // Quiet for a while: let the sound card sleep.
        if (p_->running && p_->paused && Now() - p_->pausedAt > 1.5) { p_->running = false; ma_device_stop(&p_->dev); }
    }
    CloseDevice();
    p_->mix.Stop();
    if (p_->ctxOk) ma_context_uninit(&p_->ctx);
}

int64_t Player::PosMs() {
    std::lock_guard l(p_->segMx);
    uint64_t r = p_->r; int64_t ms = 0; int rate = std::max(1, outRate_.load());
    for (auto& s : p_->segs) if (s.start <= r) { ms = s.m.srcMs + (int64_t)((r - s.start) * 1000 / rate); if (s.m.lenMs) ms = std::min(ms, s.m.lenMs); }
    return ms;
}
int64_t Player::LenMs() {
    std::lock_guard l(p_->segMx);
    uint64_t r = p_->r; int64_t ms = 0;
    for (auto& s : p_->segs) if (s.start <= r) ms = s.m.lenMs;
    return ms;
}
Mixer::Info Player::Info() { return p_->mix.info(); }   // shortcut: may already describe the next track for the last tenths of a second
void Player::Scope(float* mono, int n) { uint32_t e = p_->scopeAt; for (int i = 0; i < n; ++i) mono[i] = p_->scope[(e - n + i) & 8191]; }
