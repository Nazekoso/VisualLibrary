#include "Log.h"
#include <cstdio>

void Log(const char* area, const std::string& what, long code) {
    static std::mutex mx;
    std::lock_guard l(mx);
    std::wstring path = AppDataDir() + L"\\app.log";
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa) && fa.nFileSizeLow > (512u << 10))
        MoveFileExW(path.c_str(), (path + L".old").c_str(), MOVEFILE_REPLACE_EXISTING);
    FILE* f = _wfsopen(path.c_str(), L"ab", _SH_DENYNO);
    if (!f) return;
    SYSTEMTIME t; GetLocalTime(&t);
    fprintf(f, "%04d-%02d-%02d %02d:%02d:%02d [%s] %s", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, area, what.c_str());
    if (code) fprintf(f, " (0x%08lX)", (unsigned long)code);
    fputs("\r\n", f);
    fclose(f);
}
