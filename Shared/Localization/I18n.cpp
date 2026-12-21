#include "I18n.h"
#include "../CommonInfrastructure/Settings.h"
#include <unordered_map>

namespace {
using Table = std::unordered_map<std::string, std::wstring>;
Table g_cur, g_en;
std::wstring g_code = L"en";

void Parse(const std::wstring& txt, Table& t) {
    size_t pos = 0;
    while (pos < txt.size()) {
        size_t e = txt.find(L'\n', pos);
        if (e == std::wstring::npos) e = txt.size();
        std::wstring line = txt.substr(pos, e - pos);
        pos = e + 1;
        while (!line.empty() && (line.back() == L'\r' || line.back() == L' ')) line.pop_back();
        size_t eq = line.find(L'=');
        if (line.empty() || line[0] == L'#' || eq == std::wstring::npos) continue;
        std::wstring k = line.substr(0, eq), v = line.substr(eq + 1);
        while (!k.empty() && k.back() == L' ') k.pop_back();
        size_t a = v.find_first_not_of(L' ');
        v = a == std::wstring::npos ? L"" : v.substr(a);
        for (size_t i = 0; (i = v.find(L"\\n", i)) != std::wstring::npos;) v.replace(i, 2, L"\n");
        t[WideToUtf8(k)] = v;
    }
}

std::wstring Resource(const std::wstring& name) {
    HRSRC r = FindResourceW(nullptr, name.c_str(), L"LANG");
    if (!r) return {};
    HGLOBAL h = LoadResource(nullptr, r);
    std::string s((const char*)LockResource(h), SizeofResource(nullptr, r));
    if (s.size() >= 3 && s.compare(0, 3, "\xEF\xBB\xBF") == 0) s.erase(0, 3);
    return Utf8ToWide(s);
}

bool SafeCode(const std::wstring& c) {
    if (c.empty() || c.size() > 10) return false;
    for (wchar_t ch : c) if (!((ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') || ch == L'-')) return false;
    return true;
}

Table LoadTable(const std::wstring& code) {
    Table t;
    Parse(Resource(L"COMMON_" + code), t);
    Parse(Resource(L"APP_" + code), t);
    if (SafeCode(code)) Parse(Settings::ReadText(ExeDir() + L"\\lang\\" + code + L".txt"), t);
    return t;
}
}

const std::wstring& T(const char* key) {
    auto it = g_cur.find(key);
    if (it != g_cur.end()) return it->second;
    it = g_en.find(key);
    if (it != g_en.end()) return it->second;
    return g_en[key] = Utf8ToWide(key);
}

std::wstring TF(const char* key, std::initializer_list<std::wstring> args) {
    const std::wstring& f = T(key);
    std::wstring out;
    for (size_t i = 0; i < f.size(); ++i) {
        if (f[i] == L'{' && i + 2 < f.size() && f[i + 2] == L'}' && f[i + 1] >= L'0' && f[i + 1] <= L'9') {
            size_t n = f[i + 1] - L'0';
            if (n < args.size()) out += *(args.begin() + n);
            i += 2;
        } else out += f[i];
    }
    return out;
}

std::wstring TN(const char* key, int64_t n) {
    return TF((std::string(key) + (n == 1 ? ".one" : ".many")).c_str(), { std::to_wstring(n) });
}

namespace I18n {

std::vector<Language> Available() {
    std::vector<Language> v;
    auto add = [&](const std::wstring& code) {
        for (auto& l : v) if (_wcsicmp(l.code.c_str(), code.c_str()) == 0) return;
        Table t = LoadTable(code);
        auto it = t.find("lang.name");
        v.push_back({ code, it == t.end() ? code : it->second });
    };
    add(L"es"); add(L"en");
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((ExeDir() + L"\\lang\\*.txt").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do { std::wstring c = StemOf(fd.cFileName); if (SafeCode(c)) add(ToLower(c)); } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    return v;
}

void Load(const std::wstring& code) {
    std::wstring want = code;
    if (want.empty() || want == L"auto") {
        wchar_t loc[LOCALE_NAME_MAX_LENGTH] = L"en";
        ULONG n = 0, len = LOCALE_NAME_MAX_LENGTH;
        GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &n, loc, &len);
        want = ToLower(std::wstring(loc).substr(0, 2));
        bool known = false;
        for (auto& l : Available()) known |= l.code == want;
        if (!known) want = L"en";
    }
    if (g_en.empty()) g_en = LoadTable(L"en");
    g_cur = LoadTable(want);
    g_code = want;
}

const std::wstring& Current() { return g_code; }
}
