#include "Lyrics.h"
#include <windows.h>
#include <algorithm>
#include <fstream>
#include <iterator>
#pragma warning(push, 0)
#include <fileref.h>
#include <tpropertymap.h>
#pragma warning(pop)

int Lyrics::At(int ms) const {
    if (!timed) return -1;
    int i = -1;
    for (size_t k = 0; k < lines.size() && lines[k].ms <= ms; ++k) i = (int)k;
    return i;
}

// [mm:ss], [mm:ss.x], [mm:ss.xx], [mm:ss.xxx] or [mm:ss:xx]; -1 if it is not a time
static int TimeTag(const std::wstring& s) {
    int m = 0, sec = 0, n = 0; size_t i = 0;
    while (i < s.size() && iswdigit(s[i])) m = m * 10 + (s[i++] - L'0'), ++n;
    if (!n || i >= s.size() || s[i++] != L':') return -1;
    n = 0; while (i < s.size() && iswdigit(s[i])) sec = sec * 10 + (s[i++] - L'0'), ++n;
    if (n != 2) return -1;
    int frac = 0;
    if (i < s.size() && (s[i] == L'.' || s[i] == L':')) {
        ++i; int digits = 0;
        while (i < s.size() && iswdigit(s[i])) { if (digits < 3) frac = frac * 10 + (s[i] - L'0'), ++digits; ++i; }
        while (digits && digits < 3) frac *= 10, ++digits;
    }
    return i == s.size() ? (m * 60 + sec) * 1000 + frac : -1;
}

Lyrics ParseLyrics(const std::wstring& text) {
    Lyrics l; int offset = 0;
    std::vector<LyricLine> plain;
    size_t p = 0;
    while (p <= text.size()) {
        size_t e = text.find(L'\n', p); if (e == std::wstring::npos) e = text.size();
        std::wstring line = text.substr(p, e - p); p = e + 1;
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        std::vector<int> times; size_t i = 0;
        while (i < line.size() && line[i] == L'[') {
            size_t c = line.find(L']', i); if (c == std::wstring::npos) break;
            std::wstring tag = line.substr(i + 1, c - i - 1);
            int t = TimeTag(tag);
            if (t >= 0) times.push_back(t);
            else if (tag.compare(0, 7, L"offset:") == 0) offset = _wtoi(tag.c_str() + 7);
            else if (tag.find(L':') == std::wstring::npos) break;    // a bracket that belongs to the words
            i = c + 1;
        }
        std::wstring words = line.substr(i);
        while (!words.empty() && iswspace(words.front())) words.erase(words.begin());
        while (!words.empty() && iswspace(words.back())) words.pop_back();
        // Word-by-word tags (<mm:ss.xx>) are dropped: the line is what is shown.
        for (size_t a; (a = words.find(L'<')) != std::wstring::npos;) { size_t b = words.find(L'>', a); if (b == std::wstring::npos || TimeTag(words.substr(a + 1, b - a - 1)) < 0) break; words.erase(a, b - a + 1); }
        for (int t : times) l.lines.push_back({ t, words });
        if (times.empty() && i == 0) plain.push_back({ -1, words });
        if (p > text.size()) break;
    }
    if (!l.lines.empty()) {
        // offset: positive shows the words earlier
        for (auto& x : l.lines) x.ms = std::max(0, x.ms - offset);
        std::stable_sort(l.lines.begin(), l.lines.end(), [](auto& a, auto& b) { return a.ms < b.ms; });
        l.timed = true;
    } else {
        while (!plain.empty() && plain.back().text.empty()) plain.pop_back();
        while (!plain.empty() && plain.front().text.empty()) plain.erase(plain.begin());
        l.lines = std::move(plain);
    }
    return l;
}

// UTF-16 with its mark, UTF-8, or the system's code page for old files
static std::wstring Decode(const std::string& b) {
    if (b.size() >= 2 && (uint8_t)b[0] == 0xFF && (uint8_t)b[1] == 0xFE) return std::wstring((const wchar_t*)(b.data() + 2), (b.size() - 2) / 2);
    size_t s = b.size() >= 3 && (uint8_t)b[0] == 0xEF && (uint8_t)b[1] == 0xBB && (uint8_t)b[2] == 0xBF ? 3 : 0;
    for (UINT cp : { (UINT)CP_UTF8, (UINT)CP_ACP }) {
        int n = MultiByteToWideChar(cp, cp == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0, b.data() + s, (int)(b.size() - s), nullptr, 0);
        if (n <= 0) continue;
        std::wstring w(n, 0); MultiByteToWideChar(cp, 0, b.data() + s, (int)(b.size() - s), w.data(), n);
        return w;
    }
    return {};
}

Lyrics LoadLyrics(const std::wstring& song) {
    size_t dot = song.find_last_of(L'.'), slash = song.find_last_of(L'\\');
    std::wstring stem = dot != std::wstring::npos && (slash == std::wstring::npos || dot > slash) ? song.substr(0, dot) : song;
    std::ifstream in(stem + L".lrc", std::ios::binary);
    if (in) {
        std::string b((std::istreambuf_iterator<char>(in)), {});
        if (b.size() < (2 << 20)) if (Lyrics l = ParseLyrics(Decode(b)); !l.empty()) return l;
    }
    try {
        TagLib::FileRef f(song.c_str(), false);
        if (!f.isNull()) {
            auto m = f.properties(); auto it = m.find("LYRICS");
            if (it != m.end() && !it->second.isEmpty()) return ParseLyrics(it->second.front().toWString());
        }
    } catch (std::exception const&) {}
    return {};
}
