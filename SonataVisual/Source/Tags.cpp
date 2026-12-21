#include "Tags.h"
#include "../../Shared/CommonInfrastructure/Log.h"
#pragma warning(push, 0)
#include <fileref.h>
#include <tag.h>
#include <tpropertymap.h>
#include <tvariant.h>
#include <flacproperties.h>
#include <mp4properties.h>
#include <wavproperties.h>
#include <aiffproperties.h>
#pragma warning(pop)
#include <fstream>

using namespace TagLib;

static float Number(const String& s) { return (float)_wtof(s.toWString().c_str()); }
static std::wstring First(const PropertyMap& m, const char* k) { auto it = m.find(k); return it != m.end() && !it->second.isEmpty() ? it->second.front().toWString() : L""; }

bool ReadTags(const std::wstring& path, Track& t) {
    t.path = path;
    try {
        FileRef f(path.c_str(), true, AudioProperties::Average);
        if (f.isNull()) return false;
        if (Tag* g = f.tag()) { t.title = g->title().toWString(); t.artist = g->artist().toWString(); t.album = g->album().toWString(); t.genre = g->genre().toWString(); t.year = g->year(); t.no = g->track(); }
        PropertyMap m = f.properties();
        t.albumArtist = First(m, "ALBUMARTIST");
        t.disc = _wtoi(First(m, "DISCNUMBER").c_str());
        auto rg = [&](const char* k, float& v) { auto it = m.find(k); if (it == m.end() || it->second.isEmpty()) return false; v = Number(it->second.front()); return true; };
        t.hasRgTrack = rg("REPLAYGAIN_TRACK_GAIN", t.rgTrack); t.hasRgAlbum = rg("REPLAYGAIN_ALBUM_GAIN", t.rgAlbum);
        rg("REPLAYGAIN_TRACK_PEAK", t.rgTrackPeak); rg("REPLAYGAIN_ALBUM_PEAK", t.rgAlbumPeak);
        if (float q; !t.hasRgTrack && rg("R128_TRACK_GAIN", q)) { t.rgTrack = q / 256 + 5; t.hasRgTrack = true; }   // Opus refers to -23 LUFS, ReplayGain to -18
        if (float q; !t.hasRgAlbum && rg("R128_ALBUM_GAIN", q)) { t.rgAlbum = q / 256 + 5; t.hasRgAlbum = true; }
        if (AudioProperties* a = f.audioProperties()) {
            t.ms = a->lengthInMilliseconds(); t.rate = a->sampleRate(); t.kbps = a->bitrate();
            if (auto* p = dynamic_cast<FLAC::Properties*>(a)) t.bits = p->bitsPerSample();
            else if (auto* w = dynamic_cast<RIFF::WAV::Properties*>(a)) t.bits = w->bitsPerSample();
            else if (auto* i = dynamic_cast<RIFF::AIFF::Properties*>(a)) t.bits = i->bitsPerSample();
            else if (auto* q = dynamic_cast<MP4::Properties*>(a)) { if (q->codec() == MP4::Properties::ALAC) { t.codec = L"ALAC"; t.bits = q->bitsPerSample(); } else t.codec = L"AAC"; }
        }
        if (t.codec.empty()) { t.codec = ExtOf(path); CharUpperBuffW(t.codec.data(), (DWORD)t.codec.size()); if (t.codec == L"OGG" || t.codec == L"OGA") t.codec = L"Ogg"; }
        for (auto* s : { &t.title, &t.artist, &t.albumArtist, &t.album, &t.genre }) { for (auto& c : *s) if (c < 32) c = L' '; while (!s->empty() && s->back() == L' ') s->pop_back(); }
        return t.ms > 0;
    } catch (std::exception const&) { return false; }
}

bool WriteTags(const std::wstring& path, const TagEdit& e) {
    try {
        FileRef f(path.c_str(), false);
        if (f.isNull() || !f.tag()) return false;
        PropertyMap m = f.properties();                 // keeps every field this editor does not know
        auto set = [&](const char* k, const std::wstring& v) { if (v.empty()) m.erase(k); else m.replace(k, StringList(String(v))); };
        set("TITLE", e.title); set("ARTIST", e.artist); set("ALBUMARTIST", e.albumArtist); set("ALBUM", e.album); set("GENRE", e.genre); set("DATE", e.year);
        std::wstring old = First(m, "TRACKNUMBER"), total = old.find(L'/') != std::wstring::npos ? old.substr(old.find(L'/')) : L"";
        set("TRACKNUMBER", e.no.empty() ? L"" : e.no + total);
        f.setProperties(m);
        return f.save();
    } catch (std::exception const&) { return false; }
}

std::vector<uint8_t> CoverData(const std::wstring& path) {
    try {
        FileRef f(path.c_str(), false);
        if (!f.isNull()) {
            auto pics = f.complexProperties("PICTURE");
            const VariantMap* best = nullptr;
            for (auto& p : pics) if (!best || p.value("pictureType").toString() == "Front Cover") { best = &p; if (p.value("pictureType").toString() == "Front Cover") break; }
            if (best) { ByteVector d = best->value("data").toByteVector(); if (d.size() > 16) return { d.begin(), d.end() }; }
        }
    } catch (std::exception const&) {}
    std::wstring dir = path.substr(0, path.find_last_of(L'\\') + 1);
    for (auto n : { L"cover.jpg", L"folder.jpg", L"cover.png", L"front.jpg", L"folder.png" }) {
        std::ifstream in(dir + n, std::ios::binary | std::ios::ate);
        if (!in) continue;
        auto len = (size_t)in.tellg();
        if (len < 16 || len > (32u << 20)) continue;
        std::vector<uint8_t> v(len); in.seekg(0); in.read((char*)v.data(), (std::streamsize)len);
        return v;
    }
    return {};
}
Pixels CoverPixels(const std::wstring& path, UINT size) { auto d = CoverData(path); return d.empty() ? Pixels{} : DecodeImageMemory(d.data(), d.size(), size); }
