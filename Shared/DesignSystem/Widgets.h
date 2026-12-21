#pragma once
#include "Shell.h"
#include "../WindowsIntegration/Files.h"
#include "../CommonInfrastructure/Collections.h"

// Scrolling viewport: smooth wheel, draggable bar, follows keyboard focus.
struct ScrollArea {
    float target = 0, content = 0;
    RectF view{};
    float Begin(Id id, const RectF& r);        // returns the current offset; clips drawing and hit-testing
    void End(float contentH);                  // content height measured from the top of the area
    void ScrollTo(float y0, float y1);         // makes [y0,y1] visible
private:
    Id id_ = 0;
    float cur_ = 0, grab_ = -1;
};

// Settings-style form: titled cards with rows.
struct Form {
    float x, w, y;
    Form(float x, float w, float y) : x(x), w(w), y(y) {}
    void Title(const std::wstring& t);
    void Begin(int rows, float rowH = 56);     // card for n rows
    RectF Row(const std::wstring& title, const std::wstring& desc, float controlW, wchar_t icon = 0);   // returns the control area
    void End() { y += 18; }
    void Text(const std::wstring& t);          // wrapped paragraph
private:
    float rowH_ = 56; int i_ = 0;
};

// Common preference cards (theme, accent, language, animations, transparency) and the About card.
void AppearanceForm(Form& f);
struct Notice { std::wstring name, version, licence; };
void AboutForm(Form& f, const std::vector<Notice>& notices);

// Icon, title, text and up to two buttons, centred. Returns 1 or 2 when a button is pressed.
int EmptyState(const RectF& r, wchar_t icon, const std::wstring& title, const std::wstring& body, const std::wstring& b1 = L"", const std::wstring& b2 = L"");

// ---- Folder browsing, the same in every library ------------------------------

// Title that shows where the person is: back button (unless the app has its own) and one link per folder above. True when `at` changes.
bool FolderPath(float x, float y, float W, float size, const std::wstring& top, const std::vector<std::wstring>& roots, std::wstring& at, bool button = true);
// Grid of subfolder cards. `open` receives the folder chosen, `menu` the index of the one right-clicked. Returns the y below it.
struct FolderGridLook { float minW, gap, aspect; wchar_t icon; };
float FolderGrid(const std::vector<SubFolder>& v, float x, float y, float W, const RectF& clip, const FolderGridLook& look,
                 const std::function<ID2D1Bitmap*(size_t item, bool* failed)>& cover, const std::function<std::wstring(size_t n)>& count, std::wstring& open, int& menu);
// Menu to add, rescan and remove the folders of a library.
void FoldersMenu(float x, float y, const std::vector<std::wstring>& folders, std::function<void()> add, std::function<void()> rescan, std::function<void(std::wstring)> remove);

// ---- Side menu, the same in every application ---------------------------------

// Navigation column under the caption: icons only when the window is narrow.
struct SideBar {
    static float Width(const RectF& w) { return w.w < 900 ? 64.f : 224.f; }
    SideBar(ScrollArea& s, const RectF& r);
    bool Item(uint64_t salt, const std::wstring& label, wchar_t icon, bool on, bool* ctx = nullptr, const std::wstring& count = L"");
    bool Head(const char* key, const char* addTip = nullptr);   // section title; true when its + button is pressed
    void Note(const std::wstring& text);
    void End(float pad = 12) { s_.End(y_ - y0_ + pad); }
private:
    ScrollArea& s_; RectF r_; bool wide_; float y_, y0_;
};

// ---- Collections ---------------------------------------------------------------

// Asks for a name and creates a collection; `done` receives its id.
void NewCollection(Collections& c, std::vector<std::wstring> paths, const std::wstring& name, std::function<void(int)> done);
// "Add to collection" with every collection and a new one. `done` runs after a change.
MenuItem AddToCollectionMenu(Collections& c, std::vector<std::wstring> paths, std::function<void(int)> done);
// Rename and delete. `gone` runs after deleting it.
std::vector<MenuItem> CollectionMenu(Collections& c, int id, std::function<void()> gone);
// Their section in the side menu. `on` is the one on screen (0: none).
void CollectionItems(SideBar& b, Collections& c, int on, std::function<void(int)> go, std::function<void()> gone);
// Buttons of an open collection, aligned to `right`: add files, add a folder and, except in the favourites, rename and delete. Returns their left edge.
float CollectionTools(Collections& c, int id, float right, float y, const Files::Filter& files, std::function<void()> changed, std::function<void()> gone);
// Line shown when some of its files cannot be found. Returns the y below it.
float MissingNote(Collections& c, int id, const std::vector<std::wstring>& missing, float x, float y, float W, std::function<void()> changed);
// Heart on the corner of a card, always visible on favourites. True when it changed.
bool HeartBadge(Collections& c, const std::wstring& path, const RectF& card, float hover);
