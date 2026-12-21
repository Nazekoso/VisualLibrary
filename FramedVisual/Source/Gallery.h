#pragma once
#include "../../Shared/WindowsIntegration/Files.h"
#include "../../Shared/CommonInfrastructure/Collections.h"

// Pictures of the folders the person added. UI thread; scanning runs in the background and starts the first time the gallery is seen.
class Gallery {
public:
    std::vector<std::wstring> folders;
    std::vector<FoundFile> items;                  // unsorted; also the pictures of the albums from outside the folders
    Collections colls;                             // the albums
    bool scanning = false, scanned = false;
    std::function<void()> changed;

    void Load();
    void Shutdown();
    void AddFolder(const std::wstring& f);
    void RemoveFolder(const std::wstring& f);
    void Scan();
private:
    void Save();
    std::thread scan_;
    std::atomic<bool> cancel_{ false };
    bool again_ = false;
    FolderWatch watch_;
};
