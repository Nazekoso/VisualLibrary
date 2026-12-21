#include "Library.h"
#include "../../Shared/CommonInfrastructure/Settings.h"
#include <ctime>

static std::wstring File(const wchar_t* n) { return AppDataDir() + L"\\" + n; }

static std::vector<std::vector<std::wstring>> ReadRows(const wchar_t* name) {   // tab-separated text
    std::vector<std::vector<std::wstring>> rows;
    std::wstring t = Settings::ReadText(File(name));
    for (size_t p = 0; p < t.size();) {
        size_t e = std::min(t.find(L'\n', p), t.size());
        std::vector<std::wstring> r;
        for (size_t a = p; a <= e;) { size_t b = std::min(t.find(L'\t', a), e); r.push_back(t.substr(a, b - a)); a = b + 1; }
        if (!r.empty() && !r.back().empty() && r.back().back() == L'\r') r.back().pop_back();
        if (!r.empty() && !r[0].empty()) rows.push_back(std::move(r));
        p = e + 1;
    }
    return rows;
}

void Library::Load() {
    for (auto& r : ReadRows(L"folders.txt")) folders.push_back(r[0]);
    for (auto& r : ReadRows(L"library.txt")) if (r.size() >= 6) {
        VideoItem i{ r[0], StemOf(r[0]), _wtoi64(r[1].c_str()), _wtoi64(r[2].c_str()), { _wtoi64(r[3].c_str()), _wtoi(r[4].c_str()), _wtoi(r[5].c_str()) } };
        cache_[ToLower(i.path)] = i;
        items.push_back(i);     // shown at once; the scan corrects it
    }
    for (auto& r : ReadRows(L"history.txt")) if (r.size() >= 4) history.push_back({ r[0], _wtoi64(r[1].c_str()), _wtoi64(r[2].c_str()), _wtoi64(r[3].c_str()) });
    colls.Load();
    Scan();
}

void Library::Shutdown() {
    cancel_ = true;
    watch_.Stop();
    if (scan_.joinable()) scan_.join();
    meta_.Stop();
    SaveCache();
}

void Library::SaveFolders() { std::wstring t; for (auto& f : folders) t += f + L"\n"; Settings::WriteTextAtomic(File(L"folders.txt"), t); }
void Library::SaveCache() {
    std::wstring t;
    for (auto& i : items) t += i.path + L"\t" + std::to_wstring(i.size) + L"\t" + std::to_wstring(i.time) + L"\t" + std::to_wstring(i.meta.ms) + L"\t" + std::to_wstring(i.meta.w) + L"\t" + std::to_wstring(i.meta.h) + L"\n";
    Settings::WriteTextAtomic(File(L"library.txt"), t);
}
void Library::SaveHistory() {
    std::wstring t;
    for (auto& h : history) t += h.path + L"\t" + std::to_wstring(h.pos) + L"\t" + std::to_wstring(h.len) + L"\t" + std::to_wstring(h.when) + L"\n";
    Settings::WriteTextAtomic(File(L"history.txt"), t);
}

void Library::AddFolder(const std::wstring& f) {
    for (auto& x : folders) if (_wcsicmp(x.c_str(), f.c_str()) == 0) return;
    folders.push_back(f);
    SaveFolders(); Scan();
}
void Library::RemoveFolder(const std::wstring& f) { std::erase(folders, f); SaveFolders(); Scan(); }

void Library::Scan() {
    if (scanning) { again_ = true; cancel_ = true; return; }
    if (scan_.joinable()) scan_.join();
    auto extra = colls.Paths(), watch = folders;
    for (auto& p : extra) if (IsDirectory(p)) watch.push_back(p);
    watch_.Watch(OutermostFolders(watch), [this] { Scan(); });
    scanning = true; cancel_ = false;
    int epoch = ++epoch_;
    meta_.Clear(); pending = 0;
    scan_ = std::thread([this, roots = OutermostFolders(folders), extra, epoch] {
        auto found = std::make_shared<std::vector<FoundFile>>();
        for (auto& r : roots) FindFilesIn(r, IsVideoExt, *found, cancel_);
        FindEntries(extra, roots, IsVideoExt, *found, cancel_);
        Host::Post([this, found, epoch] {
            scanning = false;
            if (again_) { again_ = false; Scan(); return; }
            for (auto& i : items) cache_[ToLower(i.path)] = i;
            items.clear();
            for (auto& f : *found) {
                VideoItem i{ f.path, StemOf(f.path), f.size, f.time, {} };
                auto c = cache_.find(ToLower(f.path));
                bool known = c != cache_.end() && c->second.size == f.size && c->second.time == f.time && c->second.meta.ms > 0;
                if (known) i.meta = c->second.meta;
                items.push_back(i);
                if (known) continue;
                ++pending;
                meta_.Run([this, path = f.path, epoch] {
                    VideoMeta m = ReadVideoMeta(path);
                    Host::Post([this, path, m, epoch] {
                        if (epoch != epoch_) return;
                        for (auto& x : items) if (x.path == path) x.meta = m;
                        if (--pending == 0) SaveCache();
                        if (changed) changed();
                    });
                });
            }
            if (!pending) SaveCache();
            if (changed) changed();
        });
    });
    if (changed) changed();
}

const VideoItem* Library::Find(const std::wstring& path) const {
    for (auto& i : items) if (_wcsicmp(i.path.c_str(), path.c_str()) == 0) return &i;
    return nullptr;
}

int64_t Library::ResumeMs(const std::wstring& path) const {
    for (auto& h : history) if (_wcsicmp(h.path.c_str(), path.c_str()) == 0) return h.len > 0 && h.pos > 15000 && h.pos < h.len * 95 / 100 ? h.pos : 0;
    return 0;
}
void Library::Remember(const std::wstring& path, int64_t pos, int64_t len) {
    std::erase_if(history, [&](auto& h) { return _wcsicmp(h.path.c_str(), path.c_str()) == 0; });
    if (!Settings::GetBool(L"history", true)) return;
    history.insert(history.begin(), { path, pos, len, (int64_t)time(nullptr) });
    if (history.size() > 2000) history.resize(2000);
    SaveHistory();
}
void Library::MarkSeen(const std::wstring& path) {
    std::erase_if(history, [&](auto& h) { return _wcsicmp(h.path.c_str(), path.c_str()) == 0; });
    history.insert(history.begin(), { path, 1, 1, 0 });
    SaveHistory();
}
void Library::Forget(const std::wstring& path) { std::erase_if(history, [&](auto& h) { return h.path == path; }); SaveHistory(); }
void Library::ClearHistory() { history.clear(); SaveHistory(); }
