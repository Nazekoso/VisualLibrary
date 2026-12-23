// Framed Visual: the picture is the interface. A gallery of the folders on disk, and a viewer whose floating bar and film strip appear only when needed.
#include "../../Shared/Updates/Updates.h"
#include "Gallery.h"
#include "Picture.h"
#include "Editor.h"
#include "../../Shared/DesignSystem/Widgets.h"
#include <d2d1_3.h>
#include <d2d1svg.h>
#include <icm.h>
#include <propsys.h>
#include <propkey.h>
#include <shlwapi.h>
#include <map>
#include <set>

const AppInfo kApp{ L"FramedVisual", L"Framed Visual", APP_VERSION, 0x2DC7B4, 0x0E8577, 1180, 780, 580, 480, false, APP_CHANNEL };

namespace {
enum class FitMode { Window, Width, Height, Free };
enum class Place { Folders, Recent, Coll };   // sections of the side menu

// What is on screen: decoded picture plus its GPU objects.
struct Shot {
    std::shared_ptr<Picture> pic;
    ComPtr<ID2D1Bitmap> bmp;
    ComPtr<ID2D1SvgDocument> svg;
    int gen = -1, shown = -1;
    float w = 0, h = 0;                    // image size in its own pixels
};
struct Pose { float zoom = 1, x = 0, y = 0; };   // zoom: screen pixels per image pixel; x,y: centre offset (DIPs)

struct Framed : AppBase {
    std::vector<std::wstring> files;
    int index = -1;
    std::wstring folder;
    FILETIME folderTime{};
    std::wstring wanted;                   // path being shown or loaded
    int page = 0;
    PicError error = PicError::None;
    bool loading = false;
    double loadStart = 0;

    Shot cur, old;
    Pose oldPose; float oldRot = 0, oldSx = 1, oldSy = 1;
    double fadeStart = -10;
    Pose goal, now;
    FitMode fit = FitMode::Window;
    float rot = 0;                         // degrees, multiples of 90, cumulative so it turns the short way
    bool flipH = false, flipV = false;
    int frame = 0;
    double frameAt = 0;
    bool playing = true;                   // animated pictures
    bool dragging = false; float dragX = 0, dragY = 0, dragMoved = 0;

    bool slideshow = false; double slideAt = 0;
    bool info = false, settings = false;
    std::vector<std::pair<std::wstring, std::wstring>> infoRows;
    std::wstring infoFor;
    ScrollArea infoScroll, setScroll;
    float stripX = 0;

    Editor editor;

    // Gallery (on screen while no picture is open)
    Gallery gallery;
    std::wstring search, at;               // folder on screen, see ListFolder
    FolderLevel level;
    std::vector<const FoundFile*> tiles;
    Place place = Place::Folders; int coll = 0;            // coll: album on screen
    std::vector<std::wstring> roots, missing;              // of the folder path; entries of the album that are not there
    std::vector<std::pair<std::wstring, size_t>> groups;   // title and first tile of each block
    std::map<std::wstring, float> scrolls;                 // where each page was left
    ScrollArea galScroll, sideScroll;
    Thumbs tileThumbs{ &Framed::Thumb, 320, 300, 3 };

    struct Entry { std::shared_ptr<Picture> pic; PicError err; uint64_t used; };
    std::map<std::wstring, Entry> cache;   // key: path|page
    std::set<std::wstring> queued;
    uint64_t tick = 0;
    Workers loader{ 3 }, regions{ 1 }, meta{ 1 };
    Thumbs thumbs{ &Framed::Thumb, 128, 400, 2 };
    std::wstring monitorIcc;

    struct { ComPtr<ID2D1Bitmap> bmp; D2D1_RECT_U src{}; float zoom = 0; int gen = 0; const Picture* of = nullptr; } region;
    uint64_t regionAsk = 0; D2D1_RECT_U regionWant{}; float regionWantZoom = 0; double poseSettled = 0;

    static Pixels Thumb(const std::wstring& path, UINT size) {
        Pixels p = ShellThumbnail(path, size);
        if (p) return p;
        // Windows has no thumbnails for JPEG XL (without its Store extension), animated PNG and others: average our own decode.
        PicError e;
        auto pic = LoadPicture(path, 0, L"", e);
        if (!pic || pic->frames.empty()) return p;
        UINT k = std::max(1u, std::max(pic->w, pic->h) / size);
        p.w = std::max(1u, pic->w / k); p.h = std::max(1u, pic->h / k);
        p.px.resize((size_t)p.w * p.h * 4);
        const uint8_t* s = pic->frames[0].px.data();
        UINT kx = std::min(k, pic->w), ky = std::min(k, pic->h);
        for (UINT y = 0; y < p.h; ++y) for (UINT x = 0; x < p.w; ++x) for (int c = 0; c < 4; ++c) {
            uint32_t sum = 0;
            for (UINT j = 0; j < ky; ++j) for (UINT i = 0; i < kx; ++i) sum += s[((size_t)(y * k + j) * pic->w + x * k + i) * 4 + c];
            p.px[((size_t)y * p.w + x) * 4 + c] = (uint8_t)(sum / (kx * ky));
        }
        return p;
    }

    // ---- Files -------------------------------------------------------------

    bool Init() override {
        ReadMonitorProfile();
        gallery.changed = [this] { Filter(); shell.needFrame = true; };
        gallery.Load();
        editor.done = [this](const std::wstring& p, bool copy) { Edited(p, copy); };
        Updates::Start();
        return true;
    }
    bool NoNotices() override { return editor.on || (!files.empty() && !settings); }
    bool Working() override { return editor.on || !files.empty(); }
    void Shutdown() override { editor.Stop(); loader.Stop(); regions.Stop(); meta.Stop(); thumbs.Stop(); tileThumbs.Stop(); gallery.Shutdown(); }

    void ReadMonitorProfile() {
        MONITORINFOEXW mi{}; mi.cbSize = sizeof(mi);
        GetMonitorInfoW(MonitorFromWindow(shell.hwnd, MONITOR_DEFAULTTONEAREST), &mi);
        std::wstring p;
        if (HDC dc = CreateDCW(mi.szDevice, nullptr, nullptr, nullptr)) {
            wchar_t b[MAX_PATH]; DWORD n = MAX_PATH;
            if (GetICMProfileW(dc, &n, b)) p = b;
            DeleteDC(dc);
        }
        if (p != monitorIcc) { monitorIcc = p; cache.clear(); if (index >= 0 && cur.pic) Show(index); }
    }

    void ReadFolder(const std::wstring& path) {
        folder = path.substr(0, path.find_last_of(L"\\/"));
        files = Files::Siblings(path, IsPictureExt);
        WIN32_FILE_ATTRIBUTE_DATA d{};
        GetFileAttributesExW(folder.c_str(), GetFileExInfoStandard, &d);
        folderTime = d.ftLastWriteTime;
        index = 0;
        for (size_t i = 0; i < files.size(); ++i) if (_wcsicmp(files[i].c_str(), path.c_str()) == 0) index = (int)i;
    }

    Assoc::Types FileTypes() override {
        return { T("assoc.kind"), T("assoc.desc"), PictureExts(), {}, L"image", { { L"view", T("assoc.folder"), L"" } } };
    }
    void Open(const std::vector<std::wstring>& v, bool) override {
        if (editor.on && (editor.Changed() || editor.Saving())) { shell.Toast(T("edit.busy"), Glyph::Edit); return; }
        editor.Close();
        settings = false;
        std::vector<std::wstring> list;
        bool dir = v.size() == 1 && IsDirectory(v[0]);
        for (auto& p : v) {
            if (IsDirectory(p)) { auto in = Files::Siblings(p + L"\\?", IsPictureExt); if (!in.empty() && in[0] == p + L"\\?") in.erase(in.begin()); list.insert(list.end(), in.begin(), in.end()); }
            else if (IsPictureExt(ExtOf(p)) || v.size() == 1) list.push_back(p);
        }
        if (list.empty() && dir) {   // its pictures are all in subfolders
            std::vector<FoundFile> f; std::atomic<bool> no{ false };
            FindFilesIn(v[0], IsPictureExt, f, no);
            for (auto& x : f) list.push_back(x.path);
            std::sort(list.begin(), list.end(), [](auto& a, auto& b) { return CompareNatural(a, b) < 0; });
        }
        if (list.empty()) { shell.Toast(T("open.none"), Glyph::Picture); return; }
        if (v.size() == 1 && !dir) ReadFolder(list[0]);
        else { files = list; index = 0; folder.clear(); }   // an explicit selection stays as given
        slideshow = false;
        Show(index);
        if (dir && !InFolders(gallery.folders, v[0])) shell.Toast(TF("folder.offer", { FileNameOf(v[0]) }), Glyph::Folder, T("add"), [this, d = v[0]] { gallery.AddFolder(d); }, 8);
    }

    static std::wstring Key(const std::wstring& p, int page) { return p + L"|" + std::to_wstring(page); }

    void Request(const std::wstring& path, int pg) {
        std::wstring k = Key(path, pg);
        if (cache.count(k) || !queued.insert(k).second) return;
        loader.Run([this, path, pg, k, icc = monitorIcc] {
            PicError e = PicError::None;
            std::shared_ptr<Picture> p;
            try { p = LoadPicture(path, pg, icc, e); } catch (std::bad_alloc const&) { e = PicError::TooBig; }
            Host::Post([this, path, pg, k, p, e] {
                queued.erase(k);
                cache[k] = { p, e, ++tick };
                Evict();
                if (path == wanted && pg == page) Present();
            });
        });
    }

    void Evict() {
        // Keeps the neighbours; the rest within 600 MB.
        size_t total = 0;
        for (auto& [k, e] : cache) if (e.pic) total += e.pic->Bytes();
        while (total > (600u << 20) && cache.size() > 1) {
            auto old_ = cache.end();
            for (auto i = cache.begin(); i != cache.end(); ++i) if (i->first != Key(wanted, page) && (old_ == cache.end() || i->second.used < old_->second.used)) old_ = i;
            if (old_ == cache.end()) break;
            if (old_->second.pic) total -= old_->second.pic->Bytes();
            cache.erase(old_);
        }
    }

