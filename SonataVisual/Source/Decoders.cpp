#include "Audio.h"
#include "../../Shared/CommonInfrastructure/Log.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <propvarutil.h>
#define OV_EXCLUDE_STATIC_CALLBACKS
#include <vorbis/vorbisfile.h>
#include <opusfile.h>
#include <miniaudio.h>

namespace {
// `vorbis`: order FL C FR RL RR LFE; otherwise Windows order FL FR C LFE BL BR SL SR.
void Downmix(const float* in, int ch, int n, float* out, bool vorbis = false) {
    if (ch == 1) { for (int i = 0; i < n; ++i) out[i * 2] = out[i * 2 + 1] = in[i]; return; }
    if (ch == 2) { std::copy(in, in + (size_t)n * 2, out); return; }
    int L = 0, R = 1, C = 2, S = 4;
    if (vorbis && ch != 4) { C = 1; R = 2; S = 3; }
    if (ch == 4) { C = -1; S = 2; } else if (ch == 5) S = 3;
    const float k = 0.7071f, norm = 1 / (1 + k + k);
    for (int i = 0; i < n; ++i, in += ch) {
        float c = C >= 0 ? in[C] * k : 0;
        out[i * 2] = (in[L] + c + (S < ch ? in[S] * k : 0)) * norm;
        out[i * 2 + 1] = (in[R] + c + (S + 1 < ch ? in[S + 1] * k : 0)) * norm;
    }
}

// MP3, FLAC, WAV, AIFF
struct MaSource : Decoder {
    ma_decoder d{}; bool ok = false;
    bool Open(const std::wstring& path, const std::wstring& ext) {
        ma_decoder_config c = ma_decoder_config_init(ma_format_f32, 2, 0);
        c.encodingFormat = ext == L"mp3" ? ma_encoding_format_mp3 : ext == L"flac" ? ma_encoding_format_flac : ext == L"wav" || ext == L"aif" || ext == L"aiff" || ext == L"aifc" ? ma_encoding_format_wav : ma_encoding_format_unknown;
        if (ma_decoder_init_file_w(path.c_str(), &c, &d) != MA_SUCCESS) return false;
        ok = true;
        rate = (int)d.outputSampleRate;
        ma_format f; ma_uint32 ch, sr;
        if (ma_data_source_get_data_format(d.pBackend, &f, &ch, &sr, nullptr, 0) == MA_SUCCESS) channels = (int)ch;
        ma_uint64 len = 0;
        if (ma_decoder_get_length_in_pcm_frames(&d, &len) == MA_SUCCESS) frames = (int64_t)len;
        codec = ext == L"mp3" ? L"MP3" : ext == L"flac" ? L"FLAC" : ext == L"wav" ? L"WAV" : L"AIFF";
        return rate > 0;
    }
    ~MaSource() override { if (ok) ma_decoder_uninit(&d); }
    int Read(float* o, int n) override { ma_uint64 r = 0; ma_decoder_read_pcm_frames(&d, o, n, &r); return (int)r; }
    bool Seek(int64_t f) override { return ma_decoder_seek_to_pcm_frame(&d, (ma_uint64)f) == MA_SUCCESS; }
};

struct VorbisSource : Decoder {
    OggVorbis_File f{}; bool ok = false;
    bool Open(const std::wstring& path) {
        FILE* h = nullptr;
        if (_wfopen_s(&h, path.c_str(), L"rb") || !h) return false;
        ov_callbacks cb{ [](void* p, size_t s, size_t n, void* u) { return fread(p, s, n, (FILE*)u); }, [](void* u, ogg_int64_t o, int w) { return _fseeki64((FILE*)u, o, w); },
                         [](void* u) { return fclose((FILE*)u); }, [](void* u) { return (long)_ftelli64((FILE*)u); } };   // shortcut: 32-bit tell, Vorbis files over 2 GB
        if (ov_open_callbacks(h, &f, nullptr, 0, cb) != 0) { fclose(h); return false; }
        ok = true;
        vorbis_info* i = ov_info(&f, -1);
        rate = i->rate; channels = i->channels; codec = L"Vorbis";
        frames = std::max<int64_t>(0, ov_pcm_total(&f, -1));
        return true;
    }
    ~VorbisSource() override { if (ok) ov_clear(&f); }
    int Read(float* o, int n) override {
        for (int tries = 0; tries < 64; ++tries) {
            float** pcm; int sec;
            long r = ov_read_float(&f, &pcm, n, &sec);
            if (r == OV_HOLE) continue;                 // damaged page: go on with the next one
            if (r <= 0) return 0;
            int ch = ov_info(&f, -1)->channels;
            t.resize((size_t)r * ch);
            for (int c = 0; c < ch; ++c) for (int i = 0; i < r; ++i) t[(size_t)i * ch + c] = pcm[c][i];
            Downmix(t.data(), ch, r, o, true);
            return r;
        }
        return 0;
    }
    bool Seek(int64_t p) override { return ov_pcm_seek(&f, p) == 0; }
    std::vector<float> t;
};

struct OpusSource : Decoder {
    OggOpusFile* f = nullptr;
    bool Open(const std::wstring& path) {
        f = op_open_file(WideToUtf8(path).c_str(), nullptr);
        if (!f) return false;
        rate = 48000; channels = op_channel_count(f, -1); codec = L"Opus";
        op_set_gain_offset(f, OP_ABSOLUTE_GAIN, 0);     // volume tags are applied by the player
        frames = std::max<int64_t>(0, op_pcm_total(f, -1));
        return true;
    }
    ~OpusSource() override { if (f) op_free(f); }
    int Read(float* o, int n) override { int r; int k = 0; do r = op_read_float_stereo(f, o, n * 2); while (r == OP_HOLE && ++k < 64); return std::max(0, r); }
    bool Seek(int64_t p) override { return op_pcm_seek(f, p) == 0; }
};

// AAC, ALAC (M4A) and WMA with the decoders that Windows includes.
struct MfSource : Decoder {
    ComPtr<IMFSourceReader> r;
    std::vector<float> buf; size_t at = 0;
    int64_t want = -1, drop = 0, prime = 0, pos = 0;    // prime: silence the AAC encoder adds at the start
    bool pcm16 = false; int ch = 2;
    static constexpr DWORD kS = (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM;
    bool Open(const std::wstring& path) {
        static bool started = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
        if (!started || FAILED(MFCreateSourceReaderFromURL(path.c_str(), nullptr, &r))) return false;
        r->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
        if (FAILED(r->SetStreamSelection(kS, TRUE))) return false;
        ComPtr<IMFMediaType> nat;
        if (FAILED(r->GetNativeMediaType(kS, 0, &nat))) return false;
        GUID sub{}; nat->GetGUID(MF_MT_SUBTYPE, &sub);
        codec = sub == MFAudioFormat_AAC ? L"AAC" : sub == MFAudioFormat_ALAC || sub.Data1 == 0x6C61 || sub.Data1 == 0x63616C61 ? L"ALAC" : sub == MFAudioFormat_WMAudioV8 || sub == MFAudioFormat_WMAudioV9 ? L"WMA" : sub == MFAudioFormat_WMAudio_Lossless ? L"WMA Lossless" : L"";
        bool set = false;
        for (const GUID& g : { MFAudioFormat_Float, MFAudioFormat_PCM }) {
            ComPtr<IMFMediaType> t; MFCreateMediaType(&t);
            t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio); t->SetGUID(MF_MT_SUBTYPE, g);
            if (g == MFAudioFormat_PCM) t->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
            if (SUCCEEDED(r->SetCurrentMediaType(kS, nullptr, t.Get()))) { set = true; pcm16 = g == MFAudioFormat_PCM; break; }
        }
        ComPtr<IMFMediaType> cur;
        if (!set || FAILED(r->GetCurrentMediaType(kS, &cur))) return false;
        UINT32 sr = 0, c = 0, b = 0;
        cur->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &sr); cur->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &c);
        if (codec == L"ALAC" || codec == L"WMA Lossless") nat->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &b);
        if (!sr || !c) return false;
        rate = (int)sr; channels = ch = (int)c; bits = (int)b;
        PROPVARIANT v; PropVariantInit(&v);
        if (SUCCEEDED(r->GetPresentationAttribute((DWORD)MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &v))) { ULONGLONG d = 0; PropVariantToUInt64(v, &d); frames = (int64_t)(d * (double)rate / 1e7); }
        PropVariantClear(&v);
        if (codec == L"AAC") {                          // Windows stamps that silence with time 0: measure it and drop it
            int64_t sum = 0;
            for (int i = 0; i < 8; ++i) {
                DWORD flags = 0; LONGLONG ts = 0; ComPtr<IMFSample> s; DWORD len = 0;
                if (FAILED(r->ReadSample(kS, 0, nullptr, &flags, &ts, &s)) || !s) break;
                if (ts > 0) { prime = std::clamp<int64_t>(sum - llround(ts * (double)rate / 1e7), 0, 8192); break; }
                s->GetTotalLength(&len); sum += len / (pcm16 ? 2 : 4) / ch;
            }
            return Seek(0);
        }
        return true;
    }
    int Read(float* o, int n) override {
        if (frames > 0 && codec == L"AAC") n = (int)std::min<int64_t>(n, frames - pos);   // and the padding at the end
        if (n <= 0) return 0;
        while (at >= buf.size()) {
            DWORD flags = 0; LONGLONG ts = 0; ComPtr<IMFSample> s;
            if (FAILED(r->ReadSample(kS, 0, nullptr, &flags, &ts, &s)) || (flags & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR))) return 0;
            if (!s) continue;
            ComPtr<IMFMediaBuffer> b; BYTE* p; DWORD len;
            if (FAILED(s->ConvertToContiguousBuffer(&b)) || FAILED(b->Lock(&p, nullptr, &len))) return 0;
            int f = (int)(len / (pcm16 ? 2 : 4) / ch);
            raw.resize((size_t)f * ch);
            if (pcm16) for (size_t i = 0; i < raw.size(); ++i) raw[i] = ((int16_t*)p)[i] / 32768.f;
            else memcpy(raw.data(), p, raw.size() * 4);
            b->Unlock();
            buf.resize((size_t)f * 2); at = 0;
            Downmix(raw.data(), ch, f, buf.data());
            if (want >= 0) {                            // seeks land on an earlier packet
                int64_t skip = want - llround(ts * (double)rate / 1e7);
                if (skip >= f) { at = buf.size(); continue; }
                want = -1; drop = std::max<int64_t>(0, skip);
            }
            if (drop >= f) { drop -= f; at = buf.size(); }
            else if (drop > 0) { at = (size_t)drop * 2; drop = 0; }
        }
        int k = std::min(n, (int)((buf.size() - at) / 2));
        std::copy(buf.begin() + at, buf.begin() + at + (size_t)k * 2, o);
        at += (size_t)k * 2; pos += k;
        return k;
    }
    bool Seek(int64_t f) override {
        pos = f; want = f; drop = 0;
        if (f < 16384) { want = -1; drop = f + prime; f = 0; }
        PROPVARIANT v; InitPropVariantFromInt64((LONGLONG)(f * 1e7 / rate), &v);
        bool k = SUCCEEDED(r->SetCurrentPosition(GUID_NULL, v));
        PropVariantClear(&v);
        buf.clear(); at = 0;
        return k;
    }
    std::vector<float> raw;
};

template <class T, class... A> std::unique_ptr<Decoder> Try(A&&... a) { auto d = std::make_unique<T>(); if (d->Open(a...)) return d; return nullptr; }
}

const std::vector<std::wstring>& AudioExts() {
    static const std::vector<std::wstring> v{ L"mp3", L"flac", L"wav", L"m4a", L"aac", L"ogg", L"oga", L"opus", L"wma", L"aiff", L"aif", L"aifc" };
    return v;
}
bool IsAudioExt(const std::wstring& e) { return std::find(AudioExts().begin(), AudioExts().end(), e) != AudioExts().end(); }

std::unique_ptr<Decoder> OpenDecoder(const std::wstring& path) {
    std::wstring e = ExtOf(path);
    std::unique_ptr<Decoder> d;
    if (e == L"ogg" || e == L"oga") { d = Try<VorbisSource>(path); if (!d) d = Try<OpusSource>(path); return d; }
    if (e == L"opus") return Try<OpusSource>(path);
    if (e == L"m4a" || e == L"aac" || e == L"wma") return Try<MfSource>(path);
    d = Try<MaSource>(path, e);
    return d ? std::move(d) : Try<MfSource>(path);      // e.g. WAV with a codec only Windows knows
}
