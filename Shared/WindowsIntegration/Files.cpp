#include "Files.h"
#include <shlobj.h>
#include <wincodec.h>
#include <objbase.h>

namespace Files {

static std::vector<std::wstring> Pick(DWORD opts, const std::vector<Filter>& f, const std::wstring& title) {
    std::vector<std::wstring> v;
    ComPtr<IFileOpenDialog> d;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return v;
    DWORD o = 0; d->GetOptions(&o);
    d->SetOptions(o | opts | FOS_FORCEFILESYSTEM);
    std::vector<COMDLG_FILTERSPEC> s;
    for (auto& x : f) s.push_back({ x.name.c_str(), x.spec.c_str() });
    if (!s.empty()) d->SetFileTypes((UINT)s.size(), s.data());
    if (!title.empty()) d->SetTitle(title.c_str());
    if (FAILED(d->Show(Host::Window()))) return v;
    ComPtr<IShellItemArray> a;
    if (FAILED(d->GetResults(&a))) return v;
    DWORD n = 0; a->GetCount(&n);
    for (DWORD i = 0; i < n; ++i) {
        ComPtr<IShellItem> it; PWSTR p = nullptr;
        if (SUCCEEDED(a->GetItemAt(i, &it)) && SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &p))) { v.push_back(p); CoTaskMemFree(p); }
    }
    return v;
}

std::vector<std::wstring> PickFiles(const std::vector<Filter>& f, bool multi) { return Pick(multi ? FOS_ALLOWMULTISELECT : 0, f, L""); }
std::wstring PickFolder(const std::wstring& title) { auto v = Pick(FOS_PICKFOLDERS, {}, title); return v.empty() ? L"" : v[0]; }

std::wstring PickSave(const Filter& f, const std::wstring& name, const std::wstring& ext) {
    ComPtr<IFileSaveDialog> d;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return {};
    COMDLG_FILTERSPEC s{ f.name.c_str(), f.spec.c_str() };
    d->SetFileTypes(1, &s);
    d->SetFileName(name.c_str());
    d->SetDefaultExtension(ext.c_str());
    ComPtr<IShellItem> it; PWSTR p = nullptr;
    if (FAILED(d->Show(Host::Window())) || FAILED(d->GetResult(&it)) || FAILED(it->GetDisplayName(SIGDN_FILESYSPATH, &p))) return {};
    std::wstring r = p; CoTaskMemFree(p);
    return r;
}

std::wstring PicturesFolder(const std::wstring& sub) {
    PWSTR p = nullptr; std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Pictures, KF_FLAG_CREATE, nullptr, &p))) dir = std::wstring(p) + L"\\" + sub;
    CoTaskMemFree(p);
    if (!dir.empty()) { int e = SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr); if (e != ERROR_SUCCESS && e != ERROR_ALREADY_EXISTS) dir.clear(); }
    return dir;
}
void ShowInExplorer(const std::wstring& path) {
    if (PIDLIST_ABSOLUTE id = ILCreateFromPathW(path.c_str())) { SHOpenFolderAndSelectItems(id, 0, nullptr, 0); ILFree(id); }
}

std::wstring SpecOf(const std::vector<std::wstring>& exts) {
    std::wstring s;
    for (auto& e : exts) s += (s.empty() ? L"*." : L";*.") + e;
    return s;
}