    void Show(int i, int pg = 0) {
        if (files.empty()) return;
        index = std::clamp(i, 0, (int)files.size() - 1);
        wanted = files[index]; page = pg;
        shell.SetTitle(FileNameOf(wanted));
        if (static bool hinted = false; !hinted && files.size() > 1 && Settings::GetInt(L"hint.swipe", 0) < 2) {   // the first two times only
            hinted = true; Settings::SetInt(L"hint.swipe", Settings::GetInt(L"hint.swipe", 0) + 1);
            shell.Toast(T("hint.swipe"), Glyph::Info, L"", nullptr, 6);
        }
        loader.Clear(); queued.clear();
        int n = (int)files.size();
        if (n > 1) { Request(files[(index + n - 1) % n], 0); Request(files[(index + 1) % n], 0); }
        auto it = cache.find(Key(wanted, page));
        if (it != cache.end() && it->second.err != PicError::None) { cache.erase(it); it = cache.end(); }   // errors are retried
        if (it != cache.end()) { it->second.used = ++tick; loading = false; Present(); }
        else { loading = true; loadStart = shell.ui.time; Request(wanted, page); }
        if (info) ReadInfo();
        shell.needFrame = true;
    }

    void Present() {
        auto it = cache.find(Key(wanted, page));
        if (it == cache.end()) return;
        loading = false;
        error = it->second.err;
        old = std::move(cur); oldPose = now; oldRot = rot; oldSx = flipH ? -1.f : 1.f; oldSy = flipV ? -1.f : 1.f;
        fadeStart = shell.ui.time;
        cur = {};
        cur.pic = it->second.pic;
        rot = 0; flipH = flipV = false; frame = 0; frameAt = shell.ui.time; playing = true;
        shell.ui.AnimSet(MakeId("rot"), 0);
        region = {}; ++regionAsk; regionWantZoom = 0;
        if (cur.pic) {
            Prepare(cur);
            fit = FitMode::Window;
            goal = now = FitPose();
        }
        if (error != PicError::None) Log("image", "load failed", (long)error);
        slideAt = shell.ui.time + SlideSecs();
        Access::Announce(FileNameOf(wanted) + L", " + TF("counter", { std::to_wstring(index + 1), std::to_wstring(files.size()) }));
        shell.needFrame = true;
    }

    void Step(int d) {
        if (files.empty()) return;
        // The folder may have changed since it was listed.
        if (!folder.empty()) {
            WIN32_FILE_ATTRIBUTE_DATA a{};
            if (GetFileAttributesExW(folder.c_str(), GetFileExInfoStandard, &a) && CompareFileTime(&a.ftLastWriteTime, &folderTime) != 0) {
                std::wstring was = files[index];
                int wasIndex = index;
                auto fresh = Files::Siblings(was, IsPictureExt);
                bool gone = !FileExists(was);
                if (gone) fresh.erase(std::remove(fresh.begin(), fresh.end(), was), fresh.end());
                if (!fresh.empty()) {
                    files = fresh; folderTime = a.ftLastWriteTime;
                    index = std::min(wasIndex, (int)files.size() - 1);
                    for (size_t i = 0; i < files.size(); ++i) if (files[i] == was) index = (int)i;
                    if (gone && d > 0) --index;
                }
            }
        }
        int n = (int)files.size(), i = index + d;
        if (i < 0 || i >= n) {
            if (!Settings::GetBool(L"loop", true)) return;
            i = (i + n) % n;
        }
        if (i != index || !cur.pic) Show(i);
    }

    // ---- Geometry ----------------------------------------------------------

    float Px() const { return 96.f / shell.dpi; }        // DIPs per screen pixel
    RectF Stage() const {
        RectF c = shell.Client();
        if (!shell.fullscreen) { c.y += kCap; c.h -= kCap; }
        if (info && !settings) c.w -= 316;
        return c;
    }
    bool Sideways() const { return ((int)std::lround(rot / 90) & 1) != 0; }

    Pose FitPose() const {
        RectF s = Stage();
        float w = Sideways() ? cur.h : cur.w, h = Sideways() ? cur.w : cur.h;
        if (w <= 0 || h <= 0) return {};
        float m = shell.fullscreen ? 0 : 12, zw = (s.w - 2 * m) / (w * Px()), zh = (s.h - 2 * m) / (h * Px());
        float z = fit == FitMode::Width ? zw : fit == FitMode::Height ? zh : std::min(zw, zh);
        if (fit == FitMode::Window && !cur.pic->svg) z = std::min(z, 1.f);   // small pictures keep their real size
        return { std::max(z, 0.001f), 0, 0 };
    }
    float MinZoom() const { return std::min(0.05f, FitPose().zoom * 0.5f); }

    void ClampPan(Pose& p) const {
        RectF s = Stage();
        float w = (Sideways() ? cur.h : cur.w) * p.zoom * Px(), h = (Sideways() ? cur.w : cur.h) * p.zoom * Px();
        float mx = std::max(0.f, (w - s.w) / 2), my = std::max(0.f, (h - s.h) / 2);
        p.x = std::clamp(p.x, -mx, mx); p.y = std::clamp(p.y, -my, my);
    }

    void ZoomTo(float z, float ax, float ay, bool osd = true) {   // keeps the point under (ax, ay) still
        if (!cur.pic) return;
        RectF s = Stage();
        z = std::clamp(z, MinZoom(), 64.f);
        float cx = ax - (s.x + s.w / 2), cy = ay - (s.y + s.h / 2), k = z / goal.zoom;
        goal = { z, cx - (cx - goal.x) * k, cy - (cy - goal.y) * k };
        ClampPan(goal);
        fit = FitMode::Free;
        if (osd) ShowZoom();
    }
    void ZoomCentre(float z) { RectF s = Stage(); ZoomTo(z, s.x + s.w / 2, s.y + s.h / 2); }
    void SetFit(FitMode f) { if (!cur.pic) return; fit = f; goal = FitPose(); ShowZoom(); }
    void ShowZoom() { shell.Osd(std::to_wstring((int)std::lround(goal.zoom * 100)) + L" %"); }
    void Resized() override { if (cur.pic && fit != FitMode::Free) goal = now = FitPose(); else if (cur.pic) ClampPan(goal); }
    void Rotate(int q) {
        if (!cur.pic) return;
        rot += q * 90.f;
        if (fit == FitMode::Free) { goal.x = goal.y = 0; ClampPan(goal); } else goal = FitPose();
        shell.needFrame = true;
    }
    void Flip(bool horizontal) { if (cur.pic) { (Sideways() ? !horizontal : horizontal) ? flipH = !flipH : flipV = !flipV; shell.needFrame = true; } }

    D2D1::Matrix3x2F Matrix(const Shot& s, const Pose& p, float deg, float sx, float sy) const {
        RectF st = Stage();
        float k = p.zoom * Px();
        return D2D1::Matrix3x2F::Translation(-s.w / 2, -s.h / 2) * D2D1::Matrix3x2F::Scale(sx * k, sy * k) * D2D1::Matrix3x2F::Rotation(deg) *
               D2D1::Matrix3x2F::Translation(st.x + st.w / 2 + p.x, st.y + st.h / 2 + p.y);
    }

    // ---- Drawing -----------------------------------------------------------

    void Prepare(Shot& s) {
        Gfx& g = shell.gfx;
        if (s.gen != g.Generation()) { s.gen = g.Generation(); s.bmp.Reset(); s.svg.Reset(); s.shown = -1; }
        Picture& p = *s.pic;
        if (p.svg) {
            if (s.svg) return;
            ComPtr<ID2D1DeviceContext5> dc5;
            ComPtr<IStream> st;
            st.Attach(SHCreateMemStream((const BYTE*)p.svgText.data(), (UINT)p.svgText.size()));
            if (FAILED(g.dc()->QueryInterface(IID_PPV_ARGS(&dc5))) || !st || FAILED(dc5->CreateSvgDocument(st.Get(), { 512, 512 }, &s.svg))) { error = PicError::Damaged; return; }
            ComPtr<ID2D1SvgElement> root;
            s.svg->GetRoot(&root);
            float w = 0, h = 0;
            D2D1_SVG_VIEWBOX vb{};
            bool hasBox = SUCCEEDED(root->GetAttributeValue(L"viewBox", D2D1_SVG_ATTRIBUTE_POD_TYPE_VIEWBOX, &vb, sizeof(vb))) && vb.width > 0 && vb.height > 0;
            D2D1_SVG_LENGTH l{};
            if (SUCCEEDED(root->GetAttributeValue(L"width", D2D1_SVG_ATTRIBUTE_POD_TYPE_LENGTH, &l, sizeof(l))) && l.units == D2D1_SVG_LENGTH_UNITS_NUMBER) w = l.value;
            if (SUCCEEDED(root->GetAttributeValue(L"height", D2D1_SVG_ATTRIBUTE_POD_TYPE_LENGTH, &l, sizeof(l))) && l.units == D2D1_SVG_LENGTH_UNITS_NUMBER) h = l.value;
            if (hasBox && w <= 0) w = h > 0 ? h * vb.width / vb.height : vb.width;
            if (hasBox && h <= 0) h = w * vb.height / vb.width;
            if (w <= 0 || h <= 0) w = h = 512;
            s.svg->SetViewportSize({ w, h });
            s.w = w; s.h = h;
            p.srcW = p.w = (UINT)std::lround(w); p.srcH = p.h = (UINT)std::lround(h);
            return;
        }
        s.w = (float)p.srcW; s.h = (float)p.srcH;
        int f = &s == &cur ? std::min(frame, (int)p.frames.size() - 1) : std::max(0, s.shown);
        if (s.shown == f && s.bmp) return;
        auto& px = p.frames[f].px;
        if (!s.bmp) s.bmp = g.CreateBitmapBGRA(p.w, p.h, px.data(), p.w * 4);
        else s.bmp->CopyFromMemory(nullptr, px.data(), p.w * 4);
        if (!s.bmp && error == PicError::None && &s == &cur) error = PicError::TooBig;
        s.shown = f;
    }

