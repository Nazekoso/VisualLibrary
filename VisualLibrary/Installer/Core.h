#pragma once
#include "../../Shared/CommonInfrastructure/Common.h"

// Everything the installer does, without any interface. Used by Visual Library, by each app's uninstaller and by the tests.
namespace vl {

struct AppDef { const wchar_t* id; const wchar_t* name; };
inline constexpr AppDef kApps[] = { { L"LummyVisual", L"Lummy Visual" }, { L"SonataVisual", L"Sonata Visual" }, { L"FramedVisual", L"Framed Visual" } };
inline constexpr AppDef kSelf{ L"VisualLibrary", L"Visual Library" };
const AppDef* FindApp(const std::wstring& id);
const char* PublicKey();               // checks the signature of everything that is downloaded
std::wstring Repository();             // "<owner>/<repository>" on GitHub (repository.txt), empty if there is none

// Where things go. The real profile, or a closed folder (--data-dir) that leaves the user's Windows alone.
struct Env {
    std::wstring data;                 // Visual Library's own folder
    std::wstring startMenu, desktop;   // folders for the shortcuts
    std::wstring appData;              // parent of each app's data folder
    bool real = false;                 // registry entries and Recycle Bin
    std::wstring DefaultBase() const;  // where the apps go unless the user chooses another folder
};
Env RealEnv();
Env FolderEnv(const std::wstring& dir);

enum class Err { None, Cancelled, NoSource, Offline, Server, Missing, Signature, Hash, Package, Space, Access, Running, Foreign, Disk, Busy, Start };   // saved as a number by the updater: add new ones at the end
struct Result { Err e = Err::None; long code = 0; explicit operator bool() const { return e == Err::None; } };

struct Release {
    std::wstring id, version, package, exe, sha256;
    uint64_t size = 0, installed = 0;
    std::wstring notesEs, notesEn;
    std::wstring source;               // folder or address its files are taken from
    std::string json, sig;             // the signed catalogue it comes from
    bool beta = false;
};
int CompareVersions(const std::wstring& a, const std::wstring& b);

// Pause keeps the connection waiting; if the server drops it, the download continues from the same byte.
struct Control { std::atomic<bool> cancel{ false }, pause{ false }; };
enum class Phase { Prepare, Download, Verify, Install, Configure, Done };
using Progress = std::function<void(Phase, uint64_t done, uint64_t total)>;

// ---- Downloads (Downloader/Fetch.cpp) ----------------------------------------
// `source` is a folder or an https:// address; plain http is accepted only for this same computer (tests).
bool ValidSource(const std::wstring& source);
Result FetchSmall(const std::wstring& source, const std::wstring& name, size_t maxBytes, std::string& out, Control& c);
// Continues `file` where it was left and never writes more than `size` bytes.
Result FetchFile(const std::wstring& source, const std::wstring& name, const std::wstring& file, uint64_t size, Control& c, const std::function<void(uint64_t)>& at);
bool Sha256File(const std::wstring& file, Control& c, std::wstring& hex, const std::function<void(uint64_t)>& at);

// ---- Catalogue: catalog.json signed with ECDSA P-256 in catalog.sig ------------
bool VerifySignature(const std::string& data, const std::string& sigHex, const std::string& publicKeyHex);
bool ParseCatalog(const std::string& json, std::vector<Release>& out);
Result LoadCatalog(const std::wstring& source, const std::string& publicKeyHex, std::vector<Release>& out);
// The newest version of each product (or only of `id`). `source` is a folder or address with one catalogue, or the list of
// releases of a GitHub repository (https://api.github.com/repos/<owner>/<repository>/releases), where every product has its own.
std::wstring DefaultSource();
Result LoadReleases(const std::wstring& source, const std::string& publicKeyHex, bool beta, const std::wstring& id, std::vector<Release>& out);

// ---- Installed apps ------------------------------------------------------------
struct Installed {
    std::wstring dir, version, exe;
    uint64_t size = 0;
    bool damaged = false;              // a file is missing or has another size
    explicit operator bool() const { return !dir.empty(); }
};
Installed Find(const Env& env, const std::wstring& id);
bool ReadInstall(const std::wstring& dir, const std::wstring& id, Installed& out, std::vector<std::wstring>* files = nullptr);

struct Options {
    std::wstring base; bool desktop = false;
    std::wstring dir;                  // updates exactly that installed folder
    bool keepOld = false;              // the previous version stays beside it until Commit or Rollback
    bool move = false;                 // an app installed somewhere else (only for this user) goes to `base`, and the old copy is removed
};
// Download, check, unpack beside the final folder, swap. Any failure leaves the previous version working.
Result Install(const Env& env, const std::wstring& source, const Release& r, const Options& o, Control& c, const Progress& p);
// Removes only the files the installer wrote. `userData` also sends the app's own data folder to the Recycle Bin.
Result Uninstall(const Env& env, const std::wstring& id, const std::wstring& dir, bool userData);
std::vector<DWORD> RunningFrom(const std::wstring& dir);
bool CloseRunning(const std::wstring& dir, int ms);       // asks its windows to close; false if something is still open
void Commit(const std::wstring& dir);                     // the new version works: the previous one is no longer needed
Result Rollback(const Env& env, const std::wstring& id, const std::wstring& dir);
void Recover(const std::wstring& dir);                    // undoes a swap interrupted by a power cut
std::wstring UserDataDir(const Env& env, const std::wstring& id);

// ---- Updates started by an app -----------------------------------------------------
// Downloads and checks a release into `dir` (package, catalogue and signature), without touching the installed app. Continues a previous attempt.
Result Stage(const Release& r, const std::wstring& dir, Control& c, const Progress& p);
// Visual Library is a single program: puts `file` in the place of `target`, or leaves everything as it was.
Result ReplaceProgram(const std::wstring& file, const std::wstring& target);

Result ExtractCab(const std::wstring& cab, const std::wstring& dir, Control& c, std::vector<std::pair<std::wstring, uint64_t>>& files, const std::function<void(uint64_t)>& at);
}
