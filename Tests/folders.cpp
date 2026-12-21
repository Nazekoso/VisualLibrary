// Folder browsing shared by the three libraries.
#include "../Shared/WindowsIntegration/Files.h"
#include "../Shared/CommonInfrastructure/Collections.h"
#include <cstdio>

const AppInfo kApp{ L"FolderTests", L"Folder Tests", L"0", 0, 0, 0, 0, 0, 0, false };
static int bad = 0;
static void Is(const char* what, bool ok) { if (!ok) ++bad; printf("%s %s\n", ok ? "ok  " : "FAIL", what); }

int main() {
    std::vector<std::wstring> p{ L"Q:\\V\\b.mp4", L"Q:\\V\\S\\T10\\a.mp4", L"Q:\\V\\S\\T2\\b.mp4", L"Q:\\V\\s\\T2\\a.mp4", L"Q:\\V\\S\\intro.mp4", L"Q:\\Vx\\no.mp4", L"R:\\c.mp4" };
    std::vector<std::wstring> one{ L"Q:\\V" }, two{ L"Q:\\V", L"R:\\", L"Q:\\V\\S" };
    std::wstring at;
    auto l = ListFolder(p, one, at);
    Is("one root opens directly", at == L"Q:\\V" && FolderTop(one, at) && l.files.size() == 1 && l.subs.size() == 1 && l.subs[0].name == L"S" && l.subs[0].files.size() == 4);
    at = l.subs[0].path; l = ListFolder(p, one, at);
    Is("subfolders in natural order, own files apart", l.subs.size() == 2 && l.subs[0].name == L"T2" && l.subs[1].name == L"T10" && l.files == std::vector<size_t>{ 4 });
    Is("cover is the first file", l.subs[0].cover == 3);
    Is("up", FolderUp(one, at) == L"Q:\\V" && FolderUp(one, L"Q:\\V").empty() && !FolderTop(one, at));
    at = L""; l = ListFolder(p, two, at);
    Is("several roots are listed, nested ones once", at.empty() && l.subs.size() == 2 && l.files.empty());
    at = L"R:\\"; l = ListFolder(p, two, at);
    Is("a whole drive", l.files == std::vector<size_t>{ 6 } && FolderUp(two, at).empty());
    at = L"Q:\\V\\gone\\deep"; ListFolder(p, two, at);
    Is("a missing folder gives way to its parent", at == L"Q:\\V");
    at = L"Q:\\V\\S"; ListFolder(p, { L"R:\\" }, at);
    Is("a removed root is left", at == L"R:");
    at = L"x"; l = ListFolder(p, {}, at);
    Is("no roots", at.empty() && l.subs.empty() && l.files.empty());
    Is("inside", InFolders(two, L"q:\\v\\other") && InFolders(two, L"R:\\") && !InFolders(two, L"Q:\\Vx"));
    std::vector<std::wstring> pick{ L"r:\\c.mp4", L"Q:\\V\\S", L"Q:\\gone.mp4" };
    at = L""; auto c = ListEntries(p, pick, at);
    Is("a collection lists its folders and its files", at.empty() && c.level.subs.size() == 1 && c.level.subs[0].files.size() == 4 && c.level.files == std::vector<size_t>{ 6 } && c.missing == std::vector<std::wstring>{ L"Q:\\gone.mp4" });
    at = c.level.subs[0].path; c = ListEntries(p, pick, at);
    Is("and opens them", at == L"Q:\\V\\S" && c.level.subs.size() == 2 && c.level.files == std::vector<size_t>{ 4 } && FolderUp(c.roots, at).empty() && !FolderTop(c.roots, at));
    at = L""; c = ListEntries(p, { L"R:\\c.mp4" }, at);
    Is("only files", at.empty() && c.level.subs.empty() && c.level.files.size() == 1);
    wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp);
    std::wstring dir = std::wstring(tmp) + L"vl-folder-tests"; CreateDirectoryW(dir.c_str(), nullptr); DeleteFileW((dir + L"\\collections.txt").c_str());
    SetAppDataDir(dir);
    Collections k; k.Load();
    int id = k.Create(L"Niñez", { L"Q:\\a.mp4", L"q:\\A.mp4" });
    k.Add(Collections::kFav, { L"Q:\\b.mp4" }); k.Rename(id, L"Años #1"); k.Delete(Collections::kFav);
    Collections r; r.Load();
    Is("collections are kept, without repeats", r.all.size() == 2 && r.Has(Collections::kFav, L"q:\\B.MP4") && r.Find(id)->name == L"Años #1" && r.Find(id)->paths.size() == 1);
    r.Remove(id, { L"Q:\\A.mp4" }); r.Delete(id); k.Load();
    Is("and removed", k.all.size() == 1);
    puts(bad ? "FAILED" : "all passed");
    return bad != 0;
}
