#include "Library.h"
#include "Audio.h"
#include "../../Shared/DesignSystem/Ui.h"
#include "../../Shared/CommonInfrastructure/Log.h"
#include <winsqlite/winsqlite3.h>
#include <ctime>
#include <map>

struct Library::Stmt {
    sqlite3_stmt* s = nullptr; int n = 0;
    Stmt(sqlite3* db, const char* sql) { if (sqlite3_prepare_v2(db, sql, -1, &s, nullptr) != SQLITE_OK) Log("db", sqlite3_errmsg(db)); }
    ~Stmt() { sqlite3_finalize(s); }
    Stmt& operator<<(const std::wstring& v) { sqlite3_bind_text16(s, ++n, v.c_str(), (int)(v.size() * 2), SQLITE_TRANSIENT); return *this; }
    Stmt& operator<<(int64_t v) { sqlite3_bind_int64(s, ++n, v); return *this; }
    Stmt& operator<<(int v) { return *this << (int64_t)v; }
    Stmt& operator<<(double v) { sqlite3_bind_double(s, ++n, v); return *this; }
    bool Step() { return s && sqlite3_step(s) == SQLITE_ROW; }
    std::wstring Text(int c) { auto* p = (const wchar_t*)sqlite3_column_text16(s, c); return p ? p : L""; }
    int64_t Int(int c) { return sqlite3_column_int64(s, c); }
    double Real(int c) { return sqlite3_column_double(s, c); }
};

void Library::Exec(const char* sql) { char* e = nullptr; if (db_ && sqlite3_exec(db_, sql, nullptr, nullptr, &e) != SQLITE_OK) { Log("db", e ? e : "error"); sqlite3_free(e); } }


bool Library::Load(const std::wstring& dbPath) {
    auto open = [&] {
        if (sqlite3_open16(dbPath.c_str(), &db_) != SQLITE_OK) return false;
        sqlite3_busy_timeout(db_, 2000);
        return sqlite3_exec(db_, "PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL; PRAGMA schema_version;", nullptr, nullptr, nullptr) == SQLITE_OK;
    };
    if (!open()) {                                      // damaged file: set it aside, never delete it
        sqlite3_close(db_); db_ = nullptr;
        MoveFileExW(dbPath.c_str(), (dbPath + L".damaged").c_str(), MOVEFILE_REPLACE_EXISTING);
        Log("db", "damaged database set aside");
        if (!open()) return false;
    }
    Exec("CREATE TABLE IF NOT EXISTS folders(path TEXT PRIMARY KEY);"
         "CREATE TABLE IF NOT EXISTS tracks(path TEXT PRIMARY KEY, title TEXT, artist TEXT, albumArtist TEXT, album TEXT, genre TEXT, codec TEXT, year INT, no INT, disc INT, ms INT, rate INT, bits INT, kbps INT,"
         " size INT, time INT, added INT, lastPlay INT, plays INT, fav INT, inLib INT, rgT REAL, rgA REAL, pkT REAL, pkA REAL, rgHas INT);"
         "CREATE TABLE IF NOT EXISTS playlists(id INTEGER PRIMARY KEY, name TEXT);"
         "CREATE TABLE IF NOT EXISTS entries(playlist INT, pos INT, path TEXT, PRIMARY KEY(playlist, pos)) WITHOUT ROWID;"
         "PRAGMA user_version=1;");
    { Stmt q(db_, "SELECT path FROM folders ORDER BY rowid"); while (q.Step()) folders.push_back(q.Text(0)); }
    { Stmt q(db_, "SELECT * FROM tracks");
      while (q.Step()) {
        Track t; int c = 0;
        t.path = q.Text(c++); t.title = q.Text(c++); t.artist = q.Text(c++); t.albumArtist = q.Text(c++); t.album = q.Text(c++); t.genre = q.Text(c++); t.codec = q.Text(c++);
        for (int* p : { &t.year, &t.no, &t.disc, &t.ms, &t.rate, &t.bits, &t.kbps }) *p = (int)q.Int(c++);
        for (int64_t* p : { &t.size, &t.time, &t.added, &t.lastPlay }) *p = q.Int(c++);
        t.plays = (int)q.Int(c++); t.fav = q.Int(c++) != 0; t.inLibrary = q.Int(c++) != 0;
        for (float* p : { &t.rgTrack, &t.rgAlbum, &t.rgTrackPeak, &t.rgAlbumPeak }) *p = (float)q.Real(c++);
        int h = (int)q.Int(c); t.hasRgTrack = h & 1; t.hasRgAlbum = h & 2;
        Insert(std::move(t));
      } }
    { Stmt q(db_, "SELECT id, name FROM playlists ORDER BY name COLLATE NOCASE"); while (q.Step()) playlists.push_back({ q.Int(0), q.Text(1), {} }); }
    for (auto& p : playlists) { Stmt q(db_, "SELECT path FROM entries WHERE playlist=? ORDER BY pos"); q << p.id; while (q.Step()) p.paths.push_back(q.Text(0)); }
    Index();
    Scan();
    return true;
}

