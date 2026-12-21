#include "Gallery.h"
#include "Picture.h"
#include "../../Shared/CommonInfrastructure/Settings.h"

static std::wstring ListPath() { return AppDataDir() + L"\\folders.txt"; }

void Gallery::Load() {
    std::wstring t = Settings::ReadText(ListPath());
    for (size_t p = 0; p < t.size();) {
        size_t e = std::min(t.find(L'\n', p), t.size());
        std::wstring f = t.substr(p, e - p);
        if (!f.empty() && f.back() == L'\r') f.pop_back();
        if (!f.empty()) folders.push_back(f);
        p = e + 1;
    }
    colls.Load();
}
void Gallery::Save() { std::wstring t; for (auto& f : folders) t += f + L"\n"; Settings::WriteTextAtomic(ListPath(), t); }

void Gallery::Shutdown() {
    cancel_ = true;
    watch_.Stop();
    if (scan_.joinable()) scan_.join();
}

void Gallery::AddFolder(const std::wstring& f) {
    for (auto& x : folders) if (_wcsicmp(x.c_str(), f.c_str()) == 0) return;
    folders.push_back(f);
    Save(); Scan();
}
void Gallery::RemoveFolder(const std::wstring& f) { std::erase(folders, f); Save(); Scan(); }

void Gallery::Scan() {
    scanned = true;
    if (scanning) { again_ = true; cancel_ = true; return; }
    if (scan_.joinable()) scan_.join();
    auto extra = colls.Paths(), watch = folders;
    for (auto& p : extra) if (IsDirectory(p)) watch.push_back(p);
    watch_.Watch(OutermostFolders(watch), [this] { Scan(); });
    scanning = true; cancel_ = false;
    scan_ = std::thread([this, roots = OutermostFolders(folders), extra] {
        auto found = std::make_shared<std::vector<FoundFile>>();
        for (auto& r : roots) FindFilesIn(r, IsPictureExt, *found, cancel_);
        FindEntries(extra, roots, IsPictureExt, *found, cancel_);
        Host::Post([this, found] {
            scanning = false;
            if (again_) { again_ = false; Scan(); return; }
            items = std::move(*found);
            if (changed) changed();
        });
    });
    if (changed) changed();
}
