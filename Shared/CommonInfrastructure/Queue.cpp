#include "Queue.h"
#include "Settings.h"
#include <shlwapi.h>
#include <map>

// Only local files are played; addresses inside playlists are kept as written and skipped by the callers.
static bool IsUrl(const std::wstring& s) { size_t i = s.find(L"://"); return i != std::wstring::npos && i >= 2; }

std::wstring QueueItem::Display() const {
    if (!title.empty()) return title;
    if (IsUrl(src)) {
        std::wstring p = FileUrlToPath(src);
        return p.empty() ? src : StemOf(p);
    }
    return StemOf(src);
}

void PlayQueue::Rebuild() {
    order_.resize(items.size());
    for (size_t i = 0; i < items.size(); ++i) order_[i] = (int)i;
    if (shuffle_ && !order_.empty()) {
        std::shuffle(order_.begin(), order_.end(), rng_);
        // Keep the current item first so turning shuffle on never jumps.
        if (current >= 0) {
            auto it = std::find(order_.begin(), order_.end(), current);
            std::iter_swap(order_.begin(), it);
        }
    }
    pos_ = -1;
    for (size_t i = 0; i < order_.size(); ++i) if (order_[i] == current) pos_ = (int)i;
}

void PlayQueue::SetShuffle(bool on) { shuffle_ = on; Rebuild(); }
void PlayQueue::Set(std::vector<QueueItem> v, int start) {
    items = std::move(v);
    current = items.empty() ? -1 : std::clamp(start, 0, (int)items.size() - 1);
    Rebuild();
}
void PlayQueue::Append(const std::vector<QueueItem>& v) {
    items.insert(items.end(), v.begin(), v.end());
    if (current < 0 && !items.empty()) current = 0;
    if (shuffle_) {
        // Append new items in random order after the remaining ones.
        std::vector<int> add;
        for (size_t i = items.size() - v.size(); i < items.size(); ++i) add.push_back((int)i);
        std::shuffle(add.begin(), add.end(), rng_);
        order_.insert(order_.end(), add.begin(), add.end());
        if (pos_ < 0) Rebuild();
    } else Rebuild();
}
void PlayQueue::InsertNext(const QueueItem& it) {
    int at = current < 0 ? (int)items.size() : current + 1;
    items.insert(items.begin() + at, it);
    if (current < 0) current = at;
    if (shuffle_) {
        for (int& o : order_) if (o >= at) ++o;
        order_.insert(order_.begin() + (pos_ + 1), at);
    } else Rebuild();
}
void PlayQueue::Remove(int i) {
    if (i < 0 || i >= (int)items.size()) return;
    items.erase(items.begin() + i);
    if (current == i) current = items.empty() ? -1 : std::min(i, (int)items.size() - 1);
    else if (current > i) --current;
    if (shuffle_) {
        order_.erase(std::remove(order_.begin(), order_.end(), i), order_.end());
        for (int& o : order_) if (o > i) --o;
        pos_ = -1;
        for (size_t k = 0; k < order_.size(); ++k) if (order_[k] == current) pos_ = (int)k;
    } else Rebuild();
}
void PlayQueue::Move(int from, int to) {
    if (from < 0 || to < 0 || from >= (int)items.size() || to >= (int)items.size() || from == to) return;
    QueueItem it = items[from];
    items.erase(items.begin() + from);
    items.insert(items.begin() + to, it);
    if (current == from) current = to;
    else if (from < current && to >= current) --current;
    else if (from > current && to <= current) ++current;
    Rebuild();
}
void PlayQueue::Clear() { items.clear(); current = -1; order_.clear(); pos_ = -1; }
void PlayQueue::Jump(int i) {
    if (i < 0 || i >= (int)items.size()) return;
    current = i;
    for (size_t k = 0; k < order_.size(); ++k) if (order_[k] == i) pos_ = (int)k;
}
int PlayQueue::Next(bool user) {
    if (items.empty()) return -1;
    if (repeat == Repeat::One && !user) return current;
    if (pos_ + 1 < (int)order_.size()) return order_[pos_ + 1];
    if (repeat == Repeat::All || (repeat == Repeat::One && user)) {
        if (shuffle_) {   // new random round, avoiding an immediate repeat of the last item
            int last = current;
            std::shuffle(order_.begin(), order_.end(), rng_);
            if (order_.size() > 1 && order_[0] == last) std::swap(order_[0], order_[1]);
            pos_ = -1;
        }
        return order_[0];
    }
    return -1;
}
int PlayQueue::Prev() {
    if (items.empty()) return -1;
    if (pos_ > 0) return order_[pos_ - 1];
    if (repeat == Repeat::All) return order_.back();
    return order_.empty() ? -1 : order_[0];
}

namespace PlaylistFile {

bool IsPlaylist(const std::wstring& path) {
    std::wstring e = ExtOf(path);
    return e == L"m3u" || e == L"m3u8" || e == L"pls";
}

static std::wstring Resolve(const std::wstring& base, std::wstring entry) {
    if (entry.empty() || IsUrl(entry)) {
        std::wstring p = FileUrlToPath(entry);
        return p.empty() ? entry : p;
    }
    std::replace(entry.begin(), entry.end(), L'/', L'\\');
    if (PathIsRelativeW(entry.c_str())) {
        wchar_t buf[MAX_PATH * 4];
        std::wstring dir = base.substr(0, base.find_last_of(L"\\/"));
        if (PathCombineW(buf, dir.c_str(), entry.c_str())) return buf;
    }
    return entry;
}

std::vector<QueueItem> Read(const std::wstring& path) {
    std::vector<QueueItem> v;
    std::wstring txt = Settings::ReadText(path);
    if (txt.empty()) return v;
    bool pls = ExtOf(path) == L"pls";
    std::wstring pendingTitle;
    std::map<int, QueueItem> plsItems;
    size_t pos = 0;
    while (pos < txt.size()) {
        size_t e = txt.find(L'\n', pos);
        if (e == std::wstring::npos) e = txt.size();
        std::wstring line = txt.substr(pos, e - pos);
        pos = e + 1;
        while (!line.empty() && (line.back() == L'\r' || line.back() == L' ')) line.pop_back();
        size_t a = line.find_first_not_of(L" \t");
        if (a == std::wstring::npos) continue;
        line = line.substr(a);
        if (pls) {
            size_t eq = line.find(L'=');
            if (eq == std::wstring::npos) continue;
            std::wstring k = ToLower(line.substr(0, eq)), val = line.substr(eq + 1);
            if (k.rfind(L"file", 0) == 0) plsItems[_wtoi(k.c_str() + 4)].src = Resolve(path, val);
            else if (k.rfind(L"title", 0) == 0) plsItems[_wtoi(k.c_str() + 5)].title = val;
            continue;
        }
        if (line[0] == L'#') {
            if (line.rfind(L"#EXTINF:", 0) == 0) {
                size_t c = line.find(L',');
                pendingTitle = c == std::wstring::npos ? L"" : line.substr(c + 1);
            }
            continue;
        }
        v.push_back({ Resolve(path, line), pendingTitle });
        pendingTitle.clear();
    }
    for (auto& [k, it] : plsItems) if (!it.src.empty()) v.push_back(it);
    return v;
}

bool Write(const std::wstring& path, const std::vector<QueueItem>& items) {
    std::wstring out = L"#EXTM3U\n";
    for (auto& it : items) {
        if (!it.title.empty()) out += L"#EXTINF:-1," + it.title + L"\n";
        out += it.src + L"\n";
    }
    return Settings::WriteTextAtomic(path, out);
}
}
