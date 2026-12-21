#include "Audio.h"

bool Mixer::Voice::Fill() {
    while (at >= pend.size() && !eof) {
        pend.clear(); at = 0;
        if (!first.empty()) { rs.Process(first.data(), (int)(first.size() / 2), pend); first.clear(); continue; }
        float in[2048 * 2];
        int r = d->Read(in, 2048);
        if (r > 0) rs.Process(in, r, pend);
        else { eof = true; if (!hold) rs.Finish(pend); }
    }
    return at < pend.size();
}

int Mixer::Voice::Read(float* out, int n) {
    int done = 0;
    while (done < n && Fill()) {
        int k = (int)std::min<size_t>((pend.size() - at) / 2, (size_t)(n - done));
        for (int i = 0; i < k * 2; ++i) out[done * 2 + i] = pend[at + i] * item.gain;
        at += (size_t)k * 2; done += k;
    }
    made += done;
    return done;
}

std::unique_ptr<Mixer::Voice> Mixer::Open(const PlayItem& it, int64_t ms) {
    auto v = std::make_unique<Voice>();
    v->d = OpenDecoder(it.path);
    if (!v->d) return nullptr;
    v->item = it;
    int64_t skip = std::clamp<int64_t>(ms * v->d->rate / 1000, 0, v->d->frames > 0 ? std::max<int64_t>(0, v->d->frames - 1) : INT64_MAX);
    if (skip > 0 && !v->d->Seek(skip)) { skip = 0; v->d = OpenDecoder(it.path); if (!v->d) return nullptr; }
    v->rs.Init(v->d->rate, out_);
    if (v->d->frames > 0) v->total = (v->d->frames - skip) * out_ / v->d->rate;
    // A file that opens but gives no sound is an error now, not silence later.
    v->first.resize(2048 * 2);
    int r = v->d->Read(v->first.data(), 2048);
    if (r <= 0) return nullptr;
    v->first.resize((size_t)r * 2);
    return v;
}

void Mixer::Announce(const Voice& v, int64_t frame, int64_t ms) {
    marks.push_back({ frame, v.item.id, ms, v.d->frames > 0 ? v.d->frames * 1000 / v.d->rate : 0 });
    info_ = { v.d->codec, v.d->rate, v.d->channels, v.d->bits };
}

void Mixer::SetRate(int out) { out_ = out; eq_.Set(out_, eqOn_, eqDb_); }

bool Mixer::Start(const PlayItem& it, int64_t ms) {
    in_.reset(); pre_.reset(); next_.reset(); marks.clear();
    eq_.Reset(); made_ = 0;
    cur_ = Open(it, ms);
    if (!cur_) return false;
    Announce(*cur_, 0, ms);
    return true;
}
void Mixer::Stop() { cur_.reset(); in_.reset(); pre_.reset(); next_.reset(); }

void Mixer::SetNext(std::optional<PlayItem> n) {
    if (pre_ && (!n || n->path != pre_->item.path)) pre_.reset();
    next_ = std::move(n);
}

int Mixer::Render(float* out, int n) {
    if (!cur_) return 0;
    int64_t left = cur_->total > 0 ? cur_->total - cur_->made : INT64_MAX;
    // Open the next file ahead of time so that a slow disk cannot break the join.
    if (next_ && !pre_ && !in_ && left < (int64_t)((fade_ + 6) * out_)) {
        pre_ = Open(*next_, 0);
        if (!pre_) { marks.push_back({ made_, next_->id, 0, 0, true }); next_.reset(); }
    }
    if (fade_ > 0 && pre_ && !in_ && left <= (int64_t)(fade_ * out_)) {
        in_ = std::move(pre_); next_.reset();
        fadeLen_ = std::max<int64_t>(left, 1); fadePos_ = 0;
        Announce(*in_, made_, 0);
    }
    cur_->hold = pre_ && !in_ && pre_->d->rate == cur_->d->rate;
    int got = cur_->Read(out, n);
    if (in_) {
        std::fill(out + (size_t)got * 2, out + (size_t)n * 2, 0.f);
        tmp_.resize((size_t)n * 2);
        int g2 = in_->Read(tmp_.data(), n);
        for (int i = 0; i < n; ++i) {
            float t = std::min(1.f, (float)(fadePos_ + i) / fadeLen_) * (float)kPi / 2, a = cosf(t), b = sinf(t);
            for (int c = 0; c < 2; ++c) out[i * 2 + c] = out[i * 2 + c] * a + (i < g2 ? tmp_[(size_t)i * 2 + c] * b : 0);
        }
        fadePos_ += n;
        if (got < n || fadePos_ >= fadeLen_) { cur_ = std::move(in_); }
        got = n;
    } else while (got < n) {                             // the end: the next track starts in the very next sample
        if (!pre_ && next_) { pre_ = Open(*next_, 0); if (!pre_) marks.push_back({ made_ + got, next_->id, 0, 0, true }); }
        next_.reset();
        if (!pre_) {
            if (!cur_->hold) break;
            cur_->hold = false; cur_->rs.Finish(cur_->pend);   // the next track was taken away: end as usual
            got += cur_->Read(out + (size_t)got * 2, n - got);
            break;
        }
        if (cur_->hold) pre_->rs = std::move(cur_->rs);
        cur_ = std::move(pre_);
        Announce(*cur_, made_ + got, 0);
        got += cur_->Read(out + (size_t)got * 2, n - got);
    }
    eq_.Process(out, got);
    made_ += got;
    if (got < n && !next_) cur_.reset();
    return got;
}