std::vector<std::wstring> Siblings(const std::wstring& path, bool (*ok)(const std::wstring&)) {
    std::vector<std::wstring> v;
    size_t s = path.find_last_of(L"\\/");
    if (s == std::wstring::npos) return { path };
    std::wstring dir = path.substr(0, s + 1);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW((dir + L"*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return { path };
    do {
        if (!(fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) && ok(ExtOf(fd.cFileName))) v.push_back(dir + fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return CompareNatural(a, b) < 0; });
    if (std::none_of(v.begin(), v.end(), [&](auto& x) { return _wcsicmp(x.c_str(), path.c_str()) == 0; })) v.insert(v.begin(), path);
    return v;
}
}

// ---- Workers ---------------------------------------------------------------

void Workers::Run(std::function<void()> fn) {
    std::lock_guard l(mx_);
    if (quit_) return;
    q_.push_front(std::move(fn));
    if ((int)t_.size() < n_ && q_.size() > 0) t_.emplace_back([this] {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        for (;;) {
            std::function<void()> f;
            {
                std::unique_lock u(mx_);
                cv_.wait(u, [this] { return quit_ || !q_.empty(); });
                if (quit_) break;
                f = std::move(q_.front()); q_.pop_front();
            }
            f();
        }
        CoUninitialize();
    });
    cv_.notify_one();
}
void Workers::Clear() { std::lock_guard l(mx_); q_.clear(); }
void Workers::Stop() {
    { std::lock_guard l(mx_); quit_ = true; q_.clear(); }
    cv_.notify_all();
    for (auto& t : t_) if (t.joinable()) t.join();
    t_.clear();
}

// ---- Folders ---------------------------------------------------------------

std::vector<std::wstring> OutermostFolders(const std::vector<std::wstring>& v) {
    std::vector<std::wstring> out;
    auto key = [](std::wstring s) { s = ToLower(s); while (!s.empty() && s.back() == L'\\') s.pop_back(); return s + L'\\'; };
    for (size_t i = 0; i < v.size(); ++i) {
        std::wstring k = key(v[i]);
        bool inside = false;
        for (size_t j = 0; j < v.size() && !inside; ++j) if (i != j) { std::wstring o = key(v[j]); inside = k.compare(0, o.size(), o) == 0 && (k != o || j < i); }
        if (!inside) out.push_back(v[i]);
    }
    return out;
}

static std::wstring Trimmed(std::wstring s) { while (!s.empty() && s.back() == L'\\') s.pop_back(); return s; }
static bool Same(const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) == 0; }
static bool Under(const std::wstring& path, const std::wstring& dir) { return path.size() > dir.size() && path[dir.size()] == L'\\' && _wcsnicmp(path.c_str(), dir.c_str(), dir.size()) == 0; }
static std::vector<std::wstring> Roots(const std::vector<std::wstring>& v) { auto r = OutermostFolders(v); for (auto& x : r) x = Trimmed(x); return r; }

bool InFolders(const std::vector<std::wstring>& roots, const std::wstring& path) {
    std::wstring p = Trimmed(path);
    for (auto& r : Roots(roots)) if (Same(p, r) || Under(p, r)) return true;
    return false;
}

std::wstring FolderUp(const std::vector<std::wstring>& roots, const std::wstring& at) {
    for (auto& r : Roots(roots)) if (Under(at, r)) return at.substr(0, at.find_last_of(L'\\'));
    return {};
}

bool FolderTop(const std::vector<std::wstring>& roots, const std::wstring& at) {
    auto r = Roots(roots);
    return at.empty() || (r.size() == 1 && Same(at, r[0]));
}

FolderLevel ListFolder(const std::vector<std::wstring>& paths, const std::vector<std::wstring>& roots, std::wstring& at) {
    auto r = Roots(roots);
    FolderLevel l;
    auto add = [&](SubFolder& s, size_t i) {
        if (s.files.empty() || CompareNatural(paths[i], paths[s.cover]) < 0) s.cover = i;
        s.files.push_back(i);
    };
    at = Trimmed(at);
    for (;; at = FolderUp(roots, at)) {
        if (!InFolders(roots, at)) at = r.size() == 1 ? r[0] : L"";
        if (at.empty()) {
            for (auto& d : r) { l.subs.push_back({ d, FileNameOf(d), {}, 0 }); for (size_t i = 0; i < paths.size(); ++i) if (Under(paths[i], d)) add(l.subs.back(), i); }
            break;
        }
        std::unordered_map<std::wstring, size_t> seen;
        for (size_t i = 0; i < paths.size(); ++i) {
            if (!Under(paths[i], at)) continue;
            size_t b = at.size() + 1, e = paths[i].find(L'\\', b);
            if (e == std::wstring::npos) { l.files.push_back(i); continue; }
            std::wstring name = paths[i].substr(b, e - b);
            auto [it, isNew] = seen.try_emplace(ToLower(name), l.subs.size());
            if (isNew) l.subs.push_back({ paths[i].substr(0, e), name, {}, 0 });
            add(l.subs[it->second], i);
        }
        if (!l.subs.empty() || !l.files.empty() || FolderUp(roots, at).empty() || IsDirectory(at)) break;
    }
    std::sort(l.subs.begin(), l.subs.end(), [](auto& a, auto& b) { return CompareNatural(a.name, b.name) < 0; });
    return l;
}

EntryLevel ListEntries(const std::vector<std::wstring>& paths, const std::vector<std::wstring>& entries, std::wstring& at) {
    EntryLevel r;
    std::unordered_map<std::wstring, size_t> byPath;
    for (size_t i = 0; i < paths.size(); ++i) byPath[ToLower(paths[i])] = i;
    std::vector<size_t> files;
    for (auto& e : entries) {
        auto it = byPath.find(ToLower(e));
        if (it != byPath.end()) { files.push_back(it->second); continue; }
        std::wstring d = Trimmed(e);
        if (std::any_of(paths.begin(), paths.end(), [&](auto& p) { return Under(p, d); })) r.roots.push_back(d); else r.missing.push_back(e);
    }
    r.roots.insert(r.roots.end(), { L"|", L"||" });   // never real folders: with them, a single folder is listed as a card instead of being opened
    r.level = ListFolder(paths, r.roots, at);
    std::erase_if(r.level.subs, [](auto& s) { return s.path[0] == L'|'; });
    if (at.empty()) r.level.files = files;
    return r;
}

