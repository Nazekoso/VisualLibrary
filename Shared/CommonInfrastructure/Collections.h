#pragma once
#include "Common.h"

// Groups the person makes with files and folders from anywhere. Only their addresses are kept: nothing is copied or moved.
struct Collection { int id = 0; std::wstring name; std::vector<std::wstring> paths; };

class Collections {
public:
    static constexpr int kFav = 1;             // favourites: always there, first, without a name
    std::vector<Collection> all;
    void Load();                               // collections.txt in the product's data folder
    Collection* Find(int id);
    int Create(const std::wstring& name, const std::vector<std::wstring>& paths);
    void Rename(int id, const std::wstring& name);
    void Delete(int id);
    size_t Add(int id, const std::vector<std::wstring>& paths);   // how many were new
    void Remove(int id, const std::vector<std::wstring>& paths);
    bool Has(int id, const std::wstring& path);
    std::vector<std::wstring> Paths() const;   // of every collection
private:
    void Save();
};
