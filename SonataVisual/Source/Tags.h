#pragma once
#include "../../Shared/WindowsIntegration/Files.h"

struct Track {
    std::wstring path, title, artist, albumArtist, album, genre, codec;
    int year = 0, no = 0, disc = 0, ms = 0, rate = 0, bits = 0, kbps = 0;
    int64_t size = 0, time = 0, added = 0, lastPlay = 0;
    int plays = 0;
    bool fav = false, inLibrary = false;
    float rgTrack = 0, rgAlbum = 0, rgTrackPeak = 0, rgAlbumPeak = 0;   // dB and linear peaks
    bool hasRgTrack = false, hasRgAlbum = false;
    std::wstring key;           // lower-case text for searching
    uint64_t id = 0;            // MakeId(path): what the audio engine reports
    std::wstring Title() const { return title.empty() ? StemOf(path) : title; }
    const std::wstring& Artist() const { return artist.empty() ? albumArtist : artist; }
    const std::wstring& AlbumArtist() const { return albumArtist.empty() ? artist : albumArtist; }
};

bool ReadTags(const std::wstring& path, Track& t);                      // technical data and texts; false if unreadable
struct TagEdit { std::wstring title, artist, albumArtist, album, genre, year, no; };
bool WriteTags(const std::wstring& path, const TagEdit& e);
std::vector<uint8_t> CoverData(const std::wstring& path);               // embedded picture, or cover.jpg/folder.jpg next to it
Pixels CoverPixels(const std::wstring& path, UINT size);