void Library::Shutdown() {
    cancel_ = true;
    watch_.Stop();
    if (scan_.joinable()) scan_.join();
    if (db_) sqlite3_close(db_);
    db_ = nullptr;
}

Track* Library::Insert(Track&& t) {
    t.id = MakeId(t.path);
    t.key = ToLower(t.Title() + L"\n" + t.artist + L"\n" + t.albumArtist + L"\n" + t.album + L"\n" + t.genre);
    auto& slot = map_[ToLower(t.path)];
    if (slot) { *slot = std::move(t); } else slot = std::make_unique<Track>(std::move(t));   // the address stays valid for the queue
    ids_[slot->id] = slot.get();
    return slot.get();
}

void Library::Save(const Track& t) {
    Stmt q(db_, "INSERT OR REPLACE INTO tracks VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)");
    q << t.path << t.title << t.artist << t.albumArtist << t.album << t.genre << t.codec << t.year << t.no << t.disc << t.ms << t.rate << t.bits << t.kbps << t.size << t.time << t.added << t.lastPlay
      << t.plays << (int)t.fav << (int)t.inLibrary << (double)t.rgTrack << (double)t.rgAlbum << (double)t.rgTrackPeak << (double)t.rgAlbumPeak << (t.hasRgTrack ? 1 : 0) + (t.hasRgAlbum ? 2 : 0);
    q.Step();
}

std::wstring Library::AlbumKey(const Track& t) {
    // Same album title in one folder counts as one album even when every song has another artist.
    std::wstring who = t.albumArtist.empty() ? t.path.substr(0, t.path.find_last_of(L'\\')) : t.albumArtist;
    return ToLower(t.album.empty() ? L"\x1" : t.album + L"\n" + who);
}

void Library::Index() {
    all.clear(); albums.clear(); albumAt_.clear(); artists.clear(); genres.clear();
    for (auto& [k, t] : map_) if (t->inLibrary) all.push_back(t.get());
    std::sort(all.begin(), all.end(), [](Track* a, Track* b) {
        if (int c = CompareNatural(a->AlbumArtist(), b->AlbumArtist())) return c < 0;
        if (a->year != b->year) return a->year < b->year;
        if (int c = CompareNatural(a->album, b->album)) return c < 0;
        if (a->disc != b->disc) return a->disc < b->disc;
        if (a->no != b->no) return a->no < b->no;
        return CompareNatural(a->path, b->path) < 0;
    });
    std::map<std::wstring, Group> ar, ge;
    for (Track* t : all) {
        if (!t->album.empty()) {
            auto k = AlbumKey(*t);
            auto [it, isNew] = albumAt_.try_emplace(k, albums.size());
            if (isNew) albums.push_back({ k, t->album, t->AlbumArtist(), t->year, {}, 0 });
            Album& a = albums[it->second];
            if (a.artist != t->AlbumArtist() && t->albumArtist.empty()) a.artist = L"\x1";   // various artists
            a.tracks.push_back(t); a.added = std::max(a.added, t->added); if (!a.year) a.year = t->year;
        }
        if (!t->AlbumArtist().empty()) { auto& g = ar[ToLower(t->AlbumArtist())]; g.name = t->AlbumArtist(); g.tracks.push_back(t); }
        if (!t->genre.empty()) { auto& g = ge[ToLower(t->genre)]; g.name = t->genre; g.tracks.push_back(t); }
    }
    auto put = [](std::map<std::wstring, Group>& m, std::vector<Group>& v) { for (auto& [k, g] : m) v.push_back(std::move(g)); std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return CompareNatural(a.name, b.name) < 0; }); };
    put(ar, artists); put(ge, genres);
    for (auto& g : artists) { std::wstring last; for (Track* t : g.tracks) if (!t->album.empty() && t->album != last) { last = t->album; ++g.albums; } }
    std::sort(albums.begin(), albums.end(), [](auto& a, auto& b) { int c = CompareNatural(a.name, b.name); return c ? c < 0 : a.key < b.key; });
    for (size_t i = 0; i < albums.size(); ++i) albumAt_[albums[i].key] = i;
    if (changed) changed();
}

