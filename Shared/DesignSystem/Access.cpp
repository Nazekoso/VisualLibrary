#include "Access.h"
#include "../Localization/I18n.h"
#include <uiautomation.h>
#include <unordered_map>

namespace {

HWND g_hwnd = nullptr;
Ui* g_ui = nullptr;
const float* g_dpi = nullptr;

const AccNode* FindNode(Id id) {
    if (!g_ui) return nullptr;
    for (auto& n : g_ui->acc) if (n.id == id) return &n;
    return nullptr;
}

int IndexOf(Id id) {
    if (!g_ui) return -1;
    for (size_t i = 0; i < g_ui->acc.size(); ++i) if (g_ui->acc[i].id == id) return (int)i;
    return -1;
}

UiaRect ToScreen(const RectF& r) {
    POINT o{ 0, 0 };
    ClientToScreen(g_hwnd, &o);
    double s = *g_dpi / 96.0;
    return { o.x + r.x * s, o.y + r.y * s, r.w * s, r.h * s };
}

class Root;
Root* g_root = nullptr;

class Elem : public IRawElementProviderSimple, public IRawElementProviderFragment, public IInvokeProvider, public IToggleProvider,
             public IRangeValueProvider, public IValueProvider {
public:
    explicit Elem(Id id) : id_(id) {}
    Id id() const { return id_; }

    // IUnknown
    IFACEMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&ref_); }
    IFACEMETHODIMP_(ULONG) Release() override { LONG r = InterlockedDecrement(&ref_); if (!r) delete this; return r; }
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IRawElementProviderSimple)) *ppv = static_cast<IRawElementProviderSimple*>(this);
        else if (riid == __uuidof(IRawElementProviderFragment)) *ppv = static_cast<IRawElementProviderFragment*>(this);
        else if (riid == __uuidof(IInvokeProvider)) *ppv = static_cast<IInvokeProvider*>(this);
        else if (riid == __uuidof(IToggleProvider)) *ppv = static_cast<IToggleProvider*>(this);
        else if (riid == __uuidof(IRangeValueProvider)) *ppv = static_cast<IRangeValueProvider*>(this);
        else if (riid == __uuidof(IValueProvider)) *ppv = static_cast<IValueProvider*>(this);
        else { *ppv = nullptr; return E_NOINTERFACE; }
        AddRef();
        return S_OK;
    }

    // IRawElementProviderSimple
    IFACEMETHODIMP get_ProviderOptions(ProviderOptions* r) override { *r = ProviderOptions_ServerSideProvider | ProviderOptions_UseComThreading; return S_OK; }
    IFACEMETHODIMP GetPatternProvider(PATTERNID pid, IUnknown** r) override {
        *r = nullptr;
        const AccNode* n = FindNode(id_);
        if (!n) return UIA_E_ELEMENTNOTAVAILABLE;
        if (pid == UIA_InvokePatternId && (n->role == AccRole::Button || n->role == AccRole::Tab)) *r = static_cast<IInvokeProvider*>(this);
        else if (pid == UIA_TogglePatternId && n->role == AccRole::CheckBox) *r = static_cast<IToggleProvider*>(this);
        else if (pid == UIA_RangeValuePatternId && n->role == AccRole::Slider) *r = static_cast<IRangeValueProvider*>(this);
        else if (pid == UIA_ValuePatternId && (n->role == AccRole::Edit || n->role == AccRole::Slider)) *r = static_cast<IValueProvider*>(this);
        if (*r) AddRef();
        return S_OK;
    }
    IFACEMETHODIMP GetPropertyValue(PROPERTYID pid, VARIANT* v) override {
        v->vt = VT_EMPTY;
        const AccNode* n = FindNode(id_);
        if (!n) return UIA_E_ELEMENTNOTAVAILABLE;
        auto str = [&](const std::wstring& s) { if (!s.empty()) { v->vt = VT_BSTR; v->bstrVal = SysAllocString(s.c_str()); } };
        auto boolean = [&](bool b) { v->vt = VT_BOOL; v->boolVal = b ? VARIANT_TRUE : VARIANT_FALSE; };
        switch (pid) {
        case UIA_ControlTypePropertyId:
            v->vt = VT_I4;
            v->lVal = n->role == AccRole::Button ? UIA_ButtonControlTypeId : n->role == AccRole::CheckBox ? UIA_CheckBoxControlTypeId
                    : n->role == AccRole::Tab ? UIA_TabItemControlTypeId : n->role == AccRole::Edit ? UIA_EditControlTypeId
                    : n->role == AccRole::Slider ? UIA_SliderControlTypeId : UIA_TextControlTypeId;
            break;
        case UIA_NamePropertyId: str(n->name); break;
        case UIA_HelpTextPropertyId: str(n->help); break;
        case UIA_ItemStatusPropertyId: if (n->role == AccRole::Tab && n->selected) str(T("acc.current")); break;
        case UIA_AutomationIdPropertyId: { wchar_t b[24]; swprintf_s(b, L"wt%016llX", (unsigned long long)n->id); str(b); break; }
        case UIA_FrameworkIdPropertyId: str(kApp.id); break;
        case UIA_IsEnabledPropertyId: boolean(n->enabled); break;
        case UIA_IsKeyboardFocusablePropertyId: boolean(n->focusable); break;
        case UIA_HasKeyboardFocusPropertyId: boolean(g_ui && g_ui->Focused() == n->id && GetFocus() == g_hwnd); break;
        case UIA_IsOffscreenPropertyId: boolean(n->offscreen); break;
        case UIA_IsControlElementPropertyId: case UIA_IsContentElementPropertyId: boolean(true); break;
        }
        return S_OK;
    }
    IFACEMETHODIMP get_HostRawElementProvider(IRawElementProviderSimple** r) override { *r = nullptr; return S_OK; }

    // IRawElementProviderFragment
    IFACEMETHODIMP Navigate(NavigateDirection dir, IRawElementProviderFragment** r) override;
    IFACEMETHODIMP GetRuntimeId(SAFEARRAY** r) override {
        int ids[3] = { UiaAppendRuntimeId, (int)(uint32_t)id_, (int)(uint32_t)(id_ >> 32) };
        *r = SafeArrayCreateVector(VT_I4, 0, 3);
        if (!*r) return E_OUTOFMEMORY;
        for (LONG i = 0; i < 3; ++i) SafeArrayPutElement(*r, &i, &ids[i]);
        return S_OK;
    }
    IFACEMETHODIMP get_BoundingRectangle(UiaRect* r) override {
        const AccNode* n = FindNode(id_);
        if (!n) return UIA_E_ELEMENTNOTAVAILABLE;
        *r = n->offscreen ? UiaRect{} : ToScreen(n->rect);
        return S_OK;
    }
    IFACEMETHODIMP GetEmbeddedFragmentRoots(SAFEARRAY** r) override { *r = nullptr; return S_OK; }
    IFACEMETHODIMP SetFocus() override {
        const AccNode* n = FindNode(id_);
        if (!n) return UIA_E_ELEMENTNOTAVAILABLE;
        if (n->focusable) { g_ui->SetFocus(id_, true); InvalidateRect(g_hwnd, nullptr, FALSE); }
        return S_OK;
    }
    IFACEMETHODIMP get_FragmentRoot(IRawElementProviderFragmentRoot** r) override;

    // IInvokeProvider / IToggleProvider: activation runs through the widget on the next frame.
    IFACEMETHODIMP Invoke() override { return Activate(); }
    IFACEMETHODIMP Toggle() override { return Activate(); }
    IFACEMETHODIMP get_ToggleState(ToggleState* r) override {
        const AccNode* n = FindNode(id_);
        if (!n) return UIA_E_ELEMENTNOTAVAILABLE;
        *r = n->toggled ? ToggleState_On : ToggleState_Off;
        return S_OK;
    }

    // IRangeValueProvider (sliders) and IValueProvider (text boxes, and the readable value of sliders).
    IFACEMETHODIMP SetValue(double v) override {
        const AccNode* n = FindNode(id_);
        if (!n) return UIA_E_ELEMENTNOTAVAILABLE;
        g_ui->RequestValue(id_, (float)v);
        InvalidateRect(g_hwnd, nullptr, FALSE);
        return S_OK;
    }
    IFACEMETHODIMP get_Value(double* r) override { const AccNode* n = FindNode(id_); if (!n) return UIA_E_ELEMENTNOTAVAILABLE; *r = n->value; return S_OK; }
    IFACEMETHODIMP get_Minimum(double* r) override { const AccNode* n = FindNode(id_); if (!n) return UIA_E_ELEMENTNOTAVAILABLE; *r = n->vmin; return S_OK; }
    IFACEMETHODIMP get_Maximum(double* r) override { const AccNode* n = FindNode(id_); if (!n) return UIA_E_ELEMENTNOTAVAILABLE; *r = n->vmax; return S_OK; }
    IFACEMETHODIMP get_SmallChange(double* r) override { const AccNode* n = FindNode(id_); if (!n) return UIA_E_ELEMENTNOTAVAILABLE; *r = (n->vmax - n->vmin) * 0.05; return S_OK; }
    IFACEMETHODIMP get_LargeChange(double* r) override { const AccNode* n = FindNode(id_); if (!n) return UIA_E_ELEMENTNOTAVAILABLE; *r = (n->vmax - n->vmin) * 0.1; return S_OK; }
    IFACEMETHODIMP get_IsReadOnly(BOOL* r) override { const AccNode* n = FindNode(id_); *r = !n || !n->enabled; return S_OK; }
    IFACEMETHODIMP SetValue(LPCWSTR s) override {
        const AccNode* n = FindNode(id_);
        if (!n) return UIA_E_ELEMENTNOTAVAILABLE;
        if (n->role != AccRole::Edit) return UIA_E_INVALIDOPERATION;
        g_ui->RequestText(id_, s ? s : L"");
        InvalidateRect(g_hwnd, nullptr, FALSE);
        return S_OK;
    }
    IFACEMETHODIMP get_Value(BSTR* r) override { const AccNode* n = FindNode(id_); if (!n) return UIA_E_ELEMENTNOTAVAILABLE; *r = SysAllocString(n->text.c_str()); return S_OK; }