void FindEntries(const std::vector<std::wstring>& entries, const std::vector<std::wstring>& roots, bool (*ok)(const std::wstring&), std::vector<FoundFile>& out, const std::atomic<bool>& cancel) {
    std::vector<std::wstring> dirs, files;
    for (auto& e : entries) if (!InFolders(roots, e)) (IsDirectory(e) ? dirs : files).push_back(e);
    for (auto& d : OutermostFolders(dirs)) FindFilesIn(d, ok, out, cancel);
    std::unordered_map<std::wstring, bool> seen;
    for (auto& f : files) {
        WIN32_FILE_ATTRIBUTE_DATA a{};
        if (cancel) return;
        if (!ok(ExtOf(f)) || InFolders(dirs, f) || !seen.try_emplace(ToLower(f)).second || !GetFileAttributesExW(f.c_str(), GetFileExInfoStandard, &a)) continue;
        out.push_back({ f, ((int64_t)a.nFileSizeHigh << 32) | a.nFileSizeLow, ((int64_t)a.ftLastWriteTime.dwHighDateTime << 32) | a.ftLastWriteTime.dwLowDateTime });
    }
}

void FindFilesIn(const std::wstring& folder, bool (*ok)(const std::wstring&), std::vector<FoundFile>& out, const std::atomic<bool>& cancel) {
    std::vector<std::wstring> dirs{ folder };
    while (!dirs.empty() && !cancel) {
        std::wstring d = std::move(dirs.back()); dirs.pop_back();
        if (!d.empty() && d.back() == L'\\') d.pop_back();
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileExW((d + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            if (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;
            std::wstring p = d + L"\\" + fd.cFileName;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                if (wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L"..") && !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) dirs.push_back(p);
            } else if (ok(ExtOf(fd.cFileName)))
                out.push_back({ p, ((int64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow, ((int64_t)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime });
        } while (FindNextFileW(h, &fd) && !cancel);
        FindClose(h);
    }
}

void FolderWatch::Stop() {
    if (quit_) SetEvent(quit_);
    if (t_.joinable()) t_.join();
    if (quit_) { CloseHandle(quit_); quit_ = nullptr; }
}
void FolderWatch::Watch(std::vector<std::wstring> folders, std::function<void()> changed) {
    Stop();
    if (folders.empty()) return;
    quit_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    t_ = std::thread([folders = OutermostFolders(folders), changed, quit = quit_] {
        std::vector<HANDLE> h{ quit };
        for (auto& f : folders) {
            HANDLE c = FindFirstChangeNotificationW(f.c_str(), TRUE, FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE);
            if (c != INVALID_HANDLE_VALUE && h.size() < MAXIMUM_WAIT_OBJECTS) h.push_back(c);   // shortcut: 63 watched folders at most
        }
        for (;;) {
            DWORD r = WaitForMultipleObjects((DWORD)h.size(), h.data(), FALSE, INFINITE);
            if (r == WAIT_OBJECT_0 || r >= WAIT_OBJECT_0 + h.size()) break;
            if (WaitForSingleObject(quit, 2000) == WAIT_OBJECT_0) break;   // let copies finish; many changes become one call
            for (size_t i = 1; i < h.size(); ++i) while (WaitForSingleObject(h[i], 0) == WAIT_OBJECT_0) if (!FindNextChangeNotification(h[i])) break;
            Host::Post(changed);
        }
        for (size_t i = 1; i < h.size(); ++i) FindCloseChangeNotification(h[i]);
    });
}

// ---- Thumbnails ------------------------------------------------------------

ID2D1Bitmap* Thumbs::Get(Gfx& g, const std::wstring& key, bool* failed) {
    if (failed) *failed = false;
    auto it = map_.find(key);
    if (it == map_.end()) {
        if (map_.size() >= max_) {   // drops the least recently used quarter
            std::vector<uint64_t> u;
            for (auto& [k, v] : map_) u.push_back(v.used);
            std::nth_element(u.begin(), u.begin() + u.size() / 4, u.end());
            uint64_t cut = u[u.size() / 4];
            for (auto i = map_.begin(); i != map_.end();) if (i->second.used <= cut) i = map_.erase(i); else ++i;
        }
        map_[key].used = ++tick_;
        w_.Run([this, key, e = epoch_] {
            auto px = std::make_shared<Pixels>(load_(key, size_));
            Host::Post([this, key, px, e] {
                auto i = map_.find(key);
                if (e != epoch_ || i == map_.end()) return;
                i->second.state = *px ? 1 : 2;
                i->second.px = std::move(*px);
                Host::Invalidate();
            });
        });
        return nullptr;
    }
    Item& i = it->second;
    i.used = ++tick_;
    if (failed) *failed = i.state == 2;
    if (i.state != 1) return nullptr;
    if (!i.bmp || i.gen != g.Generation()) { i.bmp = g.CreateBitmapBGRA(i.px.w, i.px.h, i.px.px.data(), i.px.w * 4); i.gen = g.Generation(); }
    return i.bmp.Get();
}

Pixels ShellThumbnail(const std::wstring& path, UINT size) {
    Pixels p;
    ComPtr<IShellItemImageFactory> f;
    if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&f)))) return p;
    HBITMAP hb = nullptr;
    if (FAILED(f->GetImage({ (LONG)size, (LONG)size }, SIIGBF_THUMBNAILONLY | SIIGBF_BIGGERSIZEOK, &hb))) return p;
    BITMAP bm{};
    GetObjectW(hb, sizeof(bm), &bm);
    if (bm.bmWidth > 0 && bm.bmHeight > 0) {
        p.w = bm.bmWidth; p.h = bm.bmHeight;
        p.px.resize((size_t)p.w * p.h * 4);
        BITMAPINFO bi{}; bi.bmiHeader = { sizeof(BITMAPINFOHEADER), bm.bmWidth, -bm.bmHeight, 1, 32, BI_RGB };
        HDC dc = GetDC(nullptr);
        if (!GetDIBits(dc, hb, 0, p.h, p.px.data(), &bi, DIB_RGB_COLORS)) p = {};
        ReleaseDC(nullptr, dc);
        // Some providers leave the alpha channel empty.
        bool any = false;
        for (size_t i = 3; i < p.px.size() && !any; i += 4) any = p.px[i] != 0;
        if (!any) for (size_t i = 3; i < p.px.size(); i += 4) p.px[i] = 255;
    }
    DeleteObject(hb);
    return p;
}