    void Checker(const D2D1_RECT_F& r) {   // transparent pictures: a soft board in screen space
        Gfx& g = shell.gfx;
        static ComPtr<ID2D1BitmapBrush> br; static int gen = -1; static float d = -1;
        if (!br || gen != g.Generation() || d != shell.ui.dark) {
            uint32_t px[256];
            bool dk = shell.ui.dark > 0.5f;
            uint32_t a = dk ? 0xFF2A2B2E : 0xFFFFFFFF, b = dk ? 0xFF35363A : 0xFFE9EAEC;
            for (int i = 0; i < 256; ++i) px[i] = ((i % 16 / 8) ^ (i / 16 / 8)) ? a : b;
            auto bmp = g.CreateBitmapBGRA(16, 16, px, 64);
            br.Reset();
            if (!bmp || FAILED(g.dc()->CreateBitmapBrush(bmp.Get(), D2D1::BitmapBrushProperties(D2D1_EXTEND_MODE_WRAP, D2D1_EXTEND_MODE_WRAP, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR), &br))) return;
            gen = g.Generation(); d = shell.ui.dark;
        }
        br->SetOpacity(g.Opacity());
        g.dc()->FillRectangle(r, br.Get());
    }

    void DrawShot(Shot& s, const Pose& p, float deg, float sx, float sy, float alpha, bool moving) {
        if (!s.pic || alpha <= 0) return;
        Prepare(s);
        Gfx& g = shell.gfx;
        ID2D1DeviceContext* dc = g.dc();
        auto m = Matrix(s, p, deg, sx, sy);
        D2D1_RECT_F r{ 0, 0, s.w, s.h };
        if (s.pic->alpha && fmodf(deg, 90) == 0) {
            auto a = m.TransformPoint({ 0, 0 }), b = m.TransformPoint({ s.w, s.h });
            g.SetOpacity(alpha);
            Checker({ std::min(a.x, b.x), std::min(a.y, b.y), std::max(a.x, b.x), std::max(a.y, b.y) });
            g.SetOpacity(1);
        }
        dc->SetTransform(m);
        if (s.svg) {
            ComPtr<ID2D1DeviceContext5> dc5; ComPtr<ID2D1Layer> layer;
            if (SUCCEEDED(dc->QueryInterface(IID_PPV_ARGS(&dc5)))) {
                if (alpha < 1) dc->PushLayer(D2D1::LayerParameters1(r, nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), alpha), nullptr);
                dc5->DrawSvgDocument(s.svg.Get());
                if (alpha < 1) dc->PopLayer();
            }
        } else if (s.bmp) {
            float z = p.zoom * s.w / s.pic->w;      // screen pixels per bitmap pixel
            auto q = z >= 3 && !s.pic->Huge() ? D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR : z >= 1 ? D2D1_INTERPOLATION_MODE_LINEAR
                   : moving || s.pic->frames.size() > 1 ? D2D1_INTERPOLATION_MODE_MULTI_SAMPLE_LINEAR : D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC;
            dc->DrawBitmap(s.bmp.Get(), &r, alpha, q);
            if (&s == &cur && region.bmp && region.of == s.pic.get() && region.gen == g.Generation()) {
                D2D1_RECT_F rr{ (float)region.src.left, (float)region.src.top, (float)region.src.right, (float)region.src.bottom };
                dc->DrawBitmap(region.bmp.Get(), &rr, alpha, D2D1_INTERPOLATION_MODE_LINEAR);
            }
        }
        dc->SetTransform(D2D1::Matrix3x2F::Identity());
    }

    // Huge pictures: once the view rests, the visible part is decoded at screen resolution.
    void AskRegion(const D2D1::Matrix3x2F& m) {
        Picture& p = *cur.pic;
        if (!p.Huge() || p.format == L"JPEG XL" || now.zoom * p.srcW / p.w <= 1.05f) return;
        double wait = 0.15 - (shell.ui.time - poseSettled);
        if (wait > 0) { shell.WakeIn(wait); return; }
        auto inv = m;
        if (!inv.Invert()) return;
        RectF s = Stage();
        auto a = inv.TransformPoint({ s.x, s.y }), b = inv.TransformPoint({ s.r(), s.b() });
        D2D1_RECT_U r{ (UINT)std::clamp(std::min(a.x, b.x), 0.f, cur.w), (UINT)std::clamp(std::min(a.y, b.y), 0.f, cur.h),
                       (UINT)std::clamp(std::max(a.x, b.x) + 1, 0.f, cur.w), (UINT)std::clamp(std::max(a.y, b.y) + 1, 0.f, cur.h) };
        if (memcmp(&r, &regionWant, sizeof(r)) == 0 && regionWantZoom == now.zoom) return;
        regionWant = r; regionWantZoom = now.zoom;
        uint64_t id = ++regionAsk;
        regions.Clear();
        regions.Run([this, pic = cur.pic, r, z = now.zoom, id, icc = monitorIcc] {
            auto px = std::make_shared<Pixels>(LoadRegion(*pic, r, z, icc));
            Host::Post([this, pic, r, px, id] {
                if (id != regionAsk || !*px || pic != cur.pic) return;
                region.bmp = shell.gfx.CreateBitmapBGRA(px->w, px->h, px->px.data(), px->w * 4);
                region.src = r; region.gen = shell.gfx.Generation(); region.of = pic.get();
                shell.needFrame = true;
            });
        });
    }

    float SlideSecs() const { return (float)Settings::GetInt(L"slide.secs", 5); }
    void ToggleSlideshow() {
        if (files.size() < 2 && !slideshow) return;
        slideshow = !slideshow;
        slideAt = shell.ui.time + SlideSecs();
        if (slideshow != shell.fullscreen) shell.ToggleFullscreen();
        shell.Osd(T(slideshow ? "slide.on" : "slide.off"), Glyph::Slideshow);
    }

    bool DarkCaption() override { return false; }

    void Draw(const RectF& w) override {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        if (editor.on) { editor.Draw(w); return; }
        if (settings) { DrawSettings(w); return; }
        RectF st = Stage();
        std::wstring bg = Settings::Get(L"background", L"theme");
        shell.forceDark = shell.fullscreen || bg == L"dark";
        if (shell.fullscreen || slideshow) g.FillRect(w, Rgba(0x000000));
        else if (bg == L"dark") g.FillRect({ 0, 0, w.w, w.h }, Rgba(0x101113));
        if (files.empty()) { DrawGallery(w); return; }

        // Pose animation: linear blend of zoom and offset with one factor, so the anchor point never drifts.
        bool moving = false;
        float t = ui.motion > 0 ? 1 - expf(-18 * ui.dt) : 1;
        if (fabsf(goal.zoom / std::max(now.zoom, 1e-6f) - 1) > 0.0008f || fabsf(goal.x - now.x) > 0.2f || fabsf(goal.y - now.y) > 0.2f) {
            now = { Lerp(now.zoom, goal.zoom, t), Lerp(now.x, goal.x, t), Lerp(now.y, goal.y, t) };
            moving = true; poseSettled = ui.time; ui.KeepAnimating();
        } else if (now.zoom != goal.zoom || now.x != goal.x || now.y != goal.y) { now = goal; poseSettled = ui.time; }
        float deg = ui.Anim(MakeId("rot"), rot, 14.f);
        if (deg != rot) { moving = true; poseSettled = ui.time; }

        // Animated pictures.
        if (cur.pic && cur.pic->frames.size() > 1 && playing) {
            int n = (int)cur.pic->frames.size();
            double due = frameAt + cur.pic->frames[frame % n].delayMs / 1000.0;
            if (ui.time - due > 1) due = frameAt = ui.time;      // resumed after being hidden
            while (ui.time >= due) { frame = (frame + 1) % n; frameAt = due; due += cur.pic->frames[frame].delayMs / 1000.0; }
            shell.WakeIn(std::max(0.001, due - ui.time));
        }

        float len = slideshow ? 0.55f : 0.16f, f = ui.motion > 0 ? Clamp01((float)(ui.time - fadeStart) / len) : 1;
        if (f < 1) ui.KeepAnimating(); else old = {};
        g.PushClip(st);
        if (cur.pic && error == PicError::None) {
            // Opaque pictures appear over the previous one; transparent ones cross-fade.
            DrawShot(old, oldPose, oldRot, oldSx, oldSy, 1 - f * f, true);
            DrawShot(cur, now, deg, flipH ? -1.f : 1.f, flipV ? -1.f : 1.f, f, moving || f < 1);
        }
        g.PopClip();
        if (cur.pic && !moving && f >= 1) AskRegion(Matrix(cur, now, rot, flipH ? -1.f : 1.f, flipV ? -1.f : 1.f));
        if (error != PicError::None) DrawError(st);
        if (loading) {
            if (ui.time - loadStart > 0.25) { ui.Spinner(st.x + st.w / 2, st.y + st.h / 2, 16, ui.pal.accentText); ui.KeepAnimating(); }
            else shell.WakeIn(0.26 - (ui.time - loadStart));
        }
        ui.AccAdd(MakeId("picture"), AccRole::Text, TF("acc.picture", { FileNameOf(wanted) }), st);

        if (slideshow && !loading) {
            if (ui.time >= slideAt) { slideAt = ui.time + SlideSecs(); Step(1); }
            else shell.WakeIn(slideAt - ui.time);
        }

        // Controls appear with the pointer or the keyboard and leave after a moment.
        double idle = ui.time - std::max(shell.lastMove, ui.FocusVisible() ? shell.lastInput : 0.0);
        bool show = (idle < 2.5 && (ui.mx >= 0 || ui.FocusVisible())) || shell.MenuOpen() || shell.DialogOpen() || overChrome;
        if (idle < 2.5) shell.WakeIn(2.52 - idle);
        float c = ui.Anim(MakeId("chrome"), show ? 1.f : 0.f, show ? 16.f : 9.f);
        shell.cursorHidden = shell.fullscreen && !show && idle > 2.5;
        overChrome = false;
        if (!shell.fullscreen) DrawTitle(w);
        if (info) DrawInfo({ w.r() - 316, shell.fullscreen ? 0 : kCap, 316, w.h - (shell.fullscreen ? 0 : kCap) });
        if (c > 0.01f) DrawChrome(st, c);
        g.SetOpacity(1);
        Pointer(st);
    }
    bool overChrome = false;

