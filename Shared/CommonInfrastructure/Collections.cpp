#include "Collections.h"
#include "Settings.h"

static std::wstring ListPath() { return AppDataDir() + L"\\collections.txt"; }
static bool Same(const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) == 0; }

// "#id<tab>name" starts a collection; every other line is a path (which can never start with #).
void Collections::Load() {
    all.clear();
    std::wstring t = Settings::ReadText(ListPath());
    for (size_t p = 0; p < t.size();) {
        size_t e = std::min(t.find(L'\n', p), t.size());
        std::wstring l = t.substr(p, e - p);
        p = e + 1;
        if (!l.empty() && l.back() == L'\r') l.pop_back();
        if (l.empty()) continue;
        if (l[0] == L'#') { size_t tab = l.find(L'\t'); all.push_back({ _wtoi(l.c_str() + 1), tab == std::wstring::npos ? L"" : l.substr(tab + 1), {} }); }
        else if (!all.empty()) all.back().paths.push_back(l);
    }
    std::erase_if(all, [](auto& c) { return c.id < kFav; });
    if (!Find(kFav)) all.insert(all.begin(), { kFav, L"", {} });
}
void Collections::Save() {
    std::wstring t;
    for (auto& c : all) { t += L"#" + std::to_wstring(c.id) + L"\t" + c.name + L"\n"; for (auto& p : c.paths) t += p + L"\n"; }
    Settings::WriteTextAtomic(ListPath(), t);
}
Collection* Collections::Find(int id) { for (auto& c : all) if (c.id == id) return &c; return nullptr; }
int Collections::Create(const std::wstring& name, const std::vector<std::wstring>& paths) {
    int id = kFav;
    for (auto& c : all) id = std::max(id, c.id);
    all.push_back({ ++id, name, {} });
    Add(id, paths);
    Save();
    return id;
}
void Collections::Rename(int id, const std::wstring& name) { if (auto* c = Find(id)) { c->name = name; Save(); } }
void Collections::Delete(int id) { if (id == kFav) return; std::erase_if(all, [&](auto& c) { return c.id == id; }); Save(); }
size_t Collections::Add(int id, const std::vector<std::wstring>& paths) {
    auto* c = Find(id);
    size_t n = 0;
    if (c) for (auto& p : paths) if (!Has(id, p)) { c->paths.push_back(p); ++n; }
    if (n) Save();
    return n;
}
void Collections::Remove(int id, const std::vector<std::wstring>& paths) {
    auto* c = Find(id);
    if (c && std::erase_if(c->paths, [&](auto& p) { for (auto& q : paths) if (Same(p, q)) return true; return false; })) Save();
}
bool Collections::Has(int id, const std::wstring& path) { if (auto* c = Find(id)) for (auto& p : c->paths) if (Same(p, path)) return true; return false; }
std::vector<std::wstring> Collections::Paths() const { std::vector<std::wstring> v; for (auto& c : all) v.insert(v.end(), c.paths.begin(), c.paths.end()); return v; }
