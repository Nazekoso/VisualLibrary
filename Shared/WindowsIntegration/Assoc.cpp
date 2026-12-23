#include "Assoc.h"
#include <shlobj.h>

namespace Assoc {
namespace {
const std::wstring kClasses = L"Software\\Classes\\";
std::wstring ProgId(const std::wstring& id) { return L"VisualLibrary." + id; }
std::wstring Own(const std::wstring& id) { return L"Software\\VisualLibrary\\" + id; }

bool Put(const std::wstring& key, const wchar_t* name, const std::wstring& v, DWORD type = REG_SZ) {
    return !RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), name, type, v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)));
}
std::wstring Get(const std::wstring& key, const wchar_t* name) {
    wchar_t b[2048]{}; DWORD n = sizeof(b);
    return RegGetValueW(HKEY_CURRENT_USER, key.c_str(), name, RRF_RT_REG_SZ, nullptr, b, &n) ? L"" : b;
}
std::wstring Quote(const std::wstring& s) { return L"\"" + s + L"\""; }
bool Command(const std::wstring& key, const std::wstring& exe, const std::wstring& args) {
    return Put(key + L"\\command", nullptr, Quote(exe) + (args.empty() ? L"" : L" " + args) + L" \"%1\"");
}
std::wstring Stamp(const std::wstring& exe) { return ToLower(exe) + L"|" + kApp.version; }
}

bool NeedsRegister(const std::wstring& exe) { return Get(Own(kApp.id), L"Registered") != Stamp(exe); }

bool Register(const std::wstring& exe, const Types& t) {
    const std::wstring id = kApp.id, name = kApp.name, prog = kClasses + ProgId(id), app = kClasses + L"Applications\\" + FileNameOf(exe), caps = Own(id) + L"\\Capabilities";
    const std::wstring icon = Quote(exe) + L",0";
    bool ok = Put(prog, nullptr, t.kind) && Put(prog, L"FriendlyTypeName", t.kind) && Put(prog + L"\\DefaultIcon", nullptr, icon)
        && Put(prog + L"\\Application", L"ApplicationName", name) && Put(prog + L"\\Application", L"AppUserModelID", L"VisualLibrary." + id)
        && Command(prog + L"\\shell\\open", exe, L"")
        && Put(app, L"FriendlyAppName", name) && Put(app + L"\\DefaultIcon", nullptr, icon) && Command(app + L"\\shell\\open", exe, L"")
        && Put(caps, L"ApplicationName", name) && Put(caps, L"ApplicationDescription", t.description) && Put(caps, L"ApplicationIcon", icon);
    // Extensions from an older version that this one no longer opens.
    HKEY k; std::wstring fa = caps + L"\\FileAssociations";
    if (!RegOpenKeyExW(HKEY_CURRENT_USER, fa.c_str(), 0, KEY_READ, &k)) {
        std::vector<std::wstring> old; wchar_t n[256];
        for (DWORD i = 0, l = 256; !RegEnumValueW(k, i, n, &l, nullptr, nullptr, nullptr, nullptr); ++i, l = 256) old.push_back(n);
        RegCloseKey(k);
        for (auto& e : old) if (std::find(t.exts.begin(), t.exts.end(), e.substr(1)) == t.exts.end()) {
            RegDeleteKeyValueW(HKEY_CURRENT_USER, fa.c_str(), e.c_str());
            RegDeleteKeyValueW(HKEY_CURRENT_USER, (kClasses + e + L"\\OpenWithProgids").c_str(), ProgId(id).c_str());
            RegDeleteKeyValueW(HKEY_CURRENT_USER, (app + L"\\SupportedTypes").c_str(), e.c_str());
        }
    }
    for (auto& e : t.exts) {
        std::wstring dot = L"." + e;
        ok = ok && Put(fa, dot.c_str(), ProgId(id)) && Put(app + L"\\SupportedTypes", dot.c_str(), L"")
            && !RegSetKeyValueW(HKEY_CURRENT_USER, (kClasses + dot + L"\\OpenWithProgids").c_str(), ProgId(id).c_str(), REG_NONE, nullptr, 0);
    }
    for (auto& v : t.fileVerbs) {
        std::wstring key = kClasses + L"SystemFileAssociations\\" + t.perceived + L"\\shell\\" + ProgId(id) + L"." + v.key;
        ok = ok && Put(key, nullptr, v.label) && Put(key, L"Icon", icon) && Put(key, L"MultiSelectModel", L"Player") && Command(key, exe, v.args);
    }
    for (auto& v : t.folderVerbs) {
        std::wstring key = kClasses + L"Directory\\shell\\" + ProgId(id) + L"." + v.key;
        ok = ok && Put(key, nullptr, v.label) && Put(key, L"Icon", icon) && Command(key, exe, v.args);
    }
    ok = ok && Put(L"Software\\RegisteredApplications", name.c_str(), caps) && Put(Own(id), L"Name", name);
    if (ok) Put(Own(id), L"Registered", Stamp(exe));
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return ok;
}