Pixels DecodeImageMemory(const void* data, size_t n, UINT maxSide) {
    Pixels p;
    ComPtr<IWICImagingFactory> f; ComPtr<IWICStream> st; ComPtr<IWICBitmapDecoder> d; ComPtr<IWICBitmapFrameDecode> fr;
    if (!data || !n || n > (64u << 20) || FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f))) ||
        FAILED(f->CreateStream(&st)) || FAILED(st->InitializeFromMemory((BYTE*)data, (DWORD)n)) ||
        FAILED(f->CreateDecoderFromStream(st.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &d)) || FAILED(d->GetFrame(0, &fr))) return p;
    UINT w = 0, h = 0; fr->GetSize(&w, &h);
    if (!w || !h) return p;
    ComPtr<IWICBitmapSource> s = fr;
    double k = std::min(1.0, (double)maxSide / std::max(w, h));
    if (k < 1) {
        ComPtr<IWICBitmapScaler> sc;
        w = std::max(1u, (UINT)(w * k)); h = std::max(1u, (UINT)(h * k));
        if (FAILED(f->CreateBitmapScaler(&sc)) || FAILED(sc->Initialize(fr.Get(), w, h, WICBitmapInterpolationModeFant))) return p;
        s = sc;
    }
    ComPtr<IWICFormatConverter> cv;
    if (FAILED(f->CreateFormatConverter(&cv)) || FAILED(cv->Initialize(s.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeMedianCut))) return p;
    p.px.resize((size_t)w * h * 4);
    if (SUCCEEDED(cv->CopyPixels(nullptr, w * 4, (UINT)p.px.size(), p.px.data()))) { p.w = w; p.h = h; }
    return p;
}

namespace Files {
bool Recycle(const std::wstring& path) {
    std::wstring from = path; from.push_back(L'\0');   // the list ends with two zeros
    SHFILEOPSTRUCTW op{};
    op.wFunc = FO_DELETE; op.pFrom = from.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
    return SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted && GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES;
}
void OpenWithDialog(HWND owner, const std::wstring& path) {
    OPENASINFO o{ path.c_str(), nullptr, OAIF_EXEC | OAIF_HIDE_REGISTRATION };
    SHOpenWithDialog(owner, &o);
}
}
