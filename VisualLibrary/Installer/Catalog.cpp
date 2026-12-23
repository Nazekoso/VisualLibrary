#include <unknwn.h>
#include "Core.h"
#include <bcrypt.h>
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Json.h>

namespace vl {
const AppDef* FindApp(const std::wstring& id) { for (auto& a : kApps) if (id == a.id) return &a; return nullptr; }
const char* PublicKey() { return VL_KEY; }
std::wstring Repository() { return VL_REPO; }
std::wstring DefaultSource() { std::wstring r = Repository(); return r.empty() ? L"" : L"https://api.github.com/repos/" + r + L"/releases"; }

int CompareVersions(const std::wstring& a, const std::wstring& b) {
    const wchar_t *p = a.c_str(), *q = b.c_str();
    for (int i = 0; i < 4; ++i) {
        wchar_t *e, *f; unsigned long x = wcstoul(p, &e, 10), y = wcstoul(q, &f, 10);
        if (x != y) return x < y ? -1 : 1;
        p = *e == L'.' ? e + 1 : e; q = *f == L'.' ? f + 1 : f;
    }
    return 0;
}

static std::vector<UCHAR> Hex(const std::string& s) {
    std::vector<UCHAR> v; int hi = -1;
    for (char c : s) {
        int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0) continue;
        if (hi < 0) hi = d; else { v.push_back((UCHAR)(hi << 4 | d)); hi = -1; }
    }
    return v;
}

bool VerifySignature(const std::string& data, const std::string& sigHex, const std::string& pubHex) {
    auto sig = Hex(sigHex), pub = Hex(pubHex);
    if (sig.size() != 64 || pub.size() != 64) return false;
    UCHAR hash[32];
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, (PUCHAR)data.data(), (ULONG)data.size(), hash, 32) < 0) return false;
    std::vector<UCHAR> blob(sizeof(BCRYPT_ECCKEY_BLOB) + 64);
    *(BCRYPT_ECCKEY_BLOB*)blob.data() = { BCRYPT_ECDSA_PUBLIC_P256_MAGIC, 32 };
    memcpy(blob.data() + sizeof(BCRYPT_ECCKEY_BLOB), pub.data(), 64);
    BCRYPT_KEY_HANDLE k = nullptr;
    if (BCryptImportKeyPair(BCRYPT_ECDSA_P256_ALG_HANDLE, nullptr, BCRYPT_ECCPUBLIC_BLOB, &k, blob.data(), (ULONG)blob.size(), 0) < 0) return false;
    bool ok = BCryptVerifySignature(k, nullptr, hash, 32, sig.data(), 64, 0) == 0;
    BCryptDestroyKey(k);
    return ok;
}