    void DrawTitle(const RectF& w) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        std::wstring name = FileNameOf(wanted);
        float nw = std::min(g.MeasureText(name, 13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD), w.w - 420);
        std::wstring n = TF("counter", { std::to_wstring(index + 1), std::to_wstring(files.size()) });
        float x = 52;
        RectF b{ 10, 4, 34, 32 };
        shell.CaptionHole(b);
        if (ui.IconButton(MakeId("to-gallery"), b, Glyph::Back, ui.pal.text, true, T("home.back") + L"  (Esc)", 14)) { ToGallery(); return; }
        g.Text(name, { x, 0, nw + 4, kCap }, 13.f, ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        std::wstring d = n;
        if (cur.pic && !loading) d += L"   " + std::to_wstring(cur.pic->srcW) + L" × " + std::to_wstring(cur.pic->srcH) + L"   " + cur.pic->format;
        g.Text(d, { x + nw + 16, 0, w.w - nw - x - 182, kCap }, 12.5f, ui.pal.textFaint);
    }

    void Pointer(const RectF& st) {
        Ui& ui = shell.ui;
        bool over = ui.Hover(st) && !overChrome;
        if (over && ui.wheel != 0 && cur.pic) {
            bool zoom = (Settings::Get(L"wheel", L"zoom") == L"zoom") != ui.ctrl;
            if (zoom) ZoomTo(goal.zoom * powf(1.2f, ui.wheel), ui.mx, ui.my);
            else Step(ui.wheel < 0 ? 1 : -1);
        }
        if (over && ui.rightPressed) { ContextMenu(ui.mx, ui.my); return; }
        if (over && ui.dblClick && ui.pressed && !shell.activatingClick) {
            if (fit == FitMode::Free || fabsf(FitPose().zoom - goal.zoom) > 0.001f) SetFit(FitMode::Window);
            else ZoomTo(FitPose().zoom < 0.999f ? 1.f : 2.f, ui.mx, ui.my);
            return;
        }
        if (over && ui.pressed) { dragging = true; dragX = ui.mx; dragY = ui.my; swipe = 0; swiping = cur.pic && fit != FitMode::Free && files.size() > 1 && !slideshow; }
        if (dragging && ui.mouseDown && cur.pic) {
            float dx = ui.mx - dragX, dy = ui.my - dragY;
            if (swiping) { swipe += dx; goal.x = now.x = FitPose().x + swipe * 0.85f; poseSettled = ui.time; dragX = ui.mx; dragY = ui.my; }   // like a phone: drag the photo aside
            else if (dx || dy) { goal.x += dx; goal.y += dy; ClampPan(goal); now.x = goal.x; now.y = goal.y; now.zoom = goal.zoom; poseSettled = ui.time; dragX = ui.mx; dragY = ui.my; }
        }
        if (!ui.mouseDown && dragging && swiping) {
            swiping = false; goal.x = FitPose().x;
            if (std::abs(swipe) > 90) Step(swipe < 0 ? 1 : -1);
        }
        if (!ui.mouseDown) dragging = false;
        if (over && ui.midPressed) SetFit(FitMode::Window);
    }

