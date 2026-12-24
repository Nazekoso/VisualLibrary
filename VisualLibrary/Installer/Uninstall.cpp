// Uninstall.exe, inside every app: works from Windows Settings even if Visual Library is gone.
#include "Core.h"
#include <commctrl.h>

const AppInfo kApp{ L"VisualLibrary", L"Visual Library", APP_VERSION, 0, 0, 0, 0, 0, 0, false };
namespace Host { void Post(std::function<void()> f) { f(); } void Invalidate() {} HWND Window() { return nullptr; } }

namespace {
bool Launch(const std::wstring& exe, std::wstring cmd, const std::wstring& dir, DWORD flags) {
    STARTUPINFOW si{ sizeof(si) }; PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, flags, nullptr, dir.c_str(), &si, &pi)) return false;
    AllowSetForegroundWindow(pi.dwProcessId);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    return true;
}
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    int n = 0; LPWSTR* v = CommandLineToArgvW(GetCommandLineW(), &n);
    std::wstring dir, data; bool quiet = false;
    for (int i = 1; i < n; ++i) { std::wstring s = v[i]; if (s == L"--quiet") quiet = true; if (s.compare(0, 6, L"--dir=") == 0) dir = s.substr(6); if (s.compare(0, 11, L"--data-dir=") == 0) data = s.substr(11); }
    LocalFree(v);
    if (!data.empty()) SetAppDataDir(data);
    std::wstring self(32768, 0); self.resize(GetModuleFileNameW(nullptr, self.data(), 32768));
    if (dir.empty()) {
        // A program cannot delete itself: a copy in the temporary folder does the work.
        wchar_t tmp[MAX_PATH + 1]; GetTempPathW(MAX_PATH + 1, tmp);
        std::wstring d = std::wstring(tmp) + L"VisualLibrary-" + std::to_wstring(GetCurrentProcessId()), copy = d + L"\\Uninstall.exe";
        CreateDirectoryW(d.c_str(), nullptr);
        std::wstring cmd = L"\"" + copy + L"\" \"--dir=" + ExeDir() + L"\"" + (quiet ? L" --quiet" : L"") + (data.empty() ? L"" : L" \"--data-dir=" + data + L"\"");
        if (!CopyFileW(self.c_str(), copy.c_str(), FALSE)) return 1;
        if (MachineWide(ExeDir()) && !IsElevated()) {       // in Program Files: Windows asks for permission
            std::wstring args = cmd.substr(copy.size() + 3);
            SHELLEXECUTEINFOW x{ sizeof(x) }; x.lpVerb = L"runas"; x.lpFile = copy.c_str(); x.lpParameters = args.c_str(); x.lpDirectory = d.c_str(); x.nShow = SW_SHOWNORMAL;
            return ShellExecuteExW(&x) ? 0 : 1;
        }
        return Launch(copy, cmd, d, 0) ? 0 : 1;
    }
    bool es = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_SPANISH;
    auto L = [&](const wchar_t* a, const wchar_t* b) { return es ? a : b; };
    vl::Env env = data.empty() ? vl::RealEnv() : vl::FolderEnv(data);
    vl::Installed in; std::wstring id, name = L"Visual Library"; int rc = 1;
    for (auto& a : vl::kApps) if (vl::ReadInstall(dir, a.id, in)) { id = a.id; name = a.name; }
    auto box = [&](const std::wstring& main, const std::wstring& body, PCWSTR icon, BOOL* ask = nullptr) {
        TASKDIALOGCONFIG c{ sizeof(c) }; TASKDIALOG_BUTTON b{ 100, L(L"Desinstalar", L"Uninstall") };
        c.hInstance = inst; c.pszWindowTitle = name.c_str(); c.pszMainInstruction = main.c_str(); c.pszContent = body.c_str(); c.pszMainIcon = icon; c.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION;
        c.dwCommonButtons = ask ? TDCBF_CANCEL_BUTTON : TDCBF_CLOSE_BUTTON;
        if (ask) { c.cButtons = 1; c.pButtons = &b; c.pszVerificationText = L(L"Eliminar también su biblioteca, listas y preferencias", L"Also delete its library, playlists and settings"); }
        int r = 0; TaskDialogIndirect(&c, &r, nullptr, ask);
        return r == 100;
    };
    if (id.empty()) { if (!quiet) box(L(L"No hay nada que desinstalar en esta carpeta", L"There is nothing to uninstall in this folder"), L"", TD_INFORMATION_ICON); }
    else {
        BOOL all = FALSE;
        if (quiet || box((es ? L"¿Desinstalar " : L"Uninstall ") + name + L"?", L(L"Tus vídeos, canciones e imágenes no se tocan.", L"Your videos, songs and pictures are not touched."), nullptr, &all)) {
            vl::CloseRunning(dir, 8000);                 // also waits for the first copy of this program
            vl::Result r = vl::Uninstall(env, id, dir, all);
            rc = r ? 0 : 1;
            if (!quiet && r) box(name + L(L" se ha desinstalado", L" has been uninstalled"), all ? L"" : L(L"Su biblioteca y preferencias se conservan por si vuelves a instalarla.", L"Its library and settings are kept in case you install it again."), TD_INFORMATION_ICON);
            if (!quiet && !r) box(L(L"No se pudo desinstalar", L"It could not be uninstalled"), r.e == vl::Err::Running ? L(L"La aplicación sigue abierta. Ciérrala y vuelve a intentarlo.", L"The app is still open. Close it and try again.")
                : L(L"Algún archivo está en uso o protegido. No se ha cambiado nada.", L"A file is in use or protected. Nothing was changed."), TD_WARNING_ICON);
        }
    }
    // The temporary copy goes away a moment after closing.
    if (FileNameOf(ExeDir()).compare(0, 14, L"VisualLibrary-") == 0) {
        wchar_t sys[MAX_PATH]; GetSystemDirectoryW(sys, MAX_PATH);
        SetCurrentDirectoryW(sys);
        Launch(std::wstring(sys) + L"\\cmd.exe", L"cmd.exe /d /c ping -n 3 127.0.0.1 >nul & del /q \"" + self + L"\" & rmdir \"" + ExeDir() + L"\"", sys, CREATE_NO_WINDOW);
    }
    return rc;
}
