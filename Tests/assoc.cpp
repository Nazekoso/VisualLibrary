// "Open with" registration, with a file type that nothing else uses. Usage: AssocTests            (registers itself, checks, removes)
//                                                                      AssocTests list .mp4  (what Windows offers to open it with)
#include "../Shared/WindowsIntegration/Assoc.h"
#include <shlobj.h>
#include <cstdio>

const AppInfo kApp{ L"VisualLibraryAssocTest", L"Visual Library Assoc Test", L"1.0", 0, 0, 0, 0, 0, 0, false };
static int bad = 0;
static void Is(const char* what, bool ok) { if (!ok) ++bad; printf("%s %s\n", ok ? "ok  " : "FAIL", what); }
static std::vector<std::wstring> Handlers(const wchar_t* ext) {
    std::vector<std::wstring> v; IEnumAssocHandlers* e = nullptr;
    if (FAILED(SHAssocEnumHandlers(ext, ASSOC_FILTER_RECOMMENDED, &e))) return v;
    IAssocHandler* h; ULONG n;
    while (e->Next(1, &h, &n) == S_OK) { LPWSTR s = nullptr; if (SUCCEEDED(h->GetUIName(&s))) { v.push_back(s); CoTaskMemFree(s); } h->Release(); }
    e->Release(); return v;
}
// The real Explorer right-click menu of a file: prints every item, and the items of its submenus (such as "Open with").
static void Menu(const wchar_t* file) {
    PIDLIST_ABSOLUTE pidl = nullptr; IShellFolder* parent = nullptr; PCUITEMID_CHILD child = nullptr; IContextMenu* cm = nullptr;
    if (FAILED(SHParseDisplayName(file, nullptr, &pidl, 0, nullptr)) || FAILED(SHBindToParent(pidl, IID_PPV_ARGS(&parent), &child))
        || FAILED(parent->GetUIObjectOf(nullptr, 1, &child, IID_IContextMenu, nullptr, (void**)&cm))) { printf("no menu\n"); return; }
    IContextMenu3* cm3 = nullptr; cm->QueryInterface(IID_PPV_ARGS(&cm3));
    HWND w = CreateWindowW(L"STATIC", L"", 0, 0, 0, 0, 0, nullptr, nullptr, nullptr, nullptr);
    HMENU m = CreatePopupMenu(); cm->QueryContextMenu(m, 0, 1, 0x7FFF, CMF_NORMAL);
    auto dump = [&](auto&& self, HMENU h, int depth) -> void {
        for (int i = 0, n = GetMenuItemCount(h); i < n; ++i) {
            wchar_t s[256]{}; MENUITEMINFOW mi{ sizeof(mi), MIIM_STRING | MIIM_SUBMENU | MIIM_FTYPE }; mi.dwTypeData = s; mi.cch = 255;
            GetMenuItemInfoW(h, i, TRUE, &mi); if (mi.fType & MFT_SEPARATOR) continue;
            wprintf(L"%*ls%ls\n", depth * 4, L"", s);
            if (mi.hSubMenu) { if (cm3) cm3->HandleMenuMsg2(WM_INITMENUPOPUP, (WPARAM)mi.hSubMenu, i, nullptr); self(self, mi.hSubMenu, depth + 1); }
        }
    };
    dump(dump, m, 0);
    DestroyMenu(m); DestroyWindow(w); if (cm3) cm3->Release(); cm->Release(); parent->Release(); CoTaskMemFree(pidl);
}
static bool Has(const std::vector<std::wstring>& v, const std::wstring& s) { return std::find(v.begin(), v.end(), s) != v.end(); }
static std::wstring Reg(const wchar_t* key, const wchar_t* name) { wchar_t b[1024]{}; DWORD n = sizeof(b); return RegGetValueW(HKEY_CURRENT_USER, key, name, RRF_RT_REG_SZ, nullptr, b, &n) ? L"" : b; }

int wmain(int argc, wchar_t** argv) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (argc == 4 && std::wstring(argv[1]) == L"unregister") { Assoc::Unregister(argv[2], argv[3]); return 0; }   // AssocTests unregister <id> <folder>
    if (argc == 3 && std::wstring(argv[1]) == L"menu") { Menu(argv[2]); return 0; }   // AssocTests menu <file>
    if (argc == 3 && std::wstring(argv[1]) == L"list") { for (auto& h : Handlers(argv[2])) wprintf(L"%ls\n", h.c_str()); return 0; }
    std::wstring exe(32768, 0); exe.resize(GetModuleFileNameW(nullptr, exe.data(), 32768));
    Assoc::Types t{ L"Prueba", L"Solo para pruebas", { L"vltesta", L"vltestb" }, { { L"more", L"Más", L"--enqueue" } }, L"vltest", { { L"view", L"Ver con la prueba", L"" } } };
    Is("needs it before", Assoc::NeedsRegister(exe));
    Is("registers", Assoc::Register(exe, t));
    Is("then it does not", !Assoc::NeedsRegister(exe));
    Is("Windows offers it for both types", Has(Handlers(L".vltesta"), kApp.name) && Has(Handlers(L".vltestb"), kApp.name));
    Is("listed in Default apps", Reg(L"Software\\RegisteredApplications", kApp.name) == L"Software\\VisualLibrary\\VisualLibraryAssocTest\\Capabilities");
    Is("folder verb", Reg(L"Software\\Classes\\Directory\\shell\\VisualLibrary.VisualLibraryAssocTest.view", nullptr) == L"Ver con la prueba");
    Is("never the default", Reg(L"Software\\Classes\\.vltesta", nullptr).empty());
    t.exts = { L"vltesta" }; Assoc::Register(exe, t);
    Is("a type it no longer opens is dropped", Has(Handlers(L".vltesta"), kApp.name) && !Has(Handlers(L".vltestb"), kApp.name));
    Assoc::Unregister(kApp.id, L"C:\\somewhere\\else");
    Is("another folder's copy is not removed", Has(Handlers(L".vltesta"), kApp.name));
    Assoc::Unregister(kApp.id, ExeDir());
    HKEY k; bool gone = RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Classes\\VisualLibrary.VisualLibraryAssocTest", 0, KEY_READ, &k) != 0;
    Is("uninstall leaves nothing", gone && !Has(Handlers(L".vltesta"), kApp.name) && Reg(L"Software\\RegisteredApplications", kApp.name).empty()
        && Reg(L"Software\\Classes\\Directory\\shell\\VisualLibrary.VisualLibraryAssocTest.view", nullptr).empty());
    for (auto e : { L"Software\\Classes\\.vltesta", L"Software\\Classes\\.vltestb", L"Software\\Classes\\SystemFileAssociations\\vltest" }) RegDeleteTreeW(HKEY_CURRENT_USER, e);
    puts(bad ? "FAILED" : "all passed");
    return bad ? 1 : 0;
}
