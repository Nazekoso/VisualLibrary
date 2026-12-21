#pragma once
#include "Tags.h"
#include <unordered_map>

struct sqlite3; struct sqlite3_stmt;

struct Playlist { int64_t id = 0; std::wstring name; std::vector<std::wstring> paths; };
struct Album { std::wstring key, name, artist; int year = 0; std::vector<Track*> tracks; int64_t added = 0; };
struct Group { std::wstring name; std::vector<Track*> tracks; int albums = 0; };   // artists, genres

// The music of the chosen folders in a small SQLite database. Everything here runs on the UI thread except reading tags.
class Library {
public:
    std::vector<std::wstring> folders;
    std::vector<Playlist> playlists;
    std::vector<Track*> all;                            // only library tracks, sorted by artist, album, disc, number
    std::vector<Album> albums;
    std::vector<Group> artists, genres;
    bool scanning = false; int scanDone = 0, scanTotal = 0;
    std::function<void()> changed;

    bool Load(const std::wstring& dbPath);
    void Shutdown();
    void AddFolder(const std::wstring& f);
    void RemoveFolder(const std::wstring& f);
    void Scan();
    Track* Find(const std::wstring& path);
    Track* Get(const std::wstring& path);               // also files outside the library (tags are read now)
    Track* ById(uint64_t id);
    void SetFav(Track* t, bool on);
    void Played(Track* t);
    void Reload(Track* t);                              // after editing its tags
    const Album* AlbumOf(const Track* t) const;
    static std::wstring AlbumKey(const Track& t);

    Playlist* PlaylistById(int64_t id);
    int64_t CreatePlaylist(const std::wstring& name, const std::vector<std::wstring>& paths = {});
    void SavePlaylist(const Playlist& p);
    void DeletePlaylist(int64_t id);

    std::vector<Track*> Favourites() const, Recent() const, MostPlayed() const, History() const;
    void ClearHistory();
private:
    struct Stmt;
    void Exec(const char* sql);
    void Save(const Track& t);
    Track* Insert(Track&& t);
    void Index();
    sqlite3* db_ = nullptr;
    std::unordered_map<std::wstring, std::unique_ptr<Track>> map_;   // lower-case path
    std::unordered_map<uint64_t, Track*> ids_;
    std::unordered_map<std::wstring, size_t> albumAt_;
    std::thread scan_;
    std::atomic<bool> cancel_{ false };
    bool again_ = false;
    FolderWatch watch_;
};