private:
    LONG ref_ = 1;
    Id id_;
    HRESULT Activate() {
        const AccNode* n = FindNode(id_);
        if (!n) return UIA_E_ELEMENTNOTAVAILABLE;
        if (!n->enabled) return UIA_E_ELEMENTNOTENABLED;
        g_ui->RequestInvoke(id_);
        InvalidateRect(g_hwnd, nullptr, FALSE);
        return S_OK;
    }
};

class Root : public IRawElementProviderSimple, public IRawElementProviderFragment, public IRawElementProviderFragmentRoot {
public:
    std::unordered_map<Id, Elem*> cache;   // one stable COM object per widget id (holds a reference)

    Elem* Get(Id id) {
        auto it = cache.find(id);
        if (it != cache.end()) return it->second;
        Elem* e = new Elem(id);
        cache[id] = e;
        return e;
    }
    template <class T> HRESULT Out(Id id, T** r) {
        Elem* e = Get(id);
        e->AddRef();
        *r = e;
        return S_OK;
    }

    IFACEMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&ref_); }
    IFACEMETHODIMP_(ULONG) Release() override { LONG r = InterlockedDecrement(&ref_); if (!r) delete this; return r; }
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IRawElementProviderSimple)) *ppv = static_cast<IRawElementProviderSimple*>(this);
        else if (riid == __uuidof(IRawElementProviderFragment)) *ppv = static_cast<IRawElementProviderFragment*>(this);
        else if (riid == __uuidof(IRawElementProviderFragmentRoot)) *ppv = static_cast<IRawElementProviderFragmentRoot*>(this);
        else { *ppv = nullptr; return E_NOINTERFACE; }
        AddRef();
        return S_OK;
    }

    IFACEMETHODIMP get_ProviderOptions(ProviderOptions* r) override { *r = ProviderOptions_ServerSideProvider | ProviderOptions_UseComThreading; return S_OK; }
    IFACEMETHODIMP GetPatternProvider(PATTERNID, IUnknown** r) override { *r = nullptr; return S_OK; }
    IFACEMETHODIMP GetPropertyValue(PROPERTYID pid, VARIANT* v) override {
        v->vt = VT_EMPTY;
        if (pid == UIA_NamePropertyId) { v->vt = VT_BSTR; v->bstrVal = SysAllocString(kApp.name); }
        return S_OK;
    }
    IFACEMETHODIMP get_HostRawElementProvider(IRawElementProviderSimple** r) override { return UiaHostProviderFromHwnd(g_hwnd, r); }

    IFACEMETHODIMP Navigate(NavigateDirection dir, IRawElementProviderFragment** r) override {
        *r = nullptr;
        if (!g_ui || g_ui->acc.empty()) return S_OK;
        if (dir == NavigateDirection_FirstChild) return Out(g_ui->acc.front().id, r);
        if (dir == NavigateDirection_LastChild) return Out(g_ui->acc.back().id, r);
        return S_OK;
    }
    IFACEMETHODIMP GetRuntimeId(SAFEARRAY** r) override { *r = nullptr; return S_OK; }
    IFACEMETHODIMP get_BoundingRectangle(UiaRect* r) override { *r = {}; return S_OK; }
    IFACEMETHODIMP GetEmbeddedFragmentRoots(SAFEARRAY** r) override { *r = nullptr; return S_OK; }
    IFACEMETHODIMP SetFocus() override { return S_OK; }
    IFACEMETHODIMP get_FragmentRoot(IRawElementProviderFragmentRoot** r) override { *r = this; AddRef(); return S_OK; }

    IFACEMETHODIMP ElementProviderFromPoint(double x, double y, IRawElementProviderFragment** r) override {
        *r = nullptr;
        if (!g_ui) return S_OK;
        POINT o{ 0, 0 };
        ClientToScreen(g_hwnd, &o);
        float s = *g_dpi / 96.f, px = (float)((x - o.x) / s), py = (float)((y - o.y) / s);
        // Last drawn is topmost; prefer interactive widgets over text under the same point.
        for (int pass = 0; pass < 2; ++pass)
            for (auto it = g_ui->acc.rbegin(); it != g_ui->acc.rend(); ++it)
                if (!it->offscreen && it->rect.contains(px, py) && (pass == 1 || it->focusable)) return Out(it->id, r);
        return S_OK;
    }
    IFACEMETHODIMP GetFocus(IRawElementProviderFragment** r) override {
        *r = nullptr;
        if (g_ui && FindNode(g_ui->Focused())) return Out(g_ui->Focused(), r);
        return S_OK;
    }

