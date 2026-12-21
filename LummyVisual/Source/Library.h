#pragma once
#include "Engine.h"
#include "../../Shared/CommonInfrastructure/Collections.h"
#include <map>

struct VideoItem {
    std::wstring path, name;
    int64_t size = 0, time = 0;     // FILETIME
    VideoMeta meta;
};
struct HistoryItem { std::wstring path; int64_t pos = 0, len = 0, when = 0; };

// Videos of the folders the person chose, plus playback history. UI thread; scanning runs in the background.
class Library {
public:
    std::vector<std::wstring> folders;
    std::vector<VideoItem> items;                  // unsorted
    std::vector<HistoryItem> history;              // most recent first; when = 0: marked as watched by hand
    Collections colls;                             // `items` also has their videos from outside the folders
    bool scanning = false;
    int pending = 0;                               // files whose details are still being read
    std::function<void()> changed;

    void Load();
    void Shutdown();
    void AddFolder(const std::wstring& f);
    void RemoveFolder(const std::wstring& f);
    void Scan();
    const VideoItem* Find(const std::wstring& path) const;
    // Position to resume from, 0 if none.
    int64_t ResumeMs(const std::wstring& path) const;
    void Remember(const std::wstring& path, int64_t pos, int64_t len);
    void MarkSeen(const std::wstring& path);
    void Forget(const std::wstring& path);
    void ClearHistory();
private:
    void SaveFolders();
    void SaveCache();
    void SaveHistory();
    std::map<std::wstring, VideoItem> cache_;      // lower-case path -> last known details
    std::thread scan_;
    std::atomic<bool> cancel_{ false };
    bool again_ = false;
    Workers meta_{ 2 };
    FolderWatch watch_;
    int epoch_ = 0;
};
