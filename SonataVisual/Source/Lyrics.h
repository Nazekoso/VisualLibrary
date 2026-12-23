#pragma once
#include <string>
#include <vector>

// Words of a song: a .lrc file next to it (same name), or the lyrics saved inside the file.
// Timed lines ([mm:ss.xx]) follow the music; plain text is shown as it is.
struct LyricLine { int ms = -1; std::wstring text; };
struct Lyrics {
    std::vector<LyricLine> lines;
    bool timed = false;
    bool empty() const { return lines.empty(); }
    int At(int ms) const;               // index of the line being sung, -1 before the first
};
Lyrics ParseLyrics(const std::wstring& text);
Lyrics LoadLyrics(const std::wstring& songPath);    // reads the disk: not on the UI thread