static bool PlainName(const std::wstring& s) {
    return !s.empty() && s.size() < 128 && s[0] != L'.' && s.find_first_not_of(L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-") == std::wstring::npos;
}

bool ParseCatalog(const std::string& json, std::vector<Release>& out) {
    using namespace winrt::Windows::Data::Json;
    out.clear();
    try {
        JsonObject o = JsonObject::Parse(winrt::hstring(Utf8ToWide(json)));
        if (o.GetNamedNumber(L"format") != 1) return false;
        for (auto v : o.GetNamedArray(L"apps")) {
            JsonObject a = v.GetObject(); Release r;
            auto s = [&](const wchar_t* k) { return std::wstring(a.GetNamedString(k)); };
            r.id = s(L"id"); r.version = s(L"version"); r.package = s(L"package"); r.exe = s(L"exe"); r.sha256 = ToLower(s(L"sha256"));
            double size = a.GetNamedNumber(L"size"), inst = a.GetNamedNumber(L"installedSize");
            if (!FindApp(r.id) && r.id != kSelf.id) continue;                                   // a product this version does not know
            if (!PlainName(r.package) || !PlainName(r.exe) || !PlainName(r.version) || r.sha256.size() != 64 || !(size >= 1 && size < 2147483648.0) || !(inst >= 1 && inst < 1e12)) { out.clear(); return false; }
            r.size = (uint64_t)size; r.installed = (uint64_t)inst;
            if (a.HasKey(L"notes")) { JsonObject n = a.GetNamedObject(L"notes"); r.notesEs = n.GetNamedString(L"es", L""); r.notesEn = n.GetNamedString(L"en", L""); }
            out.push_back(r);
        }
        return true;
    } catch (const winrt::hresult_error&) { out.clear(); return false; }
}

Result LoadCatalog(const std::wstring& source, const std::string& pub, std::vector<Release>& out) {
    Control c; std::string json, sig;
    if (Result r = FetchSmall(source, L"catalog.json", 1 << 20, json, c); !r) return r;
    if (Result r = FetchSmall(source, L"catalog.sig", 4096, sig, c); !r) return r;
    if (!VerifySignature(json, sig, pub)) return { Err::Signature };
    if (!ParseCatalog(json, out)) return { Err::Package };
    for (auto& r : out) { r.source = source; r.json = json; r.sig = sig; }
    return {};
}

Result LoadReleases(const std::wstring& source, const std::string& pub, bool beta, const std::wstring& id, std::vector<Release>& out) {
    out.clear();
    const std::wstring tail = L"/releases", api = L"https://api.github.com/repos/";
    if (source.compare(0, 4, L"http") != 0 || source.size() < tail.size() || source.compare(source.size() - tail.size(), tail.size(), tail) != 0) {
        Result r = LoadCatalog(source, pub, out);
        if (!id.empty()) std::erase_if(out, [&](auto& x) { return x.id != id; });
        return r;
    }
    // shortcut: only the last 100 releases are looked at; follow the pages if a product ever goes that long without one.
    Control c; std::string json;
    if (Result r = FetchSmall(source.substr(0, source.size() - tail.size()), L"releases?per_page=100", 8 << 20, json, c); !r) return r;
    const std::wstring files = (source.compare(0, api.size(), api) == 0 ? L"https://github.com/" + source.substr(api.size()) : source) + L"/download/";
    struct Best { std::wstring id, tag, version; bool beta = false; };
    std::vector<Best> best;
    for (auto& a : kApps) best.push_back({ a.id });
    best.push_back({ kSelf.id });
    using namespace winrt::Windows::Data::Json;
    try {
        for (auto v : JsonArray::Parse(winrt::hstring(Utf8ToWide(json)))) {
            JsonObject o = v.GetObject(); std::wstring tag(o.GetNamedString(L"tag_name")); bool pre = o.GetNamedBoolean(L"prerelease");
            // The installer's beta is shown as GitHub's latest release, so the tag decides too.
            pre = pre || tag.ends_with(L"-beta") || tag.ends_with(L"-alpha");
            if (o.GetNamedBoolean(L"draft", false) || (pre && !beta) || !PlainName(tag)) continue;
            for (auto& b : best) {
                std::wstring head = ToLower(b.id) + L"-v";                       // tags: <product>-v<version>[-beta]
                if ((!id.empty() && b.id != id) || tag.compare(0, head.size(), head) != 0) continue;
                std::wstring ver = tag.substr(head.size(), tag.find(L'-', head.size()) - head.size());
                if (!ver.empty() && iswdigit(ver[0]) && (b.tag.empty() || CompareVersions(ver, b.version) > 0)) { b.tag = tag; b.version = ver; b.beta = pre; }
            }
        }
    } catch (const winrt::hresult_error&) { return { Err::Package }; }
    Result last{ Err::Missing };
    for (auto& b : best) {
        if (b.tag.empty()) continue;
        std::vector<Release> one;
        if (Result r = LoadCatalog(files + b.tag, pub, one); !r) { last = r; continue; }
        // What counts is the signed catalogue: the tag must say the same.
        auto it = std::find_if(one.begin(), one.end(), [&](auto& x) { return x.id == b.id && x.version == b.version; });
        if (it == one.end()) { last = { Err::Package }; continue; }
        it->beta = b.beta; out.push_back(*it);
    }
    return out.empty() ? last : Result{};
}
}
