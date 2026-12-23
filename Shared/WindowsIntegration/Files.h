#pragma once
#include "../DesignSystem/Gfx.h"
#include <unordered_map>

// Standard Windows file dialogs, Explorer helpers and Shell thumbnails.
namespace Files {
    struct Filter { std::wstring name, spec; };   // "Vídeos", "*.mp4;*.mkv"
    std::vector<std::wstring> PickFiles(const std::vector<Filter>& f, bool multi = true);
    std::wstring PickFolder(const std::wstring& title);
    std::wstring PickSave(const Filter& f, const std::wstring& name, const std::wstring& ext);
    void ShowInExplorer(const std::wstring& path);
    std::wstring PicturesFolder(const std::wstring& sub);   // created if needed; empty if it cannot be
    bool Recycle(const std::wstring& path);                   // to the Recycle Bin, where it can be restored
    void OpenWithDialog(HWND owner, const std::wstring& path);   // Windows' own "Open with" list
    std::wstring SpecOf(const std::vector<std::wstring>& exts);   // {"mp4","mkv"} -> "*.mp4;*.mkv"
    // Files of a folder accepted by `ok`, in Explorer's natural order.
    std::vector<std::wstring> Siblings(const std::wstring& path, bool (*ok)(const std::wstring& ext));
}

// Decoded picture, premultiplied BGRA.
struct Pixels { UINT w = 0, h = 0; std::vector<uint8_t> px; explicit operator bool() const { return w && h; } };

// Background worker threads with one queue; the newest request runs first (what the user is looking at now).
class Workers {
public:
    explicit Workers(int n) : n_(n) {}
    ~Workers() { Stop(); }
    void Run(std::function<void()> fn);
    void Clear();                       // drops what has not started
    void Stop();
private:
    int n_;
    std::vector<std::thread> t_;
    std::deque<std::function<void()>> q_;
    std::mutex mx_;
    std::condition_variable cv_;
    bool quit_ = false;
};

// Calls `changed` on the UI thread, at most once every couple of seconds, when something changes under the folders.
class FolderWatch {
public:
    ~FolderWatch() { Stop(); }
    void Watch(std::vector<std::wstring> folders, std::function<void()> changed);
    void Stop();
private:
    std::thread t_;
    HANDLE quit_ = nullptr;
};
// Drops folders that are inside another one of the list (no file is found twice).
std::vector<std::wstring> OutermostFolders(const std::vector<std::wstring>& v);

// Browsing a library the way it is on disk. `roots` are the folders the person added; `at` is the folder on screen (empty: the list of roots).
struct SubFolder { std::wstring path, name; std::vector<size_t> files; size_t cover = 0; };   // files at any depth, and the first of them
struct FolderLevel { std::vector<SubFolder> subs; std::vector<size_t> files; };               // indexes into the list of paths
// Contents of `at`. With a single root the list of roots is skipped; a folder that no longer exists gives way to its parent.
FolderLevel ListFolder(const std::vector<std::wstring>& paths, const std::vector<std::wstring>& roots, std::wstring& at);
// The same for a collection: its folders act as roots (returned for FolderPath) and its files are listed next to them.
struct EntryLevel { FolderLevel level; std::vector<std::wstring> roots, missing; };   // missing: entries with nothing to show
EntryLevel ListEntries(const std::vector<std::wstring>& paths, const std::vector<std::wstring>& entries, std::wstring& at);
std::wstring FolderUp(const std::vector<std::wstring>& roots, const std::wstring& at);   // empty above a root
bool FolderTop(const std::vector<std::wstring>& roots, const std::wstring& at);          // nothing above it
bool InFolders(const std::vector<std::wstring>& roots, const std::wstring& path);

struct FoundFile { std::wstring path; int64_t size, time; };
// Recursive listing; ignores hidden and system entries and links to other folders. Stops early when *cancel.
void FindFilesIn(const std::wstring& folder, bool (*ok)(const std::wstring& ext), std::vector<FoundFile>& out, const std::atomic<bool>& cancel);
// Files and folders chosen one by one, except those already inside `roots`.
void FindEntries(const std::vector<std::wstring>& entries, const std::vector<std::wstring>& roots, bool (*ok)(const std::wstring& ext), std::vector<FoundFile>& out, const std::atomic<bool>& cancel);

// Asynchronous thumbnails with a bounded memory cache. UI thread only, except the loader.
class Thumbs {
public:
    using Loader = std::function<Pixels(const std::wstring& key, UINT size)>;
    Thumbs(Loader l, UINT size, size_t maxItems, int threads = 3) : load_(std::move(l)), size_(size), max_(maxItems), w_(threads) {}
    // The bitmap, or nullptr while loading or if there is none (*failed).
    ID2D1Bitmap* Get(Gfx& g, const std::wstring& key, bool* failed = nullptr);
    void Forget(const std::wstring& key) { map_.erase(key); }
    void Clear() { w_.Clear(); map_.clear(); ++epoch_; }
    void Stop() { w_.Stop(); }
private:
    struct Item { int state = 0; Pixels px; ComPtr<ID2D1Bitmap> bmp; int gen = 0; uint64_t used = 0; };
    Loader load_;
    UINT size_;
    size_t max_;
    uint64_t tick_ = 0;
    int epoch_ = 0;
    std::unordered_map<std::wstring, Item> map_;
    Workers w_;
};
Pixels ShellThumbnail(const std::wstring& path, UINT size);    // any thread with COM; empty if Windows has no picture of it
Pixels DecodeImageMemory(const void* data, size_t n, UINT maxSide);