void Library::AddFolder(const std::wstring& f) {
    for (auto& x : folders) if (_wcsicmp(x.c_str(), f.c_str()) == 0) return;
    folders.push_back(f);
    { Stmt q(db_, "INSERT OR IGNORE INTO folders VALUES(?)"); q << f; q.Step(); }
    Scan();
}
void Library::RemoveFolder(const std::wstring& f) { std::erase(folders, f); { Stmt q(db_, "DELETE FROM folders WHERE path=?"); q << f; q.Step(); } Scan(); }

void Library::Scan() {
    if (scanning) { again_ = true; cancel_ = true; return; }
    if (scan_.joinable()) scan_.join();
    watch_.Watch(folders, [this] { Scan(); });
    scanning = true; cancel_ = false; scanDone = scanTotal = 0;
    auto known = std::make_shared<std::unordered_map<std::wstring, std::pair<int64_t, int64_t>>>();
    for (auto& [k, t] : map_) if (t->ms > 0) (*known)[k] = { t->size, t->time };
    scan_ = std::thread([this, roots = OutermostFolders(folders), known] {
        std::vector<FoundFile> found;
        auto alive = std::make_shared<std::unordered_map<std::wstring, bool>>();
        auto offline = std::make_shared<std::vector<std::wstring>>();
        for (auto& r : roots) if (IsDirectory(r)) FindFilesIn(r, IsAudioExt, found, cancel_); else offline->push_back(ToLower(r) + L"\\");   // a disconnected disk keeps its songs
        std::vector<const FoundFile*> todo;
        for (auto& f : found) { auto k = ToLower(f.path); (*alive)[k] = true; auto it = known->find(k); if (it == known->end() || it->second != std::pair{ f.size, f.time }) todo.push_back(&f); }
        Host::Post([this, n = (int)todo.size()] { scanTotal = n; Host::Invalidate(); });
        auto batch = std::make_shared<std::vector<Track>>();
        auto send = [&] {
            Host::Post([this, batch] {
                Exec("BEGIN");
                for (auto& t : *batch) {
                    if (Track* o = Find(t.path)) { t.fav = o->fav; t.plays = o->plays; t.lastPlay = o->lastPlay; t.added = o->added; }
                    if (!t.added) t.added = time(nullptr);
                    Save(*Insert(std::move(t)));
                }
                Exec("COMMIT");
                scanDone += (int)batch->size();
                Index();
            });
            batch = std::make_shared<std::vector<Track>>();
        };
        double last = GetTickCount64() / 1000.0;
        for (auto* f : todo) {
            if (cancel_) break;
            Track t;
            if (!ReadTags(f->path, t)) { t.path = f->path; t.codec = ExtOf(f->path); }   // still listed by file name
            t.size = f->size; t.time = f->time; t.inLibrary = true;
            batch->push_back(std::move(t));
            double now = GetTickCount64() / 1000.0;
            if (batch->size() >= 500 || now - last > 1.0) { send(); last = now; }
        }
        if (!batch->empty()) send();
        bool complete = !cancel_;
        Host::Post([this, alive, offline, complete] {
            scanning = false;
            if (complete) {
                bool diff = false;
                Exec("BEGIN");
                for (auto& [k, t] : map_) {
                    bool in = alive->count(k) > 0;
                    if (!in && t->inLibrary) for (auto& o : *offline) if (k.compare(0, o.size(), o) == 0) in = true;
                    if (in != t->inLibrary) { t->inLibrary = in; diff = true; Save(*t); }    // favourites and counts survive if the file comes back
                }
                Exec("COMMIT");
                if (diff) Index();
            }
            if (again_) { again_ = false; Scan(); return; }
            if (changed) changed();
        });
    });
    if (changed) changed();
}

