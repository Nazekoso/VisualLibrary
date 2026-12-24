#pragma once
#include "../CommonInfrastructure/Common.h"
#include <vector>

// Lets Windows know an installed app opens these files: "Open with", Default apps in Settings and Explorer's menus.
// For everyone when the app is in Program Files, otherwise for this user. It never takes the default from another program: the person chooses that.
namespace Assoc {
struct Verb { std::wstring key, label, args; };   // args before "%1", such as L"--enqueue"
struct Types {
    std::wstring kind;                    // "Vídeo", shown as the type of the files
    std::wstring description;             // one line for Settings > Default apps
    std::vector<std::wstring> exts;       // without the dot
    std::vector<Verb> fileVerbs;          // extra verbs on files of that perceived type
    std::wstring perceived;               // "video", "audio" or "image"
    std::vector<Verb> folderVerbs;
};
bool Register(const std::wstring& exe, const Types& t);          // for kApp
bool NeedsRegister(const std::wstring& exe);                     // not yet, or another version or place
void Unregister(const std::wstring& id, const std::wstring& dir);   // only if it points into that folder (for this user and for everyone)
void UnregisterIn(const std::wstring& id, const std::wstring& dir);
bool Registered();                                               // some copy of kApp is registered and still exists
// Files opened from outside go to the app's jump list on the taskbar (Windows' own "Recent"); only an installed copy.
void AddRecent(const std::vector<std::wstring>& files);
}