private:
    LONG ref_ = 1;
};

IFACEMETHODIMP Elem::Navigate(NavigateDirection dir, IRawElementProviderFragment** r) {
    *r = nullptr;
    int i = IndexOf(id_);
    if (i < 0) return UIA_E_ELEMENTNOTAVAILABLE;
    if (dir == NavigateDirection_Parent) { *r = g_root; g_root->AddRef(); return S_OK; }
    if (dir == NavigateDirection_NextSibling && i + 1 < (int)g_ui->acc.size()) return g_root->Out(g_ui->acc[i + 1].id, r);
    if (dir == NavigateDirection_PreviousSibling && i > 0) return g_root->Out(g_ui->acc[i - 1].id, r);
    return S_OK;
}

IFACEMETHODIMP Elem::get_FragmentRoot(IRawElementProviderFragmentRoot** r) { *r = g_root; g_root->AddRef(); return S_OK; }

// State seen at the previous frame, to raise change events.
Id g_lastFocus = 0;
uint64_t g_lastShape = 0;
std::unordered_map<Id, bool> g_lastToggle;

}

namespace Access {

void Init(HWND hwnd, Ui* ui, const float* dpi) {
    g_hwnd = hwnd; g_ui = ui; g_dpi = dpi;
    g_root = new Root();
}

bool OnGetObject(WPARAM wp, LPARAM lp, LRESULT& result) {
    if ((LONG)lp != UiaRootObjectId || !g_root) return false;
    result = UiaReturnRawElementProvider(g_hwnd, wp, lp, g_root);
    return true;
}

void AfterFrame() {
    if (!g_root || !g_ui) return;
    // Drop cached objects of widgets that no longer exist (clients holding them get "not available").
    uint64_t shape = 1469598103934665603ull;
    for (auto& n : g_ui->acc) { shape ^= n.id; shape *= 1099511628211ull; }
    bool changed = shape != g_lastShape;
    if (changed && g_root->cache.size() > g_ui->acc.size() * 2 + 64) {
        for (auto it = g_root->cache.begin(); it != g_root->cache.end();)
            if (!FindNode(it->first)) { it->second->Release(); it = g_root->cache.erase(it); } else ++it;
    }
    if (!UiaClientsAreListening()) { g_lastShape = shape; g_lastFocus = g_ui->Focused(); return; }
    if (changed) UiaRaiseStructureChangedEvent(g_root, StructureChangeType_ChildrenInvalidated, nullptr, 0);
    g_lastShape = shape;

    Id f = g_ui->Focused();
    if (f != g_lastFocus && FindNode(f)) UiaRaiseAutomationEvent(g_root->Get(f), UIA_AutomationFocusChangedEventId);
    g_lastFocus = f;

    for (auto& n : g_ui->acc) {
        if (n.role != AccRole::CheckBox) continue;
        auto it = g_lastToggle.find(n.id);
        if (it != g_lastToggle.end() && it->second != n.toggled) {
            VARIANT o{}, v{};
            o.vt = v.vt = VT_I4;
            o.lVal = it->second ? ToggleState_On : ToggleState_Off;
            v.lVal = n.toggled ? ToggleState_On : ToggleState_Off;
            UiaRaiseAutomationPropertyChangedEvent(g_root->Get(n.id), UIA_ToggleToggleStatePropertyId, o, v);
        }
        g_lastToggle[n.id] = n.toggled;
    }
}

void Announce(const std::wstring& text) {
    if (!g_root || text.empty() || !UiaClientsAreListening()) return;
    // UiaRaiseNotificationEvent exists from Windows 10 1709: resolve it at run time.
    using Fn = HRESULT(WINAPI*)(IRawElementProviderSimple*, NotificationKind, NotificationProcessing, BSTR, BSTR);
    static Fn fn = (Fn)GetProcAddress(GetModuleHandleW(L"uiautomationcore.dll"), "UiaRaiseNotificationEvent");
    if (!fn) return;
    BSTR t = SysAllocString(text.c_str()), a = SysAllocString(L"Status");
    fn(g_root, NotificationKind_ActionCompleted, NotificationProcessing_ImportantMostRecent, t, a);
    SysFreeString(t); SysFreeString(a);
}

void Shutdown() {
    if (!g_root) return;
    UiaReturnRawElementProvider(g_hwnd, 0, 0, nullptr);
    UiaDisconnectAllProviders();
    for (auto& [id, e] : g_root->cache) e->Release();
    g_root->cache.clear();
    g_root->Release();
    g_root = nullptr;
    g_ui = nullptr;
}

}
