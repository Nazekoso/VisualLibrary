#pragma once
#include "Common.h"
#include <random>

struct QueueItem {
    std::wstring src;     // file path or URL
    std::wstring title;   // display name (may be empty: derived from src)
    std::wstring Display() const;
};

enum class Repeat { Off, All, One };

// The play queue: order, shuffle and repeat. Pure logic, UI thread only.
class PlayQueue {
public:
    std::vector<QueueItem> items;
    int current = -1;
    Repeat repeat = Repeat::Off;

    bool Shuffle() const { return shuffle_; }
    void SetShuffle(bool on);
    void Set(std::vector<QueueItem> v, int start);
    void Append(const std::vector<QueueItem>& v);
    void InsertNext(const QueueItem& it);
    void Remove(int i);
    void Move(int from, int to);
    void Clear();
    void Jump(int i);
    // Index to play after the current one, or -1 at the end. `user` = Next button (ignores repeat-one).
    int Next(bool user);
    int Prev();
    const QueueItem* Current() const { return current >= 0 && current < (int)items.size() ? &items[current] : nullptr; }

private:
    void Rebuild();
    bool shuffle_ = false;
    std::vector<int> order_;   // play order (identity unless shuffled)
    int pos_ = -1;             // position of `current` in order_
    std::mt19937 rng_{ std::random_device{}() };
};

// Playlist files: M3U / M3U8 (read, write) and PLS (read).
namespace PlaylistFile {
    std::vector<QueueItem> Read(const std::wstring& path);
    bool Write(const std::wstring& path, const std::vector<QueueItem>& items);
    bool IsPlaylist(const std::wstring& path);
}