Track* Library::Find(const std::wstring& path) { auto it = map_.find(ToLower(path)); return it == map_.end() ? nullptr : it->second.get(); }
Track* Library::ById(uint64_t id) { auto it = ids_.find(id); return it == ids_.end() ? nullptr : it->second; }
Track* Library::Get(const std::wstring& path) {
    if (Track* t = Find(path)) return t;
    Track t;
    if (!ReadTags(path, t)) { t.path = path; t.codec = ExtOf(path); }
    return Insert(std::move(t));                        // kept in memory; saved only when played or marked
}
void Library::SetFav(Track* t, bool on) { t->fav = on; Save(*t); if (changed) changed(); }
void Library::Played(Track* t) { ++t->plays; t->lastPlay = time(nullptr); Save(*t); if (changed) changed(); }
void Library::Reload(Track* t) {
    Track n; bool lib = t->inLibrary;
    if (!ReadTags(t->path, n)) return;
    WIN32_FILE_ATTRIBUTE_DATA d{}; GetFileAttributesExW(t->path.c_str(), GetFileExInfoStandard, &d);
    n.size = ((int64_t)d.nFileSizeHigh << 32) | d.nFileSizeLow; n.time = ((int64_t)d.ftLastWriteTime.dwHighDateTime << 32) | d.ftLastWriteTime.dwLowDateTime;
    n.fav = t->fav; n.plays = t->plays; n.lastPlay = t->lastPlay; n.added = t->added; n.inLibrary = lib;
    Save(*Insert(std::move(n)));
    Index();
}
const Album* Library::AlbumOf(const Track* t) const { auto it = albumAt_.find(AlbumKey(*t)); return it == albumAt_.end() || t->album.empty() ? nullptr : &albums[it->second]; }

Playlist* Library::PlaylistById(int64_t id) { for (auto& p : playlists) if (p.id == id) return &p; return nullptr; }
int64_t Library::CreatePlaylist(const std::wstring& name, const std::vector<std::wstring>& paths) {
    { Stmt q(db_, "INSERT INTO playlists(name) VALUES(?)"); q << name; q.Step(); }
    Playlist p{ sqlite3_last_insert_rowid(db_), name, paths };
    SavePlaylist(p);
    playlists.push_back(p);
    std::sort(playlists.begin(), playlists.end(), [](auto& a, auto& b) { return CompareNatural(a.name, b.name) < 0; });
    return p.id;
}
void Library::SavePlaylist(const Playlist& p) {
    Exec("BEGIN");
    { Stmt q(db_, "UPDATE playlists SET name=? WHERE id=?"); q << p.name << p.id; q.Step(); }
    { Stmt q(db_, "DELETE FROM entries WHERE playlist=?"); q << p.id; q.Step(); }
    int i = 0;
    for (auto& s : p.paths) { Stmt q(db_, "INSERT INTO entries VALUES(?,?,?)"); q << p.id << i++ << s; q.Step(); }
    Exec("COMMIT");
}
void Library::DeletePlaylist(int64_t id) {
    { Stmt q(db_, "DELETE FROM playlists WHERE id=?"); q << id; q.Step(); }
    { Stmt q(db_, "DELETE FROM entries WHERE playlist=?"); q << id; q.Step(); }
    std::erase_if(playlists, [id](auto& p) { return p.id == id; });
}

template <class F, class L> static std::vector<Track*> Pick(const std::unordered_map<std::wstring, std::unique_ptr<Track>>& m, F ok, L less, size_t max) {
    std::vector<Track*> v;
    for (auto& [k, t] : m) if (ok(*t)) v.push_back(t.get());
    std::sort(v.begin(), v.end(), [&](Track* a, Track* b) { return less(*a, *b); });
    if (v.size() > max) v.resize(max);
    return v;
}
std::vector<Track*> Library::Favourites() const { return Pick(map_, [](auto& t) { return t.fav; }, [](auto& a, auto& b) { return CompareNatural(a.Title(), b.Title()) < 0; }, SIZE_MAX); }
std::vector<Track*> Library::Recent() const { return Pick(map_, [](auto& t) { return t.inLibrary; }, [](auto& a, auto& b) { return a.added != b.added ? a.added > b.added : CompareNatural(a.path, b.path) < 0; }, 200); }
std::vector<Track*> Library::MostPlayed() const { return Pick(map_, [](auto& t) { return t.plays > 0; }, [](auto& a, auto& b) { return a.plays != b.plays ? a.plays > b.plays : a.lastPlay > b.lastPlay; }, 100); }
std::vector<Track*> Library::History() const { return Pick(map_, [](auto& t) { return t.lastPlay > 0; }, [](auto& a, auto& b) { return a.lastPlay > b.lastPlay; }, 200); }
void Library::ClearHistory() { for (auto& [k, t] : map_) { t->plays = 0; t->lastPlay = 0; } Exec("UPDATE tracks SET plays=0, lastPlay=0"); if (changed) changed(); }