void Unregister(const std::wstring& id, const std::wstring& dir) {
    std::wstring reg = Get(Own(id), L"Registered"), d = ToLower(dir);
    if (reg.compare(0, d.size() + 1, d + L"\\") != 0) return;     // another copy registered itself since
    std::wstring exe = reg.substr(0, reg.find(L'|')), caps = Own(id) + L"\\Capabilities", prog = ProgId(id);
    HKEY k;
    if (!RegOpenKeyExW(HKEY_CURRENT_USER, (caps + L"\\FileAssociations").c_str(), 0, KEY_READ, &k)) {
        wchar_t n[256];
        for (DWORD i = 0, l = 256; !RegEnumValueW(k, i, n, &l, nullptr, nullptr, nullptr, nullptr); ++i, l = 256)
            RegDeleteKeyValueW(HKEY_CURRENT_USER, (kClasses + n + L"\\OpenWithProgids").c_str(), prog.c_str());
        RegCloseKey(k);
    }
    for (auto root : { L"SystemFileAssociations\\video\\shell", L"SystemFileAssociations\\audio\\shell", L"SystemFileAssociations\\image\\shell", L"Directory\\shell" }) {
        std::wstring r = kClasses + root; std::vector<std::wstring> mine;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, r.c_str(), 0, KEY_READ, &k)) continue;
        wchar_t n[256];
        for (DWORD i = 0, l = 256; !RegEnumKeyExW(k, i, n, &l, nullptr, nullptr, nullptr, nullptr); ++i, l = 256) if (std::wstring(n).compare(0, prog.size() + 1, prog + L".") == 0) mine.push_back(n);
        RegCloseKey(k);
        for (auto& m : mine) RegDeleteTreeW(HKEY_CURRENT_USER, (r + L"\\" + m).c_str());
    }
    RegDeleteTreeW(HKEY_CURRENT_USER, (kClasses + prog).c_str());
    RegDeleteTreeW(HKEY_CURRENT_USER, (kClasses + L"Applications\\" + FileNameOf(exe)).c_str());
    std::wstring name = Get(Own(id), L"Name");
    if (!name.empty() && Get(L"Software\\RegisteredApplications", name.c_str()) == caps) RegDeleteKeyValueW(HKEY_CURRENT_USER, L"Software\\RegisteredApplications", name.c_str());
    RegDeleteTreeW(HKEY_CURRENT_USER, Own(id).c_str());
    RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\VisualLibrary");     // only if empty
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}
}

namespace Assoc {
void AddRecent(const std::vector<std::wstring>& files) {
    std::wstring self(32768, 0); self.resize(GetModuleFileNameW(nullptr, self.data(), 32768));
    if (NeedsRegister(self)) return;   // a copy that is not the installed one: leave Windows' lists alone
    const std::wstring appId = L"VisualLibrary." + std::wstring(kApp.id);
    for (size_t i = 0; i < files.size() && i < 10; ++i) {
        IShellItem* item = nullptr;
        if (FAILED(SHCreateItemFromParsingName(files[i].c_str(), nullptr, IID_PPV_ARGS(&item)))) continue;
        SHARDAPPIDINFO info{ item, appId.c_str() };
        SHAddToRecentDocs(SHARD_APPIDINFO, &info);
        item->Release();
    }
}
}