    void DrawChrome(const RectF& st, float c) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        bool strip = Settings::GetBool(L"strip", true) && files.size() > 1 && !slideshow;
        float y = st.b() - 16;
        // Previous and next on the sides, where the hand already is, as in a photo album.
        if (files.size() > 1 && !slideshow) for (int d : { -1, 1 }) {
            RectF zone{ d < 0 ? st.x : st.r() - 110, st.y + st.h * 0.2f, 110, st.h * 0.6f - 120 };
            bool inZone = ui.Hover(zone);
            float a = ui.Anim(MakeId("edge", d + 1), inZone ? 1.f : 0.f, 12.f) * c;
            if (a < 0.01f) continue;
            float cx = d < 0 ? zone.x + 44 : zone.r() - 44, cy = zone.y + zone.h / 2;
            RectF b{ cx - 24, cy - 24, 48, 48 };
            float h = 0;
            if (ui.Area(MakeId("edge-b", d + 1), b, T(d < 0 ? "prev" : "next"), &h)) Step(d);
            if (ui.Hover(b)) ui.wantHand = true;
            if (inZone) overChrome = true;
            g.SetOpacity(a);
            float grow = 1 + 0.08f * h, nudge = 3 * h * d;
            RectF bb{ cx - 24 * grow + nudge, cy - 24 * grow, 48 * grow, 48 * grow };
            g.SoftShadow(bb, 24 * grow, WithAlpha(ui.pal.shadow, 0.5f), 12);
            g.Glass(bb, 24 * grow, WithAlpha(ui.pal.popup, 0.55f), ui.pal.popup);
            g.StrokeRound(bb, 24 * grow, ui.pal.stroke);
            g.Icon(d < 0 ? Glyph::ChevronLeft : Glyph::ChevronRight, bb, 17, ui.pal.text);
        }
        g.SetOpacity(c);
        if (strip) {
            RectF r{ st.x + 16, y - 72 + 10 * (1 - c), st.w - 32, 72 };
            r.w = std::min(r.w, files.size() * 68.f + 12); r.x = st.x + (st.w - r.w) / 2;
            DrawStrip(r, c);
            y -= 82;
        }
        struct B { const char* id; wchar_t icon; const char* tip; const wchar_t* key; int gap; };
        float bw = 38, H = 48;
        bool many = files.size() > 1, pages = cur.pic && cur.pic->pages > 1, anim = cur.pic && cur.pic->frames.size() > 1;
        int n = 8 + (many ? 2 : 0) + (anim ? 1 : 0);
        float editW = g.MeasureText(T("edit"), 13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD) + 50;
        float W = n * bw + editW + 8 + 62 + 3 * 13 + 16 + (pages ? 110 : 0);
        RectF r{ st.x + (st.w - W) / 2, y - H + 10 * (1 - c), W, H };
        if (W > st.w - 8) r.x = st.x + 4;
        g.SoftShadow(r, 24, WithAlpha(ui.pal.shadow, 0.6f), 16);
        g.Glass(r, 24, WithAlpha(ui.pal.popup, 0.55f), ui.pal.popup);
        g.StrokeRound(r, 24, ui.pal.stroke);
        if (ui.Hover(r)) overChrome = true;
        float x = r.x + 8, by = r.y + 5;
        bool ok = cur.pic && error == PicError::None;
        auto btn = [&](const char* id, wchar_t icon, const std::wstring& tip, bool en = true, bool on = false) {
            bool hit = ui.IconButton(MakeId(id), { x, by, bw, H - 10 }, icon, ui.pal.text, en, tip, 16.f, on);
            x += bw;
            return hit;
        };
        auto sep = [&] { g.Line(x + 6, r.y + 14, x + 6, r.b() - 14, ui.pal.stroke); x += 13; };
        if (many) { if (btn("prev", Glyph::ChevronLeft, T("prev") + L"  (←)")) Step(-1); if (btn("next", Glyph::ChevronRight, T("next") + L"  (→)")) Step(1); }
        if (pages) {
            if (ui.IconButton(MakeId("pg-"), { x, by, 30, H - 10 }, Glyph::ChevronUp, ui.pal.text, page > 0, T("page.prev"), 12)) Show(index, page - 1);
            g.Text(std::to_wstring(page + 1) + L" / " + std::to_wstring(cur.pic->pages), { x + 30, r.y, 50, H }, 12.5f, ui.pal.text, DWRITE_FONT_WEIGHT_NORMAL, Align::Center);
            if (ui.IconButton(MakeId("pg+"), { x + 80, by, 30, H - 10 }, Glyph::ChevronDown, ui.pal.text, page + 1 < cur.pic->pages, T("page.next"), 12)) Show(index, page + 1);
            x += 110;
        }
        sep();
        if (btn("z-", Glyph::Remove, T("zoom.out") + L"  (-)", ok)) ZoomCentre(goal.zoom / 1.25f);
        {
            RectF q{ x, by, 62, H - 10 };
            float h = 0;
            std::wstring z = std::to_wstring((int)std::lround(goal.zoom * 100)) + L" %";
            if (ui.Area(MakeId("zoom"), q, T("zoom") + L" " + z, &h) && ok) FitMenu(q.x, q.y - 6);
            if (ui.Hover(q)) { ui.wantHand = true; ui.ShowTip(MakeId("zoom"), q, T("zoom.menu")); }
            g.FillRound(q, 8, WithAlpha(ui.pal.surfaceHi, h));
            if (ui.FocusVisible() && ui.Focused() == MakeId("zoom")) ui.FocusRing(q, 8);
            g.Text(ok ? z : L"–", q, 13.f, ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD, Align::Center);
            x += 62;
        }
        if (btn("z+", Glyph::Add, T("zoom.in") + L"  (+)", ok)) ZoomCentre(goal.zoom * 1.25f);
        sep();
        bool isFav = gallery.colls.Has(Collections::kFav, wanted);
        if (btn("fav", isFav ? Glyph::HeartFill : Glyph::Heart, T(isFav ? "fav.remove" : "fav.add") + L"  (B)")) ToggleFav(wanted);
        if (btn("rotate", Glyph::Rotate, T("rotate") + L"  (R)", ok)) Rotate(1);
        if (anim && btn("play", playing ? Glyph::Pause : Glyph::Play, T(playing ? "anim.pause" : "anim.play"))) { playing = !playing; frameAt = ui.time; }
        if (btn("slide", Glyph::Slideshow, T("slideshow") + L"  (S)", many, slideshow)) ToggleSlideshow();
        if (btn("info", Glyph::Info, T("info") + L"  (I)", true, info)) ToggleInfo();
        // Editing is what people look for first: a labelled button, not one more icon.
        if (ui.Button(MakeId("edit"), { x + 4, by + 3, editW, H - 16 }, T("edit"), BtnStyle::Primary, ok, Glyph::Edit)) { Edit(); return; }
        if (ui.Hover({ x + 4, by + 3, editW, H - 16 })) ui.ShowTip(MakeId("edit-tip"), { x + 4, by + 3, editW, H - 16 }, L"Ctrl+E");
        x += editW + 8;
        sep();
        if (btn("full", shell.fullscreen ? Glyph::ExitFullScreen : Glyph::FullScreen, T(shell.fullscreen ? "fullscreen.exit" : "fullscreen") + L"  (F)")) ToggleFull();
        if (btn("more", Glyph::More, T("more"))) ContextMenu(x - bw, r.y - 6, true);
    }

    void DrawStrip(const RectF& r, float c) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        g.Glass(r, 14, WithAlpha(ui.pal.popup, 0.45f), ui.pal.popup);
        g.StrokeRound(r, 14, ui.pal.stroke);
        if (ui.Hover(r)) overChrome = true;
        RectF v = r.inset(6);
        float cell = 68, total = files.size() * cell, maxS = std::max(0.f, total - v.w);
        static int followed = -1;
        if (followed != index) { followed = index; stripX = index * cell - v.w / 2 + cell / 2; }
        if (ui.Hover(r) && ui.wheel != 0) { stripX -= ui.wheel * cell * 2; ui.wheel = 0; }
        stripX = std::clamp(stripX, 0.f, maxS);
        float s = ui.Anim(MakeId("strip-x"), stripX, 14.f);
        g.PushClip(v);
        ui.SetHitClip(v);
        int a = std::max(0, (int)(s / cell)), b = std::min((int)files.size(), (int)((s + v.w) / cell) + 1);
        for (int i = a; i < b; ++i) {
            RectF q{ v.x + i * cell - s + 2, v.y, cell - 4, v.h };
            float h = 0;
            bool failed = false;
            Id id = MakeId("th", i);
            if (ui.Area(id, q, FileNameOf(files[i]), &h, nullptr, nullptr, AccRole::Tab, false) && i != index) Show(i);
            ui.acc.back().selected = i == index;
            if (ui.Hover(q)) ui.wantHand = true;
            g.FillRound(q, 7, ui.pal.surface);
            if (ID2D1Bitmap* t = thumbs.Get(g, files[i], &failed)) g.DrawBitmap(t, q, (i == index ? 1.f : 0.62f + 0.38f * h) * c, true, 7);
            else if (failed) g.Icon(Glyph::Picture, q, 18, ui.pal.textFaint);
            if (i == index) g.StrokeRound(q.inset(1), 6, ui.pal.accent, 2.5f);
        }
        ui.ClearHitClip();
        g.PopClip();
    }

    void DrawError(const RectF& st) {
        const char* k = "error.damaged";
        switch (error) {
        case PicError::NotFound: k = "error.notfound"; break;
        case PicError::NoCodec: k = "error.nocodec"; break;
        case PicError::NoHeif: k = "error.noheif"; break;
        case PicError::NoWebp: k = "error.nowebp"; break;
        case PicError::NoRaw: k = "error.noraw"; break;
        case PicError::TooBig: k = "error.toobig"; break;
        case PicError::Access: k = "error.access"; break;
        default: break;
        }
        bool store = error == PicError::NoHeif || error == PicError::NoWebp || error == PicError::NoRaw;
        int r = EmptyState({ st.x, st.y, st.w, st.h - 140 }, Glyph::Warning, T("error.title"), T(k), T("retry"), store ? T("store") : L"");
        if (r == 1) Show(index, page);
        if (r == 2) {
            // Product pages of Microsoft's own free extensions, opened only when the user asks.
            const wchar_t* u = error == PicError::NoHeif ? L"ms-windows-store://pdp/?ProductId=9PMMSR1CGPWG" : error == PicError::NoWebp ? L"ms-windows-store://pdp/?ProductId=9PG2DK419DRG" : L"ms-windows-store://pdp/?ProductId=9NCTDW2W1BH8";
            ShellExecuteW(nullptr, L"open", u, nullptr, nullptr, SW_SHOWNORMAL);
        }
    }

    // ---- Gallery -----------------------------------------------------------

    void Filter() {
        tiles.clear(); groups.clear(); level = {}; missing.clear(); roots = gallery.folders;
        std::vector<std::wstring> p;
        if (!search.empty()) {   // looks everywhere
            std::wstring q = ToLower(search);
            for (auto& i : gallery.items) if (ToLower(FileNameOf(i.path)).find(q) != std::wstring::npos) tiles.push_back(&i);
        } else if (place == Place::Recent) for (auto& i : gallery.items) tiles.push_back(&i);
        else {   // a folder shows its subfolders and its own pictures
            for (auto& i : gallery.items) p.push_back(i.path);
            if (place == Place::Folders) level = ListFolder(p, roots, at);
            else {
                auto* c = gallery.colls.Find(coll);
                if (!c) { place = Place::Folders; coll = 0; at.clear(); Filter(); return; }
                auto e = ListEntries(p, c->paths, at);
                level = std::move(e.level); roots = std::move(e.roots); missing = std::move(e.missing);
            }
            for (size_t i : level.files) tiles.push_back(&gallery.items[i]);
        }
        bool recent = place == Place::Recent && search.empty();
        int s = recent ? 1 : Settings::GetInt(L"sort", 0);
        std::sort(tiles.begin(), tiles.end(), [s](auto* a, auto* b) {
            if (s == 1 && a->time != b->time) return a->time > b->time;
            if (s == 2 && a->size != b->size) return a->size > b->size;
            int c = CompareNatural(FileNameOf(a->path), FileNameOf(b->path));
            return c ? c < 0 : a->path < b->path;
        });
        // The recent ones are split by month.
        int month = -1;
        for (size_t i = 0; recent && i < tiles.size(); ++i) {
            FILETIME ft{ (DWORD)tiles[i]->time, (DWORD)(tiles[i]->time >> 32) }; SYSTEMTIME u{}, l{};
            FileTimeToSystemTime(&ft, &u); SystemTimeToTzSpecificLocalTime(nullptr, &u, &l);
            if (l.wYear * 12 + l.wMonth == month) continue;
            month = l.wYear * 12 + l.wMonth;
            wchar_t b[64] = L"";
            GetDateFormatEx(I18n::Current().c_str(), 0, &l, L"MMMM yyyy", b, 64, nullptr);
            CharUpperBuffW(b, 1);
            groups.push_back({ b, i });
        }
        if (groups.empty()) groups.push_back({ L"", 0 });
    }
    std::wstring ScrollKey() const { return std::to_wstring((int)place) + L"|" + std::to_wstring(coll) + L"|" + at; }
    void GoFolder(const std::wstring& to) { Go(place, coll, to); }
    void Go(Place p, int id = 0, const std::wstring& to = L"") {
        scrolls[ScrollKey()] = galScroll.target;
        search.clear(); place = p; coll = id; at = to; Filter(); shell.ui.AnimSet(MakeId("page"), 0);
        auto k = scrolls.find(ScrollKey());
        galScroll.target = k == scrolls.end() ? 0 : k->second;
        shell.needFrame = true;
    }
    // While drawing, `tiles` must not change: refreshed right after the frame.
    void Refilter() { Host::Post([this] { Filter(); shell.needFrame = true; }); }
    void AddFolder() {
        auto d = Files::PickFolder(T("folder.add"));
        if (d.empty()) return;
        gallery.AddFolder(d);
        ToGallery();
        Go(Place::Folders); GoFolder(d);
    }
    void ToGallery() {
        slideshow = false;
        if (shell.fullscreen) shell.ToggleFullscreen();
        files.clear(); index = -1; folder.clear(); wanted.clear(); page = 0;
        cur = {}; old = {}; region = {}; ++regionAsk;
        error = PicError::None; loading = info = dragging = false;
        loader.Clear(); queued.clear();
        shell.SetTitle(L"");
        shell.cursorHidden = false;
        Filter();
        shell.needFrame = true;
    }
    void OpenList(const std::vector<std::wstring>& v, int i) { files = v; folder.clear(); Show(i); }
    MenuItem AddTo(const std::wstring& path) { return AddToCollectionMenu(gallery.colls, { path }, [this](int) { Filter(); gallery.Scan(); }); }
    void ToggleFav(const std::wstring& path) {
        auto& c = gallery.colls;
        bool fav = c.Has(Collections::kFav, path);
        if (fav) c.Remove(Collections::kFav, { path }); else c.Add(Collections::kFav, { path });
        if (files.empty()) Filter(); else { shell.Osd(T(fav ? "fav.off" : "fav.on"), fav ? Glyph::Heart : Glyph::HeartFill); if (!fav && gallery.scanned) gallery.Scan(); }
        shell.needFrame = true;
    }
    MenuItem FavItem(const std::wstring& path, const wchar_t* key = L"") {
        bool fav = gallery.colls.Has(Collections::kFav, path);
        return { T(fav ? "fav.remove" : "fav.add"), key, fav ? Glyph::HeartFill : Glyph::Heart, [this, path] { ToggleFav(path); } };
    }

    void DrawSide(const RectF& r) {
        SideBar b(sideScroll, r);
        auto item = [&](const char* k, wchar_t icon, Place p, int id = 0) { if (b.Item((int)p, T(k), icon, search.empty() && place == p && coll == id)) Go(p, id); };
        item("nav.folders", Glyph::Folder, Place::Folders);
        item("nav.recent", Glyph::Clock, Place::Recent);
        item("fav.title", Glyph::Heart, Place::Coll, Collections::kFav);
        CollectionItems(b, gallery.colls, place == Place::Coll && search.empty() ? coll : 0, [this](int id) { Go(Place::Coll, id); }, [this] { Filter(); });
        b.Head("nav.app");
        if (b.Item(99, T("settings"), Glyph::Gear, false)) settings = true;
        b.End();
    }

    void DrawGallery(const RectF& w) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        shell.forceDark = false; shell.cursorHidden = false; shell.toastBottom = 24;
        if (!gallery.scanned) gallery.Scan();
        const float pageIn = ui.Appear(MakeId("page"), 9.f);
        float side = SideBar::Width(w);
        DrawSide({ 0, 0, side, w.h });
        if (settings) return;
        float ax = w.w - 150 - 2 * 36, m = side + 28, inner = w.w - side - 56, right = w.w - 28;
        shell.CaptionHole({ ax, 4, 2 * 36, 32 });
        if (ui.IconButton(MakeId("h-open"), { ax, 4, 34, 32 }, Glyph::OpenFile, ui.pal.text, true, T("open.file") + L"  (Ctrl+O)", 15)) { PickFile(); return; }
        if (ui.IconButton(MakeId("h-folder"), { ax + 36, 4, 34, 32 }, Glyph::Folder, ui.pal.text, true, T("folder.manage"), 15))
            FoldersMenu(ax - 140, 42, gallery.folders, [this] { AddFolder(); }, [this] { gallery.Scan(); }, [this](std::wstring f) { gallery.RemoveFolder(f); shell.Toast(T("folder.removed"), Glyph::Info); });
        RectF sr{ m, 4, std::min(340.f, ax - m - 20), 32 };
        shell.CaptionHole(sr);
        std::wstring before = search;
        ui.TextBox(MakeId("search"), sr, search, T("search"), Glyph::Search);
        if (search != before) { Filter(); galScroll.target = 0; }

        RectF v{ side, kCap, w.w - side, w.h - kCap }, mid{ side, kCap, w.w - side, w.h - kCap - 30 };
        bool inColl = place == Place::Coll && search.empty(), fav = coll == Collections::kFav, recent = place == Place::Recent && search.empty();
        auto gone = [this] { Filter(); };
        auto filled = [this] { Filter(); gallery.Scan(); };
        const Files::Filter pf{ T("filter.images"), Files::SpecOf(PictureExts()) };
        if (gallery.items.empty() && !inColl) {
            if (gallery.scanning) { ui.Spinner(v.x + v.w / 2, w.h / 2, 18, ui.pal.accentText); ui.KeepAnimating(); return; }
            bool has = !gallery.folders.empty();
            int r = EmptyState(mid, Glyph::Picture, T(has ? "home.none" : "empty.title"), T(has ? "home.none.d" : "empty.body"), T("open.file"), T("folder.add"));
            if (r == 1) PickFile();
            if (r == 2) AddFolder();
            return;
        }
        if (inColl && gallery.colls.Find(coll)->paths.empty()) {
            ui.Label("coll-t", fav ? T("fav.title") : gallery.colls.Find(coll)->name, { m, kCap + 16, inner - 180, 34 }, 20, ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            CollectionTools(gallery.colls, coll, right, kCap + 16, pf, filled, gone);
            EmptyState(mid, fav ? Glyph::Heart : Glyph::Library, T(fav ? "fav.empty" : "coll.empty"), T(fav ? "fav.empty.d" : "coll.empty.d"));
            return;
        }

        float off = galScroll.Begin(MakeId("gallery"), v), y0 = v.y - off, y = y0 + 16;
        // Title, and below it how much there is and in what order.
        float tr = inColl ? CollectionTools(gallery.colls, coll, right, y - 2, pf, filled, gone) - 16 : right;
        std::wstring to = at;
        bool path = false;
        if (!search.empty()) ui.Label("found", TF("search.title", { search }), { m, y, tr - m, 30 }, 20, ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        else if (recent) ui.Label("place", T("nav.recent"), { m, y, tr - m, 30 }, 20, ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        else path = FolderPath(m, y, tr - m, 20, !inColl ? T("home.library") : fav ? T("fav.title") : gallery.colls.Find(coll)->name, roots, to);
        if (path) { galScroll.End(galScroll.content); GoFolder(to); return; }
        y += 36;
        float rx = right;
        if (!recent) {
            const char* sorts[] = { "sort.name", "sort.date", "sort.size" };
            int s = std::clamp(Settings::GetInt(L"sort", 0), 0, 2);
            std::wstring sl = T(sorts[s]);
            RectF sb{ 0, y, g.MeasureText(sl, 13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD) + 52, 32 }; sb.x = rx - sb.w; rx = sb.x - 4;
            if (ui.Button(MakeId("sort"), sb, sl, BtnStyle::Subtle, true, Glyph::Sort)) {
                std::vector<MenuItem> mi;
                for (int i = 0; i < 3; ++i) mi.push_back({ T(sorts[i]), L"", 0, [this, i] { Settings::SetInt(L"sort", i); Filter(); }, i == s });
                shell.Menu(sb.x, sb.b() + 4, mi, 200);
            }
        }
        std::wstring pl = T("slideshow");
        RectF pb{ 0, y, g.MeasureText(pl, 13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD) + 52, 32 }; pb.x = rx - pb.w;
        if (ui.Button(MakeId("play-all"), pb, pl, BtnStyle::Subtle, tiles.size() + level.subs.size() > 1, Glyph::Slideshow)) {
            std::vector<std::wstring> all;
            for (auto& f : level.subs) { auto x = PicturesOf(f); all.insert(all.end(), x.begin(), x.end()); }
            for (auto* t : tiles) all.push_back(t->path);
            galScroll.End(galScroll.content);
            if (all.size() > 1) { OpenList(all, 0); ToggleSlideshow(); }
            return;
        }
        g.Text(gallery.scanning ? T("scanning") :
            (level.subs.empty() ? L"" : TN("folders", level.subs.size())) + (level.subs.empty() || tiles.empty() ? L"" : L" · ") + (tiles.empty() && !level.subs.empty() ? L"" : TN("images", tiles.size())),
            { m, y, pb.x - m - 10, 32 }, 12.5f, ui.pal.textFaint);
        y += 42;
        if (inColl && !gallery.scanning) y = MissingNote(gallery.colls, coll, missing, m, y, inner, [this] { Refilter(); });
        if (tiles.empty() && level.subs.empty() && !gallery.scanning && missing.empty()) { g.Text(T(search.empty() ? "folder.none" : "search.none"), { m, y, inner, 40 }, 14, ui.pal.textDim); y += 60; }

        std::wstring dir; int menu = -1;
        y = FolderGrid(level.subs, m, y, inner, v, { 190, 18, 0.8f, Glyph::Picture }, [&](size_t i, bool* bad) { return tileThumbs.Get(g, gallery.items[i].path, bad); }, [](size_t n) { return TN("images", n); }, dir, menu);
        if (menu >= 0) {
            auto& f = level.subs[menu];
            auto all = PicturesOf(f);
            std::vector<MenuItem> mi{ { T("open"), L"", Glyph::Folder, [this, p = f.path] { GoFolder(p); } }, { T("slideshow"), L"", Glyph::Slideshow, [this, all] { OpenList(all, 0); ToggleSlideshow(); }, false, all.size() > 1 },
                MenuItem::Sep(), AddTo(f.path) };
            if (inColl && at.empty()) mi.push_back({ T("coll.take"), L"", Glyph::Remove, [this, p = f.path] { gallery.colls.Remove(coll, { p }); Filter(); } });
            mi.push_back({ T("location"), L"", Glyph::OpenIn, [p = f.path] { Files::ShowInExplorer(p); } });
            shell.Menu(ui.mx, ui.my, mi);
        }
        if (!dir.empty()) { galScroll.End(y - y0 + 20); GoFolder(dir); return; }

        // The pictures themselves, close together and without captions: the name is in the tooltip.
        float gap = 8;
        int cols = std::max(2, (int)((inner + gap) / (150 + gap))), open = -1;
        float cw = (inner - gap * (cols - 1)) / cols, rh = cw + gap;
        const float base = g.Opacity(); struct Keep { Gfx& g; float o; ~Keep() { g.SetOpacity(o); } } keep{ g, base }; int seen = 0;
        for (size_t k = 0; k < groups.size(); ++k) {
            int a = (int)groups[k].second, n = (int)(k + 1 < groups.size() ? groups[k + 1].second : tiles.size()) - a, rows = (n + cols - 1) / cols;
            if (!groups[k].first.empty()) { if (y > v.y - 40 && y < v.b()) ui.Label("month", groups[k].first, { m, y, inner, 26 }, 15, ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD); y += 34; }
            int first = std::max(0, (int)((v.y - y) / rh)), last = std::min(rows, (int)((v.b() - y) / rh) + 1);
            for (int i = first * cols; i < std::min(n, last * cols); ++i) {
                const std::wstring& p = tiles[a + i]->path;
                float e = Ui::Stagger(pageIn, seen++); g.SetOpacity(base * e);
                RectF c{ m + (i % cols) * (cw + gap), y + (i / cols) * rh + 18 * (1 - e), cw, cw };
                std::wstring name = FileNameOf(p);
                if (!search.empty() || recent) name = FileNameOf(p.substr(0, p.find_last_of(L'\\'))) + L" · " + name;
                float h = 0; bool ctx = false; Id id = MakeId(p, 2);
                if (ui.Area(id, c, name, &h, &ctx)) open = a + i;
                if (ui.Hover(c)) { ui.wantHand = true; ui.ShowTip(id, c, name); }
                RectF q = c.inset(-2 * h);
                if (h > 0.01f) g.SoftShadow(q, 8, WithAlpha(ui.pal.shadow, h), 12);
                g.FillRound(q, 8, ui.pal.surfaceHi);
                bool failed = false;
                if (ID2D1Bitmap* t = tileThumbs.Get(g, p, &failed)) g.DrawBitmap(t, q, ui.Appear(MakeId(p, 9)), true, 8);
                else if (failed) g.Icon(Glyph::Picture, q, 22, ui.pal.textFaint);
                if (HeartBadge(gallery.colls, p, c, h)) { open = -1; Refilter(); }
                if (ui.FocusVisible() && ui.Focused() == id) ui.FocusRing(q, 8);
                if (!ctx) continue;
                std::vector<MenuItem> mi{ { T("open"), L"", Glyph::Picture, [this, j = a + i] { OpenTile(j); } }, MenuItem::Sep(), FavItem(p), AddTo(p) };
                if (inColl && at.empty()) mi.push_back({ T("coll.take"), L"", Glyph::Remove, [this, p] { gallery.colls.Remove(coll, { p }); Filter(); } });
                mi.insert(mi.end(), { MenuItem::Sep(), { T("location"), L"", Glyph::OpenIn, [p] { Files::ShowInExplorer(p); } } });
                shell.Menu(ui.mx, ui.my, mi);
            }
            y += rows * rh + (groups.size() > 1 ? 14 : 0);
        }
        galScroll.End(y - y0 + 20);
        if (open >= 0) OpenTile(open);
    }
    std::vector<std::wstring> PicturesOf(const SubFolder& f) {
        std::vector<std::wstring> v;
        for (size_t i : f.files) v.push_back(gallery.items[i].path);
        std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return CompareNatural(a, b) < 0; });
        return v;
    }
    void OpenTile(int i) {
        if (i >= (int)tiles.size()) return;
        std::vector<std::wstring> v;
        for (auto* t : tiles) v.push_back(t->path);
        OpenList(v, i);
    }

    // ---- Information -------------------------------------------------------

    void ToggleInfo() { info = !info; if (info) ReadInfo(); Resized(); if (cur.pic && fit != FitMode::Free) goal = FitPose(); shell.needFrame = true; }

    void ReadInfo() {
        if (infoFor == wanted) return;
        infoFor = wanted; infoRows.clear(); infoScroll = {};
        meta.Clear();
        meta.Run([this, path = wanted] {
            std::vector<std::pair<std::wstring, std::wstring>> v;
            ComPtr<IPropertyStore> ps;
            if (SUCCEEDED(SHGetPropertyStoreFromParsingName(path.c_str(), nullptr, GPS_DEFAULT, IID_PPV_ARGS(&ps)))) {
                struct K { const char* t; PROPERTYKEY k; };
                const K keys[] = { { "info.taken", PKEY_Photo_DateTaken }, { "info.camera", PKEY_Photo_CameraManufacturer }, { "info.model", PKEY_Photo_CameraModel }, { "info.lens", PKEY_Photo_LensModel },
                    { "info.exposure", PKEY_Photo_ExposureTime }, { "info.aperture", PKEY_Photo_FNumber }, { "info.iso", PKEY_Photo_ISOSpeed }, { "info.focal", PKEY_Photo_FocalLength },
                    { "info.flash", PKEY_Photo_Flash }, { "info.depth", PKEY_Image_BitDepth }, { "info.dpi", PKEY_Image_HorizontalResolution }, { "info.author", PKEY_Author }, { "info.size", PKEY_Size }, { "info.modified", PKEY_DateModified } };
                for (auto& k : keys) {
                    PROPVARIANT pv; PropVariantInit(&pv);
                    PWSTR s = nullptr;
                    if (SUCCEEDED(ps->GetValue(k.k, &pv)) && pv.vt != VT_EMPTY && SUCCEEDED(PSFormatForDisplayAlloc(k.k, pv, PDFF_DEFAULT, &s))) {
                        std::wstring t;
                        for (const wchar_t* q = s; *q; ++q) if (*q != 0x200E && *q != 0x200F) t += *q;   // Windows adds direction marks to dates
                        if (!t.empty()) v.push_back({ Utf8ToWide(k.t), t });
                    }
                    CoTaskMemFree(s); PropVariantClear(&pv);
                }
            }
            Host::Post([this, path, v] { if (path == infoFor) { infoRows = v; shell.needFrame = true; } });
        });
    }

    void DrawInfo(const RectF& r) {
        Ui& ui = shell.ui; Gfx& g = shell.gfx;
        g.FillRect(r, shell.fullscreen ? Rgba(0x17181B) : ui.pal.surface);
        g.Line(r.x, r.y, r.x, r.b(), ui.pal.stroke);
        ui.Label("info", T("info"), { r.x + 20, r.y + 14, 200, 28 }, 17, ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        if (ui.IconButton(MakeId("info-x"), { r.r() - 46, r.y + 12, 32, 32 }, Glyph::Cancel, ui.pal.textDim, true, T("close"), 12)) { ToggleInfo(); return; }
        RectF v{ r.x + 20, r.y + 54, r.w - 28, r.h - 60 };
        float y = v.y - infoScroll.Begin(MakeId("info-s"), v), y0 = y;
        auto row = [&](const std::wstring& k, const std::wstring& val) {
            float h = 0;
            g.MeasureText(val, 13.5f, DWRITE_FONT_WEIGHT_NORMAL, v.w - 12, &h);
            g.Text(k, { v.x, y, v.w, 18 }, 12.f, ui.pal.textFaint);
            g.Text(val, { v.x, y + 18, v.w - 12, h + 2 }, 13.5f, ui.pal.text, DWRITE_FONT_WEIGHT_NORMAL, Align::Left, false, true);
            ui.AccText(MakeId(k, 5), { v.x, y, v.w, h + 20 }, k + L": " + val);
            y += h + 32;
        };
        row(T("info.name"), FileNameOf(wanted));
        if (cur.pic) {
            Picture& p = *cur.pic;
            row(T("info.format"), p.format + (p.frames.size() > 1 ? L" · " + TN("frames", p.frames.size()) : L"") + (p.pages > 1 ? L" · " + TN("pages", p.pages) : L""));
            double mp = (double)p.srcW * p.srcH / 1e6;
            wchar_t b[96]; swprintf_s(b, mp >= 1 ? L"%u × %u  (%.1f MP)" : L"%u × %u", p.srcW, p.srcH, mp);
            row(T("info.dimensions"), b);
            if (p.colorManaged) row(T("info.color"), T("info.color.managed"));
            if (p.truncated) row(T("info.note"), T("info.truncated"));
            if (p.svg && p.svgText.find("<text") != std::string::npos) row(T("info.note"), T("info.svgtext"));
        }
        for (auto& [k, val] : infoRows) row(T(WideToUtf8(k).c_str()), val);
        row(T("info.folder"), wanted.substr(0, wanted.find_last_of(L"\\/")));
        if (ui.Button(MakeId("info-open"), { v.x, y, 180, 34 }, T("location"), BtnStyle::Secondary, true, Glyph::Folder)) Files::ShowInExplorer(wanted);
        y += 50;
        infoScroll.End(y - y0);
    }

    // ---- Commands ----------------------------------------------------------

    void PickFile() { auto v = Files::PickFiles({ { T("filter.images"), Files::SpecOf(PictureExts()) }, { T("filter.all"), L"*.*" } }); if (!v.empty()) Open(v, false); }
    void ToggleFull() { if (slideshow) { ToggleSlideshow(); return; } shell.ToggleFullscreen(); if (cur.pic && fit != FitMode::Free) goal = now = FitPose(); }

    void FitMenu(float x, float y) {
        shell.Menu(x, y, { { T("fit.window"), L"0", Glyph::Fit, [this] { SetFit(FitMode::Window); }, fit == FitMode::Window },
            { T("fit.width"), L"W", 0, [this] { SetFit(FitMode::Width); }, fit == FitMode::Width }, { T("fit.height"), L"E", 0, [this] { SetFit(FitMode::Height); }, fit == FitMode::Height },
            MenuItem::Sep(), { T("fit.actual"), L"1", 0, [this] { ZoomCentre(1); } }, { L"200 %", L"", 0, [this] { ZoomCentre(2); } }, { L"400 %", L"", 0, [this] { ZoomCentre(4); } } }, 210, true);
    }

    float swipe = 0; bool swiping = false;
    void Trash() {
        if (!cur.pic || wanted.empty()) return;
        std::wstring path = wanted;
        DialogSpec d{ T("trash.title"), TF("trash.body", { FileNameOf(path) }), { { T("cancel"), BtnStyle::Secondary, nullptr }, { T("trash.do"), BtnStyle::Primary, [this, path] {
            if (!Files::Recycle(path)) { shell.Toast(T("trash.failed"), Glyph::Warning); return; }
            shell.Toast(T("trash.done"), Glyph::Delete);
            if (files.size() <= 1) { ToGallery(); return; }
            Step(1);
        } } } };
        shell.Dialog(d);
    }

    void ContextMenu(float x, float y, bool above = false) {
        bool ok = cur.pic && error == PicError::None;
        std::vector<MenuItem> v = {
            { T("open.file"), L"Ctrl+O", Glyph::OpenFile, [this] { PickFile(); } }, { T("folder.add"), L"", Glyph::Folder, [this] { AddFolder(); } },
            { T("home.back"), L"Esc", Glyph::Back, [this] { ToGallery(); } }, MenuItem::Sep(), FavItem(wanted, L"B"), AddTo(wanted), { T("edit"), L"Ctrl+E", Glyph::Edit, [this] { Edit(); }, false, ok }, MenuItem::Sep(),
            { T("copy"), L"Ctrl+C", Glyph::Copy, [this] { CopyImage(); }, false, ok }, { T("location"), L"", Glyph::OpenIn, [this] { Files::ShowInExplorer(wanted); } },
            { T("openwith"), L"", Glyph::OpenFile, [this] { Files::OpenWithDialog(shell.hwnd, wanted); }, false, ok }, { T("trash"), L"Supr", Glyph::Delete, [this] { Trash(); }, false, ok }, MenuItem::Sep(),
            { T("rotate"), L"R", Glyph::Rotate, [this] { Rotate(1); }, false, ok }, { T("rotate.left"), L"Shift+R", 0, [this] { Rotate(-1); }, false, ok },
            { T("flip.h"), L"H", 0, [this] { Flip(true); }, false, ok }, { T("flip.v"), L"V", 0, [this] { Flip(false); }, false, ok }, MenuItem::Sep(),
            { T("strip"), L"T", 0, [] { Settings::SetBool(L"strip", !Settings::GetBool(L"strip", true)); }, Settings::GetBool(L"strip", true) },
            { T("info"), L"I", Glyph::Info, [this] { ToggleInfo(); }, info }, { T("settings"), L"", Glyph::Gear, [this] { settings = true; if (shell.fullscreen) ToggleFull(); } } };
        shell.Menu(x, y, v, 240, above);
    }

    // Turns and mirrors made while looking come along, so they can be saved.
    void Edit() {
        if (!cur.pic || error != PicError::None || loading) return;
        if (!CanEdit(*cur.pic)) { shell.Toast(T(cur.pic->Huge() ? "edit.toobig" : "edit.kind"), Glyph::Info, L"", nullptr, 6); return; }
        if (slideshow) ToggleSlideshow();
        if (shell.fullscreen) ToggleFull();
        if (info) ToggleInfo();
        Edits e;
        e.quarter = ((int)std::lround(rot / 90) % 4 + 4 + (flipV ? 2 : 0)) % 4; e.flip = flipH != flipV;
        editor.Start(wanted, e);
    }
    void Edited(const std::wstring& path, bool copy) {
        std::erase_if(cache, [&](auto& c) { return c.first == Key(path, 0); });
        thumbs.Forget(path); tileThumbs.Forget(path); infoFor.clear();
        if (copy) files.insert(files.begin() + ++index, path);
        Show(index);
    }
    bool CanClose() override {
        if (editor.Saving()) return false;
        if (!editor.Changed()) return true;
        shell.Confirm(T("edit.discard"), T("edit.discard.d"), T("edit.discard.ok"), true, [this] { editor.Close(); PostMessageW(shell.hwnd, WM_CLOSE, 0, 0); });
        return false;
    }

    void CopyImage() {
        if (!cur.pic) return;
        Picture& p = *cur.pic;
        if (p.svg) { shell.Toast(T("copy.svg"), Glyph::Info); return; }
        const uint32_t* s = (const uint32_t*)p.frames[std::min(frame, (int)p.frames.size() - 1)].px.data();
        int q = (((int)std::lround(rot / 90) % 4) + 4) % 4;
        UINT W = q & 1 ? p.h : p.w, H = q & 1 ? p.w : p.h;
        size_t bytes = sizeof(BITMAPV5HEADER) + (size_t)W * H * 4;
        HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (!mem) { shell.Toast(T("copy.failed"), Glyph::Warning); return; }
        auto* h = (BITMAPV5HEADER*)GlobalLock(mem);
        *h = {};
        h->bV5Size = sizeof(*h); h->bV5Width = W; h->bV5Height = H; h->bV5Planes = 1; h->bV5BitCount = 32; h->bV5Compression = BI_BITFIELDS;
        h->bV5RedMask = 0xFF0000; h->bV5GreenMask = 0xFF00; h->bV5BlueMask = 0xFF; h->bV5AlphaMask = 0xFF000000; h->bV5CSType = LCS_sRGB; h->bV5Intent = LCS_GM_IMAGES;
        auto* d = (uint32_t*)(h + 1);
        for (UINT y = 0; y < H; ++y) for (UINT x = 0; x < W; ++x) {
            // Output pixel -> source pixel: undo the rotation, then the mirror.
            UINT sx = q == 0 ? x : q == 1 ? y : q == 2 ? p.w - 1 - x : p.w - 1 - y, sy = q == 0 ? y : q == 1 ? p.h - 1 - x : q == 2 ? p.h - 1 - y : x;
            if (flipH) sx = p.w - 1 - sx;
            if (flipV) sy = p.h - 1 - sy;
            uint32_t c = s[(size_t)sy * p.w + sx], a = c >> 24;
            if (a && a < 255) { auto u = [&](int k) { return std::min(255u, ((c >> k & 255) * 255 + a / 2) / a) << k; }; c = (a << 24) | u(16) | u(8) | u(0); }
            d[(size_t)(H - 1 - y) * W + x] = c;
        }
        GlobalUnlock(mem);
        bool ok = false;
        if (OpenClipboard(shell.hwnd)) { EmptyClipboard(); ok = SetClipboardData(CF_DIBV5, mem) != nullptr; CloseClipboard(); }
        if (!ok) GlobalFree(mem);
        shell.Toast(T(ok ? (p.Huge() ? "copy.reduced" : "copied") : "copy.failed"), ok ? Glyph::Copy : Glyph::Warning);
    }

    std::vector<std::pair<std::wstring, const char*>> Shortcuts() override {
        return { { L"←  →", "sc.nextprev" }, { L"+  −", "sc.zoom" }, { L"0", "sc.fit" }, { L"1", "sc.actual" }, { L"W  E", "sc.fitwh" }, { L"R", "sc.rotate" }, { L"H  V", "sc.flip" }, { L"B", "sc.fav" }, { L"Ctrl  E", "sc.edit" }, { L"Ctrl  C", "sc.copy" }, { L"Supr", "sc.trash" }, { L"S", "sc.slide" }, { L"I", "sc.info" }, { L"T", "sc.strip" }, { L"F", "sc.full" }, { L"Esc", "sc.back" } };
    }
    void Key(UINT k, bool ctrl, bool shift, bool alt) override {
        if (editor.on) { if (!alt) editor.Key(k, ctrl, shift); return; }
        if (alt && k == VK_LEFT && files.empty()) k = VK_BROWSER_BACK;
        else if (alt) { if (k == VK_RETURN) ToggleFull(); return; }
        if (settings) { if (k == VK_ESCAPE || k == VK_BROWSER_BACK) settings = false; return; }
        if (files.empty()) {
            if (ctrl && k == 'O') PickFile();
            else if (ctrl && k == 'F') shell.ui.FocusText(MakeId("search"), true);
            else if (k == VK_F5) gallery.Scan();
            else if ((k == VK_ESCAPE || k == VK_BACK || k == VK_BROWSER_BACK) && !search.empty()) { search.clear(); Filter(); }
            else if (k == VK_BACK || k == VK_BROWSER_BACK) { if (!FolderTop(roots, at)) GoFolder(FolderUp(roots, at)); else if (place != Place::Folders) Go(Place::Folders); }
            else if (k == VK_F11) ToggleFull();
            return;
        }
        if (ctrl) {
            if (k == 'O') PickFile();
            else if (k == 'C') CopyImage();
            else if (k == 'E') Edit();
            else if (k == '0') SetFit(FitMode::Window);
            else if (k == '1') ZoomCentre(1);
            else if (k == VK_ADD || k == VK_OEM_PLUS) ZoomCentre(goal.zoom * 1.25f);
            else if (k == VK_SUBTRACT || k == VK_OEM_MINUS) ZoomCentre(goal.zoom / 1.25f);
            return;
        }
        switch (k) {
        case VK_DELETE: Trash(); break;
        case VK_RIGHT: case VK_NEXT: case VK_SPACE: case VK_BROWSER_FORWARD: Step(1); break;
        case VK_LEFT: case VK_PRIOR: case VK_BACK: Step(-1); break;
        case VK_BROWSER_BACK: ToGallery(); break;
        case 'B': ToggleFav(wanted); break;
        case VK_HOME: Show(0); break;
        case VK_END: Show((int)files.size() - 1); break;
        case VK_UP: case VK_DOWN: goal.y += k == VK_UP ? 80.f : -80.f; if (cur.pic) ClampPan(goal); break;
        case VK_ADD: case VK_OEM_PLUS: ZoomCentre(goal.zoom * 1.25f); break;
        case VK_SUBTRACT: case VK_OEM_MINUS: ZoomCentre(goal.zoom / 1.25f); break;
        case '0': case VK_NUMPAD0: SetFit(FitMode::Window); break;
        case '1': case VK_NUMPAD1: ZoomCentre(1); break;
        case 'W': SetFit(FitMode::Width); break;
        case 'E': SetFit(FitMode::Height); break;
        case 'R': Rotate(shift ? -1 : 1); break;
        case 'H': Flip(true); break;
        case 'V': Flip(false); break;
        case 'F': case VK_F11: ToggleFull(); break;
        case 'S': case VK_F5: ToggleSlideshow(); break;
        case 'I': if (!files.empty()) ToggleInfo(); break;
        case 'T': Settings::SetBool(L"strip", !Settings::GetBool(L"strip", true)); break;
        case VK_ESCAPE: if (slideshow) ToggleSlideshow(); else if (shell.fullscreen) ToggleFull(); else if (info) ToggleInfo(); else ToGallery(); break;
        }
    }

    bool Message(UINT m, WPARAM, LPARAM, LRESULT&) override {
        if (m == WM_DISPLAYCHANGE || m == WM_EXITSIZEMOVE) ReadMonitorProfile();
        return false;
    }

    // ---- Preferences -------------------------------------------------------

    void DrawSettings(const RectF& w) {
        Ui& ui = shell.ui;
        shell.forceDark = false; shell.cursorHidden = false;
        RectF bk{ 12, 4, 32, 32 };
        shell.CaptionHole(bk);
        if (ui.IconButton(MakeId("back"), bk, Glyph::Back, ui.pal.text, true, T("back"), 14)) { settings = false; return; }
        ui.Label("st", T("settings"), { 56, 0, 300, kCap }, 13.5f, ui.pal.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        RectF v{ 0, kCap, w.w, w.h - kCap };
        float W = std::min(720.f, w.w - 48), off = setScroll.Begin(MakeId("set"), v);
        Form f((w.w - W) / 2, W, v.y + 20 - off);
        float y0 = f.y;
        f.Title(T("settings.viewer"));
        f.Begin(5);
        {
            RectF c = f.Row(T("set.background"), L"", 220, Glyph::Picture);
            int sel = Settings::Get(L"background", L"theme") == L"dark";
            if (ui.Segmented(MakeId("bg"), c, { T("set.background.theme"), T("set.background.dark") }, sel)) Settings::Set(L"background", sel ? L"dark" : L"theme");
            c = f.Row(T("set.wheel"), T("set.wheel.d"), 260, Glyph::ZoomIn);
            sel = Settings::Get(L"wheel", L"zoom") != L"zoom";
            if (ui.Segmented(MakeId("wh"), c, { T("set.wheel.zoom"), T("set.wheel.nav") }, sel)) Settings::Set(L"wheel", sel ? L"nav" : L"zoom");
            c = f.Row(T("strip"), T("set.strip.d"), 48, Glyph::Film);
            bool b = Settings::GetBool(L"strip", true);
            if (ui.Toggle(MakeId("strip"), c, b, T("strip"))) Settings::SetBool(L"strip", b);
            c = f.Row(T("set.loop"), T("set.loop.d"), 48, Glyph::RepeatAll);
            b = Settings::GetBool(L"loop", true);
            if (ui.Toggle(MakeId("loop"), c, b, T("set.loop"))) Settings::SetBool(L"loop", b);
            c = f.Row(T("set.slide"), L"", 260, Glyph::Slideshow);
            float s = SlideSecs();
            if (ui.Slider(MakeId("secs"), { c.x, c.y, c.w - 50, c.h }, s, 2, 30, T("set.slide"), nullptr, 1.f / 28, 4, TN("seconds", (int)std::lround(s)))) Settings::SetInt(L"slide.secs", (int)std::lround(s));
            shell.gfx.Text(std::to_wstring((int)SlideSecs()) + L" s", { c.r() - 44, c.y, 44, c.h }, 13, ui.pal.textDim, DWRITE_FONT_WEIGHT_NORMAL, Align::Right);
        }
        f.End();
        Updates::Form(f);
        AppearanceForm(f);
        AboutForm(f, { { L"libjxl", L"0.13.0", L"BSD 3-Clause" }, { L"Highway", L"", L"Apache 2.0 / BSD 3-Clause" }, { L"Brotli", L"", L"MIT" }, { L"skcms", L"", L"BSD 3-Clause" } });
        setScroll.End(f.y - y0 + 40);
    }
};
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    static Framed app;
    return shell.Run(inst, show, &app);
}
