#include <resolute/toolwindow.h>

#include <oleauto.h>
#include <uiautomation.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cwchar>
#include <utility>

namespace rui {

namespace {

constexpr wchar_t kToolWindowSelfProp[]     = L"ResoluteToolWindowSelf";
constexpr wchar_t kSettingsPanelSelfProp[]  = L"ResoluteToolSettingsSelf";
constexpr wchar_t kAboutPanelSelfProp[]     = L"ResoluteToolAboutSelf";

constexpr int kSidebarCtrlId         = 5001;
constexpr int kStatusBarCtrlId       = 5002;
constexpr int kActivityListCtrlId    = 5003;
constexpr int kActivityEmptyCtrlId   = 5004;
constexpr int kAboutEditCtrlId       = 5005;
constexpr int kSettingsThemeCtrlId   = 5006;
constexpr int kSettingsDensityCtrlId = 5007;
constexpr int kSettingsOptCtrlBase   = 5020;

constexpr int kOverflowCmdBase       = 5200;

constexpr wchar_t kSettingThemeKey[]   = L"theme";
constexpr wchar_t kSettingDensityKey[] = L"density";

std::wstring DensityToString(ToolDensity d) {
    switch (d) {
    case ToolDensity::Compact:     return L"Compact";
    case ToolDensity::Normal:      return L"Normal";
    case ToolDensity::Comfortable: return L"Comfortable";
    }
    return L"Normal";
}

ToolDensity StringToDensity(const std::wstring& s) {
    if (s == L"Compact")     return ToolDensity::Compact;
    if (s == L"Comfortable") return ToolDensity::Comfortable;
    return ToolDensity::Normal;
}

std::wstring ThemeModeToString(Theme::Mode m) {
    switch (m) {
    case Theme::Mode::Dark:   return L"Dark";
    case Theme::Mode::Light:  return L"Light";
    case Theme::Mode::System: return L"System";
    }
    return L"Dark";
}

Theme::Mode StringToThemeMode(const std::wstring& s) {
    if (s == L"Light")  return Theme::Mode::Light;
    if (s == L"System") return Theme::Mode::System;
    return Theme::Mode::Dark;
}

bool PointInRectF(float x, float y, const D2D1_RECT_F& r) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

std::wstring ReadWindowTextFull(HWND hwnd) {
    if (!hwnd) return {};
    const int len = GetWindowTextLengthW(hwnd);
    if (len <= 0) return {};
    std::wstring buf(static_cast<size_t>(len) + 1u, L'\0');
    const int copied = GetWindowTextW(hwnd, buf.data(), len + 1);
    buf.resize(copied > 0 ? static_cast<size_t>(copied) : 0u);
    return buf;
}

struct SettingsLayoutMetrics {
    int pad    = 16;
    int labelW = 160;
    int ctrlX  = 188;
    int ctrlW  = 200;
    int rowH   = 36;
    int ctrlH  = 28;
    int dropH  = 140;
};

SettingsLayoutMetrics ComputeSettingsMetrics(const RECT& rc, int dpi) {
    SettingsLayoutMetrics m;
    m.pad    = Dpi::Scale(16, dpi);
    m.labelW = Dpi::Scale(160, dpi);
    m.ctrlX  = m.pad + m.labelW + Dpi::Scale(12, dpi);
    m.ctrlW  = (std::max)(Dpi::Scale(140, dpi),
                          (std::min)(Dpi::Scale(240, dpi), static_cast<int>(rc.right - m.ctrlX - m.pad)));
    m.rowH   = Dpi::Scale(36, dpi);
    m.ctrlH  = Dpi::Scale(28, dpi);
    m.dropH  = Dpi::Scale(140, dpi);
    return m;
}

class ToolWindowHeaderButtonUiaProvider final
    : public IRawElementProviderSimple
    , public IRawElementProviderFragment
    , public IInvokeProvider {
public:
    ToolWindowHeaderButtonUiaProvider(ToolWindowUiaProvider* root, int sectionIndex, int actionId, bool isOverflow);
    ~ToolWindowHeaderButtonUiaProvider();
    ToolWindowHeaderButtonUiaProvider(const ToolWindowHeaderButtonUiaProvider&) = delete;
    ToolWindowHeaderButtonUiaProvider& operator=(const ToolWindowHeaderButtonUiaProvider&) = delete;

    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_refCount; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG r = --m_refCount;
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_INVALIDARG;
        *ppv = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IRawElementProviderSimple)) {
            *ppv = static_cast<IRawElementProviderSimple*>(this);
        } else if (riid == __uuidof(IRawElementProviderFragment)) {
            *ppv = static_cast<IRawElementProviderFragment*>(this);
        } else if (riid == __uuidof(IInvokeProvider)) {
            *ppv = static_cast<IInvokeProvider*>(this);
        } else {
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_ProviderOptions(ProviderOptions* pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        *pRetVal = ProviderOptions_ServerSideProvider;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPatternProvider(PATTERNID patternId, IUnknown** pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        *pRetVal = nullptr;
        if (patternId == UIA_InvokePatternId) {
            *pRetVal = static_cast<IInvokeProvider*>(this);
            AddRef();
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPropertyValue(PROPERTYID propertyId, VARIANT* pRetVal) override;
    HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(IRawElementProviderSimple** pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        *pRetVal = nullptr;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Navigate(NavigateDirection direction, IRawElementProviderFragment** pRetVal) override;
    HRESULT STDMETHODCALLTYPE GetRuntimeId(SAFEARRAY** pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        const int id[] = {UiaAppendRuntimeId, 3000 + m_sectionIndex * 100 + (m_isOverflow ? 99 : m_actionId)};
        SAFEARRAY* sa = SafeArrayCreateVector(VT_I4, 0, 2);
        if (!sa) return E_OUTOFMEMORY;
        for (LONG i = 0; i < 2; ++i) {
            int val = id[i];
            SafeArrayPutElement(sa, &i, &val);
        }
        *pRetVal = sa;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_BoundingRectangle(UiaRect* pRetVal) override;
    HRESULT STDMETHODCALLTYPE GetEmbeddedFragmentRoots(SAFEARRAY** pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        *pRetVal = nullptr;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetFocus() override;
    HRESULT STDMETHODCALLTYPE get_FragmentRoot(IRawElementProviderFragmentRoot** pRetVal) override;
    HRESULT STDMETHODCALLTYPE Invoke() override;

private:
    ToolWindowUiaProvider* m_root = nullptr;
    int  m_sectionIndex = -1;
    int  m_actionId     = 0;
    std::atomic<ULONG> m_refCount{1};
    bool m_isOverflow   = false;
};

} // namespace

// ── UI Automation Root Provider ─────────────────────────────────

class ToolWindowUiaProvider final
    : public IRawElementProviderSimple
    , public IRawElementProviderFragment
    , public IRawElementProviderFragmentRoot
    , public IValueProvider {
public:
    explicit ToolWindowUiaProvider(ToolWindow* owner) : m_owner(owner) {}
    void Disconnect() { m_owner.store(nullptr, std::memory_order_release); }
    ToolWindow* Owner() const { return m_owner.load(std::memory_order_acquire); }

    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_refCount; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG r = --m_refCount;
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_INVALIDARG;
        *ppv = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IRawElementProviderSimple)) {
            *ppv = static_cast<IRawElementProviderSimple*>(this);
        } else if (riid == __uuidof(IRawElementProviderFragment)) {
            *ppv = static_cast<IRawElementProviderFragment*>(this);
        } else if (riid == __uuidof(IRawElementProviderFragmentRoot)) {
            *ppv = static_cast<IRawElementProviderFragmentRoot*>(this);
        } else if (riid == __uuidof(IValueProvider)) {
            *ppv = static_cast<IValueProvider*>(this);
        } else {
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_ProviderOptions(ProviderOptions* pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        *pRetVal = ProviderOptions_ServerSideProvider;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPatternProvider(PATTERNID patternId, IUnknown** pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        *pRetVal = nullptr;
        if (patternId == UIA_ValuePatternId) {
            *pRetVal = static_cast<IValueProvider*>(this);
            AddRef();
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPropertyValue(PROPERTYID propertyId, VARIANT* pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        VariantInit(pRetVal);
        ToolWindow* owner = Owner();
        if (!owner || !owner->IsAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        if (propertyId == UIA_ControlTypePropertyId) {
            pRetVal->vt   = VT_I4;
            pRetVal->lVal = UIA_WindowControlTypeId;
        } else if (propertyId == UIA_NamePropertyId) {
            const std::wstring n = owner->UiaName();
            pRetVal->vt      = VT_BSTR;
            pRetVal->bstrVal = SysAllocString(n.c_str());
        } else if (propertyId == UIA_IsKeyboardFocusablePropertyId) {
            pRetVal->vt      = VT_BOOL;
            pRetVal->boolVal = VARIANT_TRUE;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(IRawElementProviderSimple** pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        ToolWindow* owner = Owner();
        if (!owner || !owner->Handle()) {
            *pRetVal = nullptr;
            return S_OK;
        }
        return UiaHostProviderFromHwnd(owner->Handle(), pRetVal);
    }

    HRESULT STDMETHODCALLTYPE Navigate(NavigateDirection direction, IRawElementProviderFragment** pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        *pRetVal = nullptr;
        ToolWindow* owner = Owner();
        if (!owner || !owner->IsAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        const int n = owner->HeaderButtonCount();
        if (n <= 0) return S_OK;
        const int sec = owner->ActiveSectionIndex();
        if (direction == NavigateDirection_FirstChild) {
            *pRetVal = new ToolWindowHeaderButtonUiaProvider(
                this, sec, owner->HeaderButtonActionId(0), owner->HeaderButtonIsOverflow(0));
        } else if (direction == NavigateDirection_LastChild) {
            *pRetVal = new ToolWindowHeaderButtonUiaProvider(
                this, sec, owner->HeaderButtonActionId(n - 1), owner->HeaderButtonIsOverflow(n - 1));
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetRuntimeId(SAFEARRAY** pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        *pRetVal = nullptr;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_BoundingRectangle(UiaRect* pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        ToolWindow* owner = Owner();
        if (!owner || !owner->Handle()) return UIA_E_ELEMENTNOTAVAILABLE;
        RECT rc{};
        GetWindowRect(owner->Handle(), &rc);
        pRetVal->left   = static_cast<double>(rc.left);
        pRetVal->top    = static_cast<double>(rc.top);
        pRetVal->width  = static_cast<double>(rc.right - rc.left);
        pRetVal->height = static_cast<double>(rc.bottom - rc.top);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetEmbeddedFragmentRoots(SAFEARRAY** pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        *pRetVal = nullptr;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetFocus() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE get_FragmentRoot(IRawElementProviderFragmentRoot** pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        *pRetVal = this;
        AddRef();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE ElementProviderFromPoint(double x, double y,
                                                       IRawElementProviderFragment** pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        *pRetVal = nullptr;
        ToolWindow* owner = Owner();
        if (!owner || !owner->IsAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        const int n = owner->HeaderButtonCount();
        const int sec = owner->ActiveSectionIndex();
        for (int i = 0; i < n; ++i) {
            const RECT rc = owner->HeaderButtonScreenRect(i);
            if (x >= rc.left && x < rc.right && y >= rc.top && y < rc.bottom) {
                *pRetVal = new ToolWindowHeaderButtonUiaProvider(
                    this, sec, owner->HeaderButtonActionId(i), owner->HeaderButtonIsOverflow(i));
                return S_OK;
            }
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFocus(IRawElementProviderFragment** pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        *pRetVal = nullptr;
        ToolWindow* owner = Owner();
        if (!owner || !owner->IsAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        const int n = owner->HeaderButtonCount();
        const int idx = owner->FocusedHeaderButtonIndex();
        if (owner->HasHeaderKeyboardFocus() && idx >= 0 && idx < n) {
            *pRetVal = new ToolWindowHeaderButtonUiaProvider(
                this, owner->ActiveSectionIndex(),
                owner->HeaderButtonActionId(idx), owner->HeaderButtonIsOverflow(idx));
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE SetValue(LPCWSTR) override { return E_ACCESSDENIED; }
    HRESULT STDMETHODCALLTYPE get_Value(BSTR* pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        *pRetVal = nullptr;
        ToolWindow* owner = Owner();
        if (!owner || !owner->IsAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        const std::wstring v = owner->UiaValue();
        *pRetVal = SysAllocString(v.c_str());
        return *pRetVal ? S_OK : E_OUTOFMEMORY;
    }
    HRESULT STDMETHODCALLTYPE get_IsReadOnly(BOOL* pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        *pRetVal = TRUE;
        return S_OK;
    }

private:
    std::atomic<ToolWindow*> m_owner{nullptr};
    std::atomic<ULONG>       m_refCount{1};
};

namespace {
ToolWindowHeaderButtonUiaProvider::ToolWindowHeaderButtonUiaProvider(
    ToolWindowUiaProvider* root, int sectionIndex, int actionId, bool isOverflow)
    : m_root(root), m_sectionIndex(sectionIndex), m_actionId(actionId), m_isOverflow(isOverflow) {
    if (m_root) m_root->AddRef();
}
ToolWindowHeaderButtonUiaProvider::~ToolWindowHeaderButtonUiaProvider() {
    if (m_root) m_root->Release();
}
HRESULT STDMETHODCALLTYPE ToolWindowHeaderButtonUiaProvider::GetPropertyValue(PROPERTYID propertyId, VARIANT* pRetVal) {
    if (!pRetVal) return E_INVALIDARG;
    VariantInit(pRetVal);
    ToolWindow* owner = m_root ? m_root->Owner() : nullptr;
    if (!owner || !owner->IsAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
    const int idx = owner->FindHeaderButtonIndex(m_sectionIndex, m_actionId, m_isOverflow);
    if (idx < 0) return UIA_E_ELEMENTNOTAVAILABLE;
    if (propertyId == UIA_ControlTypePropertyId) {
        pRetVal->vt   = VT_I4;
        pRetVal->lVal = UIA_ButtonControlTypeId;
    } else if (propertyId == UIA_NamePropertyId) {
        const std::wstring n = owner->HeaderButtonAccessibleName(idx);
        pRetVal->vt      = VT_BSTR;
        pRetVal->bstrVal = SysAllocString(n.c_str());
    } else if (propertyId == UIA_HelpTextPropertyId) {
        const std::wstring h = owner->HeaderButtonHelpText(idx);
        if (!h.empty()) {
            pRetVal->vt      = VT_BSTR;
            pRetVal->bstrVal = SysAllocString(h.c_str());
        }
    } else if (propertyId == UIA_IsEnabledPropertyId) {
        pRetVal->vt      = VT_BOOL;
        pRetVal->boolVal = owner->HeaderButtonIsEnabled(idx) ? VARIANT_TRUE : VARIANT_FALSE;
    }
    return S_OK;
}
HRESULT STDMETHODCALLTYPE ToolWindowHeaderButtonUiaProvider::Navigate(
    NavigateDirection direction, IRawElementProviderFragment** pRetVal) {
    if (!pRetVal) return E_INVALIDARG;
    *pRetVal = nullptr;
    ToolWindow* owner = m_root ? m_root->Owner() : nullptr;
    if (!owner || !owner->IsAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
    const int idx = owner->FindHeaderButtonIndex(m_sectionIndex, m_actionId, m_isOverflow);
    if (idx < 0) return UIA_E_ELEMENTNOTAVAILABLE;
    if (direction == NavigateDirection_Parent) {
        if (m_root) {
            return m_root->QueryInterface(__uuidof(IRawElementProviderFragment),
                                          reinterpret_cast<void**>(pRetVal));
        }
        return S_OK;
    }
    if (direction == NavigateDirection_NextSibling && idx + 1 < owner->HeaderButtonCount()) {
        *pRetVal = new ToolWindowHeaderButtonUiaProvider(
            m_root, m_sectionIndex,
            owner->HeaderButtonActionId(idx + 1), owner->HeaderButtonIsOverflow(idx + 1));
    } else if (direction == NavigateDirection_PreviousSibling && idx > 0) {
        *pRetVal = new ToolWindowHeaderButtonUiaProvider(
            m_root, m_sectionIndex,
            owner->HeaderButtonActionId(idx - 1), owner->HeaderButtonIsOverflow(idx - 1));
    }
    return S_OK;
}
HRESULT STDMETHODCALLTYPE ToolWindowHeaderButtonUiaProvider::get_BoundingRectangle(UiaRect* pRetVal) {
    if (!pRetVal) return E_INVALIDARG;
    ToolWindow* owner = m_root ? m_root->Owner() : nullptr;
    if (!owner || !owner->IsAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
    const int idx = owner->FindHeaderButtonIndex(m_sectionIndex, m_actionId, m_isOverflow);
    if (idx < 0) return UIA_E_ELEMENTNOTAVAILABLE;
    const RECT rc = owner->HeaderButtonScreenRect(idx);
    pRetVal->left   = static_cast<double>(rc.left);
    pRetVal->top    = static_cast<double>(rc.top);
    pRetVal->width  = static_cast<double>(rc.right - rc.left);
    pRetVal->height = static_cast<double>(rc.bottom - rc.top);
    return S_OK;
}
HRESULT STDMETHODCALLTYPE ToolWindowHeaderButtonUiaProvider::SetFocus() {
    ToolWindow* owner = m_root ? m_root->Owner() : nullptr;
    if (!owner || !owner->IsAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
    const int idx = owner->FindHeaderButtonIndex(m_sectionIndex, m_actionId, m_isOverflow);
    if (idx < 0) return UIA_E_ELEMENTNOTAVAILABLE;
    return owner->FocusHeaderButton(idx) ? S_OK : UIA_E_ELEMENTNOTAVAILABLE;
}
HRESULT STDMETHODCALLTYPE ToolWindowHeaderButtonUiaProvider::get_FragmentRoot(
    IRawElementProviderFragmentRoot** pRetVal) {
    if (!pRetVal) return E_INVALIDARG;
    *pRetVal = m_root;
    if (m_root) m_root->AddRef();
    return S_OK;
}
HRESULT STDMETHODCALLTYPE ToolWindowHeaderButtonUiaProvider::Invoke() {
    ToolWindow* owner = m_root ? m_root->Owner() : nullptr;
    if (!owner || !owner->IsAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
    const int idx = owner->FindHeaderButtonIndex(m_sectionIndex, m_actionId, m_isOverflow);
    if (idx < 0) return UIA_E_ELEMENTNOTAVAILABLE;
    if (!owner->HeaderButtonIsEnabled(idx)) return UIA_E_ELEMENTNOTENABLED;
    owner->InvokeHeaderButton(idx);
    return S_OK;
}
} // namespace

// ── Lifecycle ───────────────────────────────────────────────────

ToolWindow::~ToolWindow() {
    if (m_uiaProvider) {
        m_uiaProvider->Disconnect();
        m_uiaProvider->Release();
        m_uiaProvider = nullptr;
    }
    if (m_hwnd) {
        RemovePropW(m_hwnd, kToolWindowSelfProp);
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
    if (m_uiFont) {
        DeleteObject(m_uiFont);
        m_uiFont = nullptr;
    }
    if (m_headingFont) {
        DeleteObject(m_headingFont);
        m_headingFont = nullptr;
    }
    if (m_monoUiFont) {
        DeleteObject(m_monoUiFont);
        m_monoUiFont = nullptr;
    }
    ReleaseDeviceResources();
}

bool ToolWindow::Create(const ToolWindowConfig& config, HINSTANCE hInst, HWND parent) {
    m_config     = config;
    m_hInst      = hInst ? hInst : GetModuleHandleW(nullptr);
    m_parent     = parent;
    m_isTopLevel = (parent == nullptr);

    static const bool winClassOk = [](HINSTANCE inst) {
        WNDCLASSEXW wc{};
        wc.cbSize        = sizeof(wc);
        wc.style         = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc   = WindowProc;
        wc.hInstance     = inst;
        wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"ResoluteToolWindow";
        if (RegisterClassExW(&wc) != 0) return true;
        return GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    }(m_hInst);
    if (!winClassOk) {
        return false;
    }

    const DWORD style = m_isTopLevel
        ? (WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN)
        : (WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN);
    const std::wstring winTitle = m_config.title.empty() ? L"Resolute Tool" : m_config.title;

    m_hwnd = CreateWindowExW(
        0, L"ResoluteToolWindow", winTitle.c_str(), style,
        CW_USEDEFAULT, CW_USEDEFAULT, 920, 620,
        parent, nullptr, m_hInst, this);
    if (!m_hwnd) {
        return false;
    }

    m_dpi = Dpi::Get(m_hwnd);
    if (m_isTopLevel) {
        Theme::ApplyToWindow(m_hwnd);
    }

    // Build section list: tool's declared sections FIRST, then Activity, Settings, About ALWAYS LAST.
    m_sections.clear();
    m_toolSectionCount = static_cast<int>(m_config.sections.size());
    for (int i = 0; i < m_toolSectionCount; ++i) {
        HostedSection hs;
        hs.spec = m_config.sections[static_cast<size_t>(i)];
        if (hs.spec.id.empty()) {
            hs.spec.id = L"tool-" + std::to_wstring(i);
        }
        hs.isBuiltIn = false;
        m_sections.push_back(std::move(hs));
    }

    // Built-in trailing sections (DESIGN.md section 16)
    m_activityIndex = static_cast<int>(m_sections.size());
    {
        HostedSection hs;
        hs.spec.id         = L"activity";
        hs.spec.name       = L"Activity";
        hs.spec.iconName   = "view-list";
        hs.spec.statusText = L"No activity yet";
        hs.isBuiltIn       = true;
        m_sections.push_back(std::move(hs));
    }
    m_settingsIndex = static_cast<int>(m_sections.size());
    {
        HostedSection hs;
        hs.spec.id         = L"settings";
        hs.spec.name       = L"Settings";
        hs.spec.iconName   = "settings";
        hs.spec.statusText = L"Preferences apply immediately";
        hs.isBuiltIn       = true;
        m_sections.push_back(std::move(hs));
    }
    m_aboutIndex = static_cast<int>(m_sections.size());
    {
        HostedSection hs;
        hs.spec.id         = L"about";
        hs.spec.name       = L"About";
        hs.spec.iconName   = "badge-info";
        hs.spec.statusText = winTitle + L" " + m_config.version;
        hs.isBuiltIn       = true;
        m_sections.push_back(std::move(hs));
    }

    // Populate Sidebar with stable IDs and disable reordering so the declared layout cannot drift.
    std::vector<SidebarEntry> sbItems;
    sbItems.reserve(m_sections.size());
    for (int i = 0; i < static_cast<int>(m_sections.size()); ++i) {
        sbItems.push_back(SidebarEntry{
            i,
            m_sections[static_cast<size_t>(i)].spec.name,
            m_sections[static_cast<size_t>(i)].spec.iconName.empty()
                ? std::string("system")
                : m_sections[static_cast<size_t>(i)].spec.iconName
        });
    }
    m_sidebar.SetItems(sbItems);
    m_sidebar.SetReorderEnabled(false);
    m_sidebar.SetShowSelectionIndicator(true);
    m_sidebar.Create(m_hwnd, m_hInst, kSidebarCtrlId);
    m_sidebar.UpdateDpi(m_dpi);

    // Full-width StatusBar spanning both panes
    m_statusBar.Create(m_hwnd, m_hInst, kStatusBarCtrlId);
    m_statusBar.UpdateDpi(m_dpi);

    // Create consumer-supplied content HWNDs
    for (int i = 0; i < m_toolSectionCount; ++i) {
        auto& hs = m_sections[static_cast<size_t>(i)];
        if (hs.spec.createContent) {
            hs.contentHwnd = hs.spec.createContent(m_hwnd);
        }
    }

    // Create real built-in Activity, Settings, and About pages
    RecreateGdiFonts();
    BuildBuiltInPages();

    // Load persisted theme/density/tool options before initial layout
    LoadPersistedSettings();
    SyncSettingsControls();

    // Restore persisted per-monitor placement if top-level
    if (m_isTopLevel) {
        RestorePlacement();
    }

    // Initial selection: first tool section (index 0)
    ActivateSectionInternal(0, true);

    RECT cr{};
    GetClientRect(m_hwnd, &cr);
    LayoutChildren(cr.right - cr.left, cr.bottom - cr.top);
    return true;
}

void ToolWindow::Show(int nCmdShow) {
    if (m_hwnd) {
        ShowWindow(m_hwnd, nCmdShow);
        UpdateWindow(m_hwnd);
    }
}

void ToolWindow::Resize(int x, int y, int w, int h) {
    if (!m_hwnd) return;
    MoveWindow(m_hwnd, x, y, w, h, TRUE);
    RECT cr{};
    GetClientRect(m_hwnd, &cr);
    LayoutChildren(cr.right - cr.left, cr.bottom - cr.top);
    if (m_hwndRt) {
        m_hwndRt->Resize(D2D1::SizeU(
            static_cast<UINT32>((std::max)(1L, cr.right - cr.left)),
            static_cast<UINT32>((std::max)(1L, cr.bottom - cr.top))));
    }
}

void ToolWindow::Repaint() {
    if (m_hwnd) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void ToolWindow::RecreateGdiFonts() {
    if (m_uiFont) {
        DeleteObject(m_uiFont);
        m_uiFont = nullptr;
    }
    if (m_headingFont) {
        DeleteObject(m_headingFont);
        m_headingFont = nullptr;
    }
    if (m_monoUiFont) {
        DeleteObject(m_monoUiFont);
        m_monoUiFont = nullptr;
    }
    m_uiFont = CreateFontW(
        -Dpi::Scale(14, m_dpi), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    m_headingFont = CreateFontW(
        -Dpi::Scale(20, m_dpi), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    m_monoUiFont = CreateFontW(
        -Dpi::Scale(13, m_dpi), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");

    if (m_aboutEdit && m_monoUiFont) {
        SendMessageW(m_aboutEdit, WM_SETFONT, std::bit_cast<WPARAM>(m_monoUiFont), TRUE);
    }
    if (m_settingsThemeCombo && m_uiFont) {
        SendMessageW(m_settingsThemeCombo, WM_SETFONT, std::bit_cast<WPARAM>(m_uiFont), TRUE);
    }
    if (m_settingsDensityCombo && m_uiFont) {
        SendMessageW(m_settingsDensityCombo, WM_SETFONT, std::bit_cast<WPARAM>(m_uiFont), TRUE);
    }
    for (HWND edit : m_settingsOptionEdits) {
        if (edit && m_uiFont) {
            SendMessageW(edit, WM_SETFONT, std::bit_cast<WPARAM>(m_uiFont), TRUE);
        }
    }
}

void ToolWindow::UpdateDpi(int dpi) {
    m_dpi = (std::max)(96, dpi);
    m_formatDpi = 0;
    RecreateGdiFonts();
    m_sidebar.UpdateDpi(m_dpi);
    m_statusBar.UpdateDpi(m_dpi);
    m_activityList.UpdateDpi(m_dpi);
    m_activityEmpty.UpdateDpi(m_dpi);
    if (m_hwnd) {
        RECT cr{};
        GetClientRect(m_hwnd, &cr);
        LayoutChildren(cr.right - cr.left, cr.bottom - cr.top);
    }
    Repaint();
}

// ── Built-In Activity, Settings, and About Pages ────────────────

void ToolWindow::BuildBuiltInPages() {
    // Activity: virtualized ListView + ContentView empty state
    m_activityList.Create(m_hwnd, m_hInst, kActivityListCtrlId);
    m_activityList.UpdateDpi(m_dpi);
    m_activityList.SetViewMode(ViewMode::Details);
    m_activityList.AddColumn(L"Time",   130.0f, false, DWRITE_TEXT_ALIGNMENT_LEADING);
    m_activityList.AddColumn(L"Action", 180.0f, false, DWRITE_TEXT_ALIGNMENT_LEADING);
    m_activityList.AddColumn(L"Detail", 320.0f, false, DWRITE_TEXT_ALIGNMENT_LEADING);
    m_activityList.SetItemProvider([this](int idx) -> const ListItem& {
        m_activityRowScratch.cells.clear();
        if (idx >= 0 && idx < static_cast<int>(m_activity.size())) {
            const auto& e = m_activity[m_activity.size() - 1u - static_cast<size_t>(idx)];
            m_activityRowScratch.cells = {e.timestamp, e.action, e.detail};
        }
        return m_activityRowScratch;
    });
    m_activityEmpty.Create(m_hwnd, m_hInst, kActivityEmptyCtrlId);
    m_activityEmpty.UpdateDpi(m_dpi);
    m_activityEmpty.ShowEmpty(L"No activity yet", L"Actions performed by this tool appear here newest first.");
    m_sections[static_cast<size_t>(m_activityIndex)].contentHwnd = m_activityList.Handle();

    // Settings panel
    static const bool settingsClassOk = [](HINSTANCE inst) {
        WNDCLASSEXW wc{};
        wc.cbSize        = sizeof(wc);
        wc.style         = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc   = SettingsPanelProc;
        wc.hInstance     = inst;
        wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"ResoluteToolSettingsPanel";
        if (RegisterClassExW(&wc) != 0) return true;
        return GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    }(m_hInst);
    if (settingsClassOk) {
        m_settingsPanel = CreateWindowExW(
            0, L"ResoluteToolSettingsPanel", L"Settings",
            WS_CHILD | WS_CLIPCHILDREN | WS_VSCROLL,
            0, 0, 200, 200, m_hwnd, nullptr, m_hInst, this);
        if (m_settingsPanel) {
            m_settingsThemeCombo = CreateWindowExW(
                0, L"COMBOBOX", L"",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                0, 0, 160, 140, m_settingsPanel, nullptr, m_hInst, nullptr);
            if (m_settingsThemeCombo) {
                SetWindowLongPtrW(m_settingsThemeCombo, GWLP_ID, static_cast<LONG_PTR>(kSettingsThemeCtrlId));
                SendMessageW(m_settingsThemeCombo, CB_ADDSTRING, 0,
                             std::bit_cast<LPARAM>(static_cast<const wchar_t*>(L"Dark")));
                SendMessageW(m_settingsThemeCombo, CB_ADDSTRING, 0,
                             std::bit_cast<LPARAM>(static_cast<const wchar_t*>(L"Light")));
                SendMessageW(m_settingsThemeCombo, CB_ADDSTRING, 0,
                             std::bit_cast<LPARAM>(static_cast<const wchar_t*>(L"System")));
                if (m_uiFont) {
                    SendMessageW(m_settingsThemeCombo, WM_SETFONT, std::bit_cast<WPARAM>(m_uiFont), FALSE);
                }
            }
            m_settingsDensityCombo = CreateWindowExW(
                0, L"COMBOBOX", L"",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                0, 0, 160, 140, m_settingsPanel, nullptr, m_hInst, nullptr);
            if (m_settingsDensityCombo) {
                SetWindowLongPtrW(m_settingsDensityCombo, GWLP_ID, static_cast<LONG_PTR>(kSettingsDensityCtrlId));
                SendMessageW(m_settingsDensityCombo, CB_ADDSTRING, 0,
                             std::bit_cast<LPARAM>(static_cast<const wchar_t*>(L"Compact")));
                SendMessageW(m_settingsDensityCombo, CB_ADDSTRING, 0,
                             std::bit_cast<LPARAM>(static_cast<const wchar_t*>(L"Normal")));
                SendMessageW(m_settingsDensityCombo, CB_ADDSTRING, 0,
                             std::bit_cast<LPARAM>(static_cast<const wchar_t*>(L"Comfortable")));
                if (m_uiFont) {
                    SendMessageW(m_settingsDensityCombo, WM_SETFONT, std::bit_cast<WPARAM>(m_uiFont), FALSE);
                }
            }
            m_settingsOptionEdits.clear();
            m_settingsOptionEdits.reserve(m_config.toolOptions.size());
            for (size_t i = 0; i < m_config.toolOptions.size(); ++i) {
                HWND edit = CreateWindowExW(
                    WS_EX_CLIENTEDGE, L"EDIT", m_config.toolOptions[i].value.c_str(),
                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_LEFT | ES_AUTOHSCROLL,
                    0, 0, 180, 28, m_settingsPanel, nullptr, m_hInst, nullptr);
                if (edit) {
                    SetWindowLongPtrW(edit, GWLP_ID,
                                      static_cast<LONG_PTR>(kSettingsOptCtrlBase) + static_cast<LONG_PTR>(i));
                    if (m_uiFont) {
                        SendMessageW(edit, WM_SETFONT, std::bit_cast<WPARAM>(m_uiFont), FALSE);
                    }
                }
                m_settingsOptionEdits.push_back(edit);
            }
        }
        m_sections[static_cast<size_t>(m_settingsIndex)].contentHwnd = m_settingsPanel;
    }

    // About panel (hosts a read-only selectable EDIT control for copyable machine build info)
    static const bool aboutClassOk = [](HINSTANCE inst) {
        WNDCLASSEXW wc{};
        wc.cbSize        = sizeof(wc);
        wc.style         = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc   = AboutPanelProc;
        wc.hInstance     = inst;
        wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"ResoluteToolAboutPanel";
        if (RegisterClassExW(&wc) != 0) return true;
        return GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    }(m_hInst);
    if (aboutClassOk) {
        m_aboutPanel = CreateWindowExW(
            0, L"ResoluteToolAboutPanel", L"About",
            WS_CHILD | WS_CLIPCHILDREN,
            0, 0, 200, 200, m_hwnd, nullptr, m_hInst, this);
        if (m_aboutPanel) {
            const std::wstring info = AboutBuildInfo();
            m_aboutEdit = CreateWindowExW(
                0, L"EDIT", info.c_str(),
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_LEFT | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                16, 80, 400, 100, m_aboutPanel, nullptr, m_hInst, nullptr);
            if (m_aboutEdit) {
                SetWindowLongPtrW(m_aboutEdit, GWLP_ID, static_cast<LONG_PTR>(kAboutEditCtrlId));
                if (m_monoUiFont) {
                    SendMessageW(m_aboutEdit, WM_SETFONT, std::bit_cast<WPARAM>(m_monoUiFont), FALSE);
                }
            }
        }
        m_sections[static_cast<size_t>(m_aboutIndex)].contentHwnd = m_aboutPanel;
    }

    SyncActivityView();
}

void ToolWindow::SyncActivityView() {
    m_activityList.SetItemCount(static_cast<int>(m_activity.size()));
    const bool isActivityActive = (m_activeSection == m_activityIndex);
    if (m_activity.empty()) {
        m_activityEmpty.ShowEmpty(L"No activity yet", L"Actions performed by this tool appear here newest first.");
        if (m_activityEmpty.Handle()) {
            ShowWindow(m_activityEmpty.Handle(), isActivityActive ? SW_SHOW : SW_HIDE);
            EnableWindow(m_activityEmpty.Handle(), isActivityActive ? TRUE : FALSE);
        }
        if (m_activityList.Handle()) {
            ShowWindow(m_activityList.Handle(), SW_HIDE);
            EnableWindow(m_activityList.Handle(), FALSE);
        }
        m_sections[static_cast<size_t>(m_activityIndex)].spec.statusText = L"No activity yet";
    } else {
        m_activityEmpty.HideEmpty();
        if (m_activityEmpty.Handle()) {
            ShowWindow(m_activityEmpty.Handle(), SW_HIDE);
            EnableWindow(m_activityEmpty.Handle(), FALSE);
        }
        if (m_activityList.Handle()) {
            ShowWindow(m_activityList.Handle(), isActivityActive ? SW_SHOW : SW_HIDE);
            EnableWindow(m_activityList.Handle(), isActivityActive ? TRUE : FALSE);
        }
        const std::wstring countStr = std::to_wstring(m_activity.size()) +
            (m_activity.size() == 1 ? L" activity entry" : L" activity entries");
        m_sections[static_cast<size_t>(m_activityIndex)].spec.statusText = countStr;
    }
    if (isActivityActive) {
        SetStatusText(m_sections[static_cast<size_t>(m_activityIndex)].spec.statusText);
    }
}

void ToolWindow::RecordActivity(const std::wstring& timestamp,
                                const std::wstring& action,
                                const std::wstring& detail) {
    // Store O(1) at back and expose newest-first (DESIGN.md section 16).
    m_activity.push_back(ToolActivityEntry{timestamp, action, detail});
    SyncActivityView();
}

const ToolActivityEntry* ToolWindow::ActivityAt(int index) const {
    if (index < 0 || index >= static_cast<int>(m_activity.size())) return nullptr;
    return &m_activity[m_activity.size() - 1u - static_cast<size_t>(index)];
}

void ToolWindow::ClearActivity() {
    m_activity.clear();
    SyncActivityView();
}

// ── Settings & Density ──────────────────────────────────────────

void ToolWindow::LoadPersistedSettings() {
    if (!m_config.loadSetting) return;
    if (auto themeStr = m_config.loadSetting(kSettingThemeKey)) {
        ApplyThemeMode(StringToThemeMode(*themeStr));
    }
    if (auto densStr = m_config.loadSetting(kSettingDensityKey)) {
        m_density = StringToDensity(*densStr);
    }
    for (auto& opt : m_config.toolOptions) {
        if (auto saved = m_config.loadSetting(opt.key)) {
            opt.value = *saved;
        }
    }
}

void ToolWindow::PersistSetting(const std::wstring& key, const std::wstring& value) {
    if (m_config.saveSetting) {
        m_config.saveSetting(key, value);
    }
}

void ToolWindow::SyncSettingsControls() {
    m_syncingSettingsUi = true;
    if (m_settingsThemeCombo) {
        int sel = 0;
        if (Theme::GetMode() == Theme::Mode::Light) sel = 1;
        else if (Theme::GetMode() == Theme::Mode::System) sel = 2;
        SendMessageW(m_settingsThemeCombo, CB_SETCURSEL, static_cast<WPARAM>(sel), 0);
    }
    if (m_settingsDensityCombo) {
        int sel = 1;
        if (m_density == ToolDensity::Compact) sel = 0;
        else if (m_density == ToolDensity::Comfortable) sel = 2;
        SendMessageW(m_settingsDensityCombo, CB_SETCURSEL, static_cast<WPARAM>(sel), 0);
    }
    for (size_t i = 0; i < m_settingsOptionEdits.size() && i < m_config.toolOptions.size(); ++i) {
        HWND edit = m_settingsOptionEdits[i];
        if (!edit) continue;
        if (m_config.toolOptions[i].value != ReadWindowTextFull(edit)) {
            SetWindowTextW(edit, m_config.toolOptions[i].value.c_str());
        }
    }
    m_syncingSettingsUi = false;
}

void ToolWindow::LayoutSettingsControls() {
    if (!m_settingsPanel) return;
    RECT rc{};
    GetClientRect(m_settingsPanel, &rc);
    const SettingsLayoutMetrics m = ComputeSettingsMetrics(rc, m_dpi);
    const int rowCount = 2 + static_cast<int>(m_settingsOptionEdits.size());
    const int contentH = m.pad * 2 + rowCount * m.rowH;
    const int pageH    = (std::max)(1, static_cast<int>(rc.bottom - rc.top));
    const int maxScroll = (std::max)(0, contentH - pageH);
    m_settingsScrollY = (std::clamp)(m_settingsScrollY, 0, maxScroll);

    SCROLLINFO si{};
    si.cbSize = sizeof(si);
    si.fMask  = SIF_RANGE | SIF_PAGE | SIF_POS;
    si.nMin   = 0;
    si.nMax   = (std::max)(0, contentH - 1);
    si.nPage  = static_cast<UINT>(pageH);
    si.nPos   = m_settingsScrollY;
    SetScrollInfo(m_settingsPanel, SB_VERT, &si, TRUE);

    int y = m.pad - m_settingsScrollY;
    if (m_settingsThemeCombo) {
        MoveWindow(m_settingsThemeCombo, m.ctrlX, y, m.ctrlW, m.dropH, TRUE);
    }
    y += m.rowH;
    if (m_settingsDensityCombo) {
        MoveWindow(m_settingsDensityCombo, m.ctrlX, y, m.ctrlW, m.dropH, TRUE);
    }
    y += m.rowH;
    for (HWND edit : m_settingsOptionEdits) {
        if (edit) {
            MoveWindow(edit, m.ctrlX, y, m.ctrlW, m.ctrlH, TRUE);
        }
        y += m.rowH;
    }
}

void ToolWindow::ScrollSettingsTo(int scrollY) {
    m_settingsScrollY = scrollY;
    LayoutSettingsControls();
    if (m_settingsPanel) {
        InvalidateRect(m_settingsPanel, nullptr, FALSE);
    }
}

void ToolWindow::SetDensity(ToolDensity density) {
    m_density = density;
    PersistSetting(kSettingDensityKey, DensityToString(density));
    SyncSettingsControls();
    if (m_hwnd) {
        RECT cr{};
        GetClientRect(m_hwnd, &cr);
        LayoutChildren(cr.right - cr.left, cr.bottom - cr.top);
    }
    if (m_settingsPanel) InvalidateRect(m_settingsPanel, nullptr, FALSE);
    Repaint();
}

bool ToolWindow::SetToolOptionValue(const std::wstring& key, const std::wstring& value) {
    for (auto& opt : m_config.toolOptions) {
        if (opt.key == key) {
            opt.value = value;
            PersistSetting(key, value);
            if (!m_syncingSettingsUi) {
                SyncSettingsControls();
            }
            if (opt.onChange) opt.onChange(value);
            if (m_settingsPanel) InvalidateRect(m_settingsPanel, nullptr, FALSE);
            return true;
        }
    }
    return false;
}

std::wstring ToolWindow::ToolOptionValue(const std::wstring& key) const {
    for (const auto& opt : m_config.toolOptions) {
        if (opt.key == key) return opt.value;
    }
    return {};
}

void ToolWindow::ApplyThemeMode(Theme::Mode mode) {
    while (Theme::GetMode() != mode) {
        Theme::Toggle();
    }
    PersistSetting(kSettingThemeKey, ThemeModeToString(mode));
    if (!m_syncingSettingsUi) {
        SyncSettingsControls();
    }
    if (m_hwnd && m_isTopLevel) {
        Theme::ApplyToWindow(m_hwnd);
    }
    m_sidebar.Repaint();
    m_statusBar.Repaint();
    m_activityList.Repaint();
    m_activityEmpty.Repaint();
    if (m_settingsPanel) InvalidateRect(m_settingsPanel, nullptr, FALSE);
    if (m_aboutPanel) InvalidateRect(m_aboutPanel, nullptr, FALSE);
    Repaint();
}

std::wstring ToolWindow::AboutBuildInfo() const {
    const std::wstring name = m_config.title.empty() ? L"Resolute Tool" : m_config.title;
    std::wstring info = name + L" " + m_config.version + L"\r\n";
    if (!m_config.description.empty()) {
        info += m_config.description + L"\r\n";
    }
    info += L"Resolute-SDK shared Direct2D tool window host";
    return info;
}

// ── Section Navigation ──────────────────────────────────────────

int ToolWindow::SectionCount() const {
    return static_cast<int>(m_sections.size());
}

std::wstring ToolWindow::SectionName(int index) const {
    if (index < 0 || index >= static_cast<int>(m_sections.size())) return {};
    return m_sections[static_cast<size_t>(index)].spec.name;
}

std::wstring ToolWindow::ActiveSectionName() const {
    return SectionName(m_activeSection);
}

std::wstring ToolWindow::ActiveSectionId() const {
    if (m_activeSection < 0 || m_activeSection >= static_cast<int>(m_sections.size())) return {};
    return m_sections[static_cast<size_t>(m_activeSection)].spec.id;
}

bool ToolWindow::SelectSection(int index) {
    if (index < 0 || index >= static_cast<int>(m_sections.size())) return false;
    ActivateSectionInternal(index, true);
    return true;
}

bool ToolWindow::SelectSectionById(const std::wstring& id) {
    for (int i = 0; i < static_cast<int>(m_sections.size()); ++i) {
        if (m_sections[static_cast<size_t>(i)].spec.id == id) {
            ActivateSectionInternal(i, true);
            return true;
        }
    }
    return false;
}

void ToolWindow::ActivateSectionInternal(int index, bool syncSidebar) {
    if (index < 0 || index >= static_cast<int>(m_sections.size())) return;
    m_activeSection    = index;
    m_hoveredHeaderBtn = -1;
    m_pressedHeaderBtn = -1;
    m_focusedHeaderBtn = -1;
    m_headerKbFocus    = false;
    m_headerTooltip.clear();

    if (syncSidebar) {
        m_sidebar.Select(index, false);
    }

    // Input isolation: show & enable ONLY the active section's content HWND; hide & disable all others.
    for (int i = 0; i < static_cast<int>(m_sections.size()); ++i) {
        HWND h = m_sections[static_cast<size_t>(i)].contentHwnd;
        if (!h) continue;
        const bool active = (i == index);
        if (i == m_activityIndex) {
            continue;  // handled by SyncActivityView
        }
        ShowWindow(h, active ? SW_SHOW : SW_HIDE);
        EnableWindow(h, active ? TRUE : FALSE);
    }
    SyncActivityView();

    const auto& activeSec = m_sections[static_cast<size_t>(index)];
    SetStatusText(activeSec.spec.statusText);
    if (activeSec.spec.onActivate) {
        activeSec.spec.onActivate();
    }

    if (m_hwnd) {
        RECT cr{};
        GetClientRect(m_hwnd, &cr);
        LayoutChildren(cr.right - cr.left, cr.bottom - cr.top);
    }
    Repaint();
}

void ToolWindow::SetSectionStatusText(int index, const std::wstring& text) {
    if (index < 0 || index >= static_cast<int>(m_sections.size())) return;
    m_sections[static_cast<size_t>(index)].spec.statusText = text;
    if (index == m_activeSection) {
        SetStatusText(text);
    }
}

void ToolWindow::SetSectionActions(int index, const std::vector<ToolAction>& actions) {
    if (index < 0 || index >= static_cast<int>(m_sections.size())) return;
    m_sections[static_cast<size_t>(index)].spec.actions = actions;
    if (index == m_activeSection) {
        ComputeHeaderButtons();
        Repaint();
    }
}

// ── Header Actions & Ctrl+K Commands ────────────────────────────

std::vector<ToolAction> ToolWindow::ActiveCommands() const {
    if (m_activeSection < 0 || m_activeSection >= static_cast<int>(m_sections.size())) {
        return {};
    }
    return m_sections[static_cast<size_t>(m_activeSection)].spec.actions;
}

bool ToolWindow::InvokeAction(int actionId) {
    if (m_activeSection < 0 || m_activeSection >= static_cast<int>(m_sections.size())) {
        return false;
    }
    const auto& acts = m_sections[static_cast<size_t>(m_activeSection)].spec.actions;
    for (const auto& a : acts) {
        if (a.id == actionId) {
            if (!a.enabled) {
                if (!a.disabledReason.empty()) {
                    ShowNotification(a.disabledReason);
                }
                return false;
            }
            if (a.onInvoke) {
                a.onInvoke();
                return true;
            }
            return false;
        }
    }
    return false;
}

bool ToolWindow::InvokePrimaryAction() {
    if (m_activeSection < 0 || m_activeSection >= static_cast<int>(m_sections.size())) {
        return false;
    }
    const auto& acts = m_sections[static_cast<size_t>(m_activeSection)].spec.actions;
    for (const auto& a : acts) {
        if (a.isPrimary) {
            return InvokeAction(a.id);
        }
    }
    return false;
}

std::wstring ToolWindow::ActiveHeaderTooltip() const {
    return m_headerTooltip;
}

// ── Status Bar & Non-Blocking Progress ──────────────────────────

void ToolWindow::SetStatusText(const std::wstring& text) {
    m_statusText = text;
    m_statusBar.SetLeftText(text.c_str());
}

void ToolWindow::StartProgress() { m_statusBar.StartProgress(); }
void ToolWindow::SetProgress(float value) { m_statusBar.SetProgress(value); }
void ToolWindow::HideProgress() { m_statusBar.HideProgress(); }
void ToolWindow::ShowNotification(const std::wstring& text, COLORREF color, float durationSec) {
    m_statusBar.ShowNotification(text.c_str(), color, durationSec);
}

// ── Placement Persistence ───────────────────────────────────────

RECT ToolWindow::ClampRectToVisibleMonitor(const RECT& desired, int minW, int minH) {
    RECT rc = desired;
    int w = (std::max)(minW, static_cast<int>(rc.right - rc.left));
    int h = (std::max)(minH, static_cast<int>(rc.bottom - rc.top));

    HMONITOR mon = MonitorFromRect(&rc, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoW(mon, &mi)) {
        const RECT& work = mi.rcWork;
        const int workW = work.right - work.left;
        const int workH = work.bottom - work.top;
        w = (std::min)(w, workW);
        h = (std::min)(h, workH);
        if (rc.left < work.left) rc.left = work.left;
        if (rc.top < work.top)   rc.top  = work.top;
        if (rc.left + w > work.right)  rc.left = work.right - w;
        if (rc.top + h > work.bottom)  rc.top  = work.bottom - h;
        rc.right  = rc.left + w;
        rc.bottom = rc.top + h;
    } else {
        rc.right  = rc.left + w;
        rc.bottom = rc.top + h;
    }
    return rc;
}

void ToolWindow::SavePlacement() const {
    if (!m_hwnd || !m_config.savePlacement) return;
    RECT rc{};
    if (GetWindowRect(m_hwnd, &rc)) {
        m_config.savePlacement(rc);
    }
}

bool ToolWindow::RestorePlacement() {
    if (!m_hwnd || !m_config.loadPlacement) return false;
    auto saved = m_config.loadPlacement();
    if (!saved.has_value()) return false;
    const int minW = Dpi::Scale(BASE_MIN_WIDTH, m_dpi);
    const int minH = Dpi::Scale(BASE_MIN_HEIGHT, m_dpi);
    const RECT clamped = ClampRectToVisibleMonitor(*saved, minW, minH);
    MoveWindow(m_hwnd, clamped.left, clamped.top,
               clamped.right - clamped.left, clamped.bottom - clamped.top, FALSE);
    return true;
}

HWND ToolWindow::ActiveContentHandle() const {
    if (m_activeSection < 0 || m_activeSection >= static_cast<int>(m_sections.size())) {
        return nullptr;
    }
    if (m_activeSection == m_activityIndex) {
        return m_activity.empty() ? m_activityEmpty.Handle() : m_activityList.Handle();
    }
    return m_sections[static_cast<size_t>(m_activeSection)].contentHwnd;
}

std::wstring ToolWindow::UiaName() const {
    const std::wstring base = m_config.title.empty() ? L"Resolute Tool" : m_config.title;
    const std::wstring sec  = ActiveSectionName();
    return sec.empty() ? base : (base + L" - " + sec);
}

std::wstring ToolWindow::UiaValue() const {
    return ActiveSectionName() + L": " + m_statusText;
}

const std::wstring& ToolWindow::DisabledReasonForAction(int actionId) const {
    static const std::wstring kEmpty;
    if (m_activeSection < 0 || m_activeSection >= static_cast<int>(m_sections.size())) {
        return kEmpty;
    }
    const auto& acts = m_sections[static_cast<size_t>(m_activeSection)].spec.actions;
    for (const auto& a : acts) {
        if (a.id == actionId) return a.disabledReason;
    }
    return kEmpty;
}

int ToolWindow::FindHeaderButtonIndex(int sectionIndex, int actionId, bool isOverflow) const {
    if (sectionIndex != m_activeSection) return -1;
    for (int i = 0; i < static_cast<int>(m_headerButtons.size()); ++i) {
        const auto& b = m_headerButtons[static_cast<size_t>(i)];
        if (b.isOverflow == isOverflow && (isOverflow || b.actionId == actionId)) {
            return i;
        }
    }
    return -1;
}

int ToolWindow::HeaderButtonActionId(int index) const {
    if (index < 0 || index >= static_cast<int>(m_headerButtons.size())) return 0;
    return m_headerButtons[static_cast<size_t>(index)].actionId;
}

bool ToolWindow::HeaderButtonIsOverflow(int index) const {
    if (index < 0 || index >= static_cast<int>(m_headerButtons.size())) return false;
    return m_headerButtons[static_cast<size_t>(index)].isOverflow;
}

RECT ToolWindow::HeaderButtonScreenRect(int index) const {
    RECT out{};
    if (!m_hwnd || index < 0 || index >= static_cast<int>(m_headerButtons.size())) return out;
    const auto& b = m_headerButtons[static_cast<size_t>(index)].bounds;
    POINT tl{static_cast<LONG>(std::floor(b.left)), static_cast<LONG>(std::floor(b.top))};
    POINT br{static_cast<LONG>(std::ceil(b.right)), static_cast<LONG>(std::ceil(b.bottom))};
    ClientToScreen(m_hwnd, &tl);
    ClientToScreen(m_hwnd, &br);
    out.left   = tl.x;
    out.top    = tl.y;
    out.right  = br.x;
    out.bottom = br.y;
    return out;
}

std::wstring ToolWindow::HeaderButtonAccessibleName(int index) const {
    if (index < 0 || index >= static_cast<int>(m_headerButtons.size())) return {};
    const auto& b = m_headerButtons[static_cast<size_t>(index)];
    return b.isOverflow ? L"More actions" : b.label;
}

std::wstring ToolWindow::HeaderButtonHelpText(int index) const {
    if (index < 0 || index >= static_cast<int>(m_headerButtons.size())) return {};
    const auto& b = m_headerButtons[static_cast<size_t>(index)];
    if (b.isOverflow || b.enabled) return {};
    return DisabledReasonForAction(b.actionId);
}

bool ToolWindow::HeaderButtonIsEnabled(int index) const {
    if (index < 0 || index >= static_cast<int>(m_headerButtons.size())) return false;
    return m_headerButtons[static_cast<size_t>(index)].enabled;
}

bool ToolWindow::InvokeHeaderButton(int index) {
    if (index < 0 || index >= static_cast<int>(m_headerButtons.size())) return false;
    const auto& b = m_headerButtons[static_cast<size_t>(index)];
    if (b.isOverflow) {
        OpenOverflowMenu();
        return true;
    }
    return InvokeAction(b.actionId);
}

bool ToolWindow::FocusHeaderButton(int index) {
    if (index < 0 || index >= static_cast<int>(m_headerButtons.size())) return false;
    m_headerKbFocus    = true;
    m_focusedHeaderBtn = index;
    if (m_hwnd && IsWindowVisible(m_hwnd) && IsWindowEnabled(m_hwnd)) {
        ::SetFocus(m_hwnd);
    }
    Repaint();
    return true;
}

// ── Layout ──────────────────────────────────────────────────────

int ToolWindow::ScaledCaptionHeight() const {
    return Dpi::Scale(BASE_CAPTION_HEIGHT, m_dpi);
}

int ToolWindow::ScaledHeaderHeight() const {
    int base = BASE_HEADER_HEIGHT;
    if (m_density == ToolDensity::Compact)     base = 40;
    if (m_density == ToolDensity::Comfortable) base = 56;
    return Dpi::Scale(base, m_dpi);
}

void ToolWindow::LayoutChildren(int clientW, int clientH) {
    if (clientW <= 0 || clientH <= 0) return;

    const int collapseThresholdPx = Dpi::Scale(BASE_COLLAPSE_WIDTH, m_dpi);
    const bool shouldCollapse = (clientW < collapseThresholdPx);
    if (m_sidebar.IsCollapsed() != shouldCollapse) {
        m_sidebar.SetCollapsed(shouldCollapse);
    }

    const int capH    = ScaledCaptionHeight();
    const int statusH = m_statusBar.ScaledHeight();
    const int hdrH    = ScaledHeaderHeight();
    const int sideW   = m_sidebar.ScaledWidth();
    const int bodyH   = (std::max)(1, clientH - capH - statusH);
    const int contentW = (std::max)(1, clientW - sideW);
    const int contentH = (std::max)(1, bodyH - hdrH);

    m_captionRect = D2D1::RectF(0.0f, 0.0f, static_cast<float>(clientW), static_cast<float>(capH));
    m_headerRect  = D2D1::RectF(static_cast<float>(sideW), static_cast<float>(capH),
                                static_cast<float>(clientW), static_cast<float>(capH + hdrH));
    m_contentRect = D2D1::RectF(static_cast<float>(sideW), static_cast<float>(capH + hdrH),
                                static_cast<float>(clientW), static_cast<float>(clientH - statusH));
    m_statusRect  = D2D1::RectF(0.0f, static_cast<float>(clientH - statusH),
                                static_cast<float>(clientW), static_cast<float>(clientH));

    // Caption system buttons (min, max, close) right-aligned, >= 32 DIP hit target
    const float sysBtnW = Dpi::ScaleF(40.0f, m_dpi);
    const float sysBtnH = static_cast<float>(capH);
    for (int i = 0; i < 3; ++i) {
        const float left = static_cast<float>(clientW) - sysBtnW * static_cast<float>(3 - i);
        m_captionButtons[i] = D2D1::RectF(left, 0.0f, left + sysBtnW, sysBtnH);
    }

    m_sidebar.Resize(0, capH, sideW, bodyH);
    m_statusBar.Resize(0, clientH - statusH, clientW, statusH);

    // Position active content child HWND
    if (m_activeSection >= 0 && m_activeSection < static_cast<int>(m_sections.size())) {
        if (m_activeSection == m_activityIndex) {
            m_activityList.Resize(sideW, capH + hdrH, contentW, contentH);
            m_activityEmpty.Resize(sideW, capH + hdrH, contentW, contentH);
        } else {
            auto& hs = m_sections[static_cast<size_t>(m_activeSection)];
            if (hs.contentHwnd) {
                MoveWindow(hs.contentHwnd, sideW, capH + hdrH, contentW, contentH, TRUE);
                if (hs.spec.layoutContent) {
                    hs.spec.layoutContent(hs.contentHwnd, contentW, contentH, m_dpi);
                }
            }
            if (m_activeSection == m_settingsIndex) {
                LayoutSettingsControls();
            }
            if (m_activeSection == m_aboutIndex && m_aboutEdit) {
                const int pad = Dpi::Scale(16, m_dpi);
                const int top = Dpi::Scale(72, m_dpi);
                MoveWindow(m_aboutEdit, pad, top,
                           (std::max)(80, contentW - pad * 2),
                           (std::max)(60, contentH - top - pad), TRUE);
            }
        }
    }

    ComputeHeaderButtons();
}

void ToolWindow::ComputeHeaderButtons() {
    m_headerButtons.clear();
    m_overflowActions.clear();
    if (m_activeSection < 0 || m_activeSection >= static_cast<int>(m_sections.size())) {
        return;
    }

    const auto& rawActions = m_sections[static_cast<size_t>(m_activeSection)].spec.actions;
    if (rawActions.empty()) {
        return;
    }

    // Order actions per DESIGN.md section 16: secondary actions first, primary action LAST (rightmost).
    std::vector<ToolAction> ordered;
    ordered.reserve(rawActions.size());
    for (const auto& a : rawActions) {
        if (!a.isPrimary) ordered.push_back(a);
    }
    for (const auto& a : rawActions) {
        if (a.isPrimary) ordered.push_back(a);
    }

    const float padX   = Dpi::ScaleF(16.0f, m_dpi);
    const float btnGap = Dpi::ScaleF(8.0f, m_dpi);
    const float btnH   = (std::max)(Dpi::ScaleF(static_cast<float>(BASE_MIN_HIT_TARGET), m_dpi),
                                    Dpi::ScaleF(32.0f, m_dpi));
    const float btnY   = m_headerRect.top + ((m_headerRect.bottom - m_headerRect.top) - btnH) * 0.5f;
    const float hdrW   = m_headerRect.right - m_headerRect.left;
    const float minTitleSpace = Dpi::ScaleF(120.0f, m_dpi);
    const float maxActionsW   = (std::max)(Dpi::ScaleF(48.0f, m_dpi), hdrW - padX * 2.0f - minTitleSpace);

    auto measureBtnW = [&](const std::wstring& lbl) -> float {
        float textW = static_cast<float>(lbl.size()) * Dpi::ScaleF(7.2f, m_dpi);
        if (m_bodyFmt && RenderContext::DWrite()) {
            ComPtr<IDWriteTextLayout> layout;
            if (SUCCEEDED(RenderContext::DWrite()->CreateTextLayout(
                    lbl.c_str(), static_cast<UINT32>(lbl.size()),
                    m_bodyFmt.Get(), 400.0f, btnH, &layout))) {
                DWRITE_TEXT_METRICS tm{};
                if (SUCCEEDED(layout->GetMetrics(&tm))) {
                    textW = std::ceil(tm.widthIncludingTrailingWhitespace);
                }
            }
        }
        return (std::max)(Dpi::ScaleF(static_cast<float>(BASE_MIN_HIT_TARGET), m_dpi),
                          textW + Dpi::ScaleF(24.0f, m_dpi));
    };

    std::vector<float> widths(ordered.size(), 0.0f);
    float totalW = 0.0f;
    for (size_t i = 0; i < ordered.size(); ++i) {
        widths[i] = measureBtnW(ordered[i].label);
        totalW += widths[i];
        if (i > 0) totalW += btnGap;
    }

    // Place primary (rightmost) first; overflow secondary actions into "..." menu if header is narrow.
    const float overflowBtnW = Dpi::ScaleF(36.0f, m_dpi);
    const float minBtnW      = Dpi::ScaleF(static_cast<float>(BASE_MIN_HIT_TARGET), m_dpi);
    std::vector<size_t> visibleIndices;
    std::vector<float>  clampedWidths = widths;
    if (totalW <= maxActionsW) {
        for (size_t i = 0; i < ordered.size(); ++i) visibleIndices.push_back(i);
    } else {
        float usedW = overflowBtnW + btnGap;
        const float maxSinglePrimaryW = (std::max)(minBtnW, maxActionsW - (ordered.size() > 1 ? (overflowBtnW + btnGap) : 0.0f));
        // Walk from rightmost (primary) leftward so the primary action stays visible and bounded
        for (int i = static_cast<int>(ordered.size()) - 1; i >= 0; --i) {
            const size_t ui = static_cast<size_t>(i);
            if (visibleIndices.empty()) {
                clampedWidths[ui] = (std::min)(widths[ui], maxSinglePrimaryW);
                usedW += clampedWidths[ui];
                visibleIndices.push_back(ui);
            } else {
                const float need = widths[ui] + btnGap;
                if (usedW + need <= maxActionsW) {
                    usedW += need;
                    visibleIndices.push_back(ui);
                } else {
                    m_overflowActions.push_back(ordered[ui]);
                }
            }
        }
        std::reverse(visibleIndices.begin(), visibleIndices.end());
        std::reverse(m_overflowActions.begin(), m_overflowActions.end());
    }

    // Lay out right-to-left: [ ... ] [ Secondary... ] [ Primary ], bounded inside the header
    const float minActionLeft = m_headerRect.left + padX;
    float rightEdge = m_headerRect.right - padX;
    std::vector<ToolHeaderButtonLayout> placed;
    for (int k = static_cast<int>(visibleIndices.size()) - 1; k >= 0; --k) {
        const size_t idx = visibleIndices[static_cast<size_t>(k)];
        const float reserveLeft = m_overflowActions.empty() ? minActionLeft : (minActionLeft + overflowBtnW + btnGap);
        const float availW = (std::max)(minBtnW, rightEdge - reserveLeft);
        const float w = (std::min)(clampedWidths[idx], availW);
        ToolHeaderButtonLayout b;
        b.actionId   = ordered[idx].id;
        b.label      = ordered[idx].label;
        b.bounds     = D2D1::RectF((std::max)(reserveLeft, rightEdge - w), btnY, rightEdge, btnY + btnH);
        b.isPrimary  = ordered[idx].isPrimary;
        b.isOverflow = false;
        b.enabled    = ordered[idx].enabled;
        b.visible    = true;
        b.truncated  = (b.bounds.right - b.bounds.left) + 0.5f < widths[idx];
        placed.push_back(std::move(b));
        rightEdge -= (w + btnGap);
    }
    if (!m_overflowActions.empty()) {
        const float ovLeft = (std::max)(minActionLeft, rightEdge - overflowBtnW);
        ToolHeaderButtonLayout ov;
        ov.actionId   = 0;
        ov.label      = L"...";
        ov.bounds     = D2D1::RectF(ovLeft, btnY, ovLeft + overflowBtnW, btnY + btnH);
        ov.isPrimary  = false;
        ov.isOverflow = true;
        ov.enabled    = true;
        ov.visible    = true;
        placed.push_back(std::move(ov));
    }
    std::reverse(placed.begin(), placed.end());
    m_headerButtons = std::move(placed);
}

void ToolWindow::OpenOverflowMenu() {
    if (m_overflowActions.empty() || !m_hwnd) return;
    // Own a snapshot across the modal menu message pump so live action updates
    // cannot invalidate menu strings or remap the chosen index.
    const int originSection = m_activeSection;
    const std::vector<ToolAction> snapshot = m_overflowActions;
    std::vector<DropdownChoice> choices;
    choices.reserve(snapshot.size());
    for (size_t i = 0; i < snapshot.size(); ++i) {
        choices.push_back(DropdownChoice{
            static_cast<WORD>(kOverflowCmdBase + static_cast<int>(i)),
            snapshot[i].label.c_str(),
            snapshot[i].iconName.empty() ? nullptr : snapshot[i].iconName.c_str()
        });
    }
    POINT pt{static_cast<LONG>(m_headerRect.right - Dpi::ScaleF(24.0f, m_dpi)),
             static_cast<LONG>(m_headerRect.bottom)};
    for (const auto& b : m_headerButtons) {
        if (b.isOverflow) {
            pt.x = static_cast<LONG>(b.bounds.left);
            pt.y = static_cast<LONG>(b.bounds.bottom + 2.0f);
            break;
        }
    }
    ClientToScreen(m_hwnd, &pt);
    const WORD chosen = PopupMenu::Show(m_hwnd, pt, choices.data(), static_cast<int>(choices.size()), m_dpi);
    if (chosen >= kOverflowCmdBase &&
        chosen < kOverflowCmdBase + static_cast<int>(snapshot.size()) &&
        m_activeSection == originSection) {
        const int chosenId = snapshot[static_cast<size_t>(chosen - kOverflowCmdBase)].id;
        InvokeAction(chosenId);
    }
}

void ToolWindow::CycleFocus(bool reverse) {
    const int nBtns = static_cast<int>(m_headerButtons.size());
    const bool canFocusHost = m_hwnd && IsWindowVisible(m_hwnd) && IsWindowEnabled(m_hwnd);
    if (!reverse) {
        if (!m_headerKbFocus && nBtns > 0) {
            m_headerKbFocus    = true;
            m_focusedHeaderBtn = 0;
            if (canFocusHost) {
                ::SetFocus(m_hwnd);
            }
            Repaint();
            return;
        }
        if (m_headerKbFocus && m_focusedHeaderBtn + 1 < nBtns) {
            ++m_focusedHeaderBtn;
            if (canFocusHost) {
                ::SetFocus(m_hwnd);
            }
            Repaint();
            return;
        }
        m_headerKbFocus    = false;
        m_focusedHeaderBtn = -1;
        Repaint();
        HWND content = ActiveContentHandle();
        if (content == m_settingsPanel && m_settingsThemeCombo &&
            IsWindowVisible(m_settingsThemeCombo) && IsWindowEnabled(m_settingsThemeCombo)) {
            content = m_settingsThemeCombo;
        }
        if (content && IsWindowVisible(content) && IsWindowEnabled(content) && canFocusHost) {
            ::SetFocus(content);
        }
    } else {
        if (!m_headerKbFocus && nBtns > 0) {
            // Reverse traversal from content enters the header at its last button.
            m_headerKbFocus    = true;
            m_focusedHeaderBtn = nBtns - 1;
            if (canFocusHost) {
                ::SetFocus(m_hwnd);
            }
            Repaint();
            return;
        }
        if (m_headerKbFocus && m_focusedHeaderBtn > 0) {
            --m_focusedHeaderBtn;
            if (canFocusHost) {
                ::SetFocus(m_hwnd);
            }
            Repaint();
            return;
        }
        m_headerKbFocus    = false;
        m_focusedHeaderBtn = -1;
        Repaint();
        if (m_sidebar.Handle() && canFocusHost) {
            ::SetFocus(m_sidebar.Handle());
        }
    }
}

// ── Rendering ───────────────────────────────────────────────────

void ToolWindow::CreateRenderTarget() {
    if (!m_hwnd) return;
    m_hwndRt = RenderContext::CreateHwndTarget(m_hwnd);
    m_rt     = m_hwndRt;
}

void ToolWindow::ReleaseDeviceResources() {
    m_solidBrush.Reset();
    m_brushTarget = nullptr;
    m_hwndRt.Reset();
    m_rt.Reset();
}

void ToolWindow::EnsureResources(ID2D1RenderTarget* rt) {
    if (m_brushTarget != rt || !m_solidBrush) {
        m_solidBrush.Reset();
        m_brushTarget = rt;
        if (rt) {
            const HRESULT hr = rt->CreateSolidColorBrush(ToD2DColor(Theme::Colors().text), &m_solidBrush);
            if (FAILED(hr)) {
                m_paintHr = hr;
                m_solidBrush.Reset();
            }
        }
    }
    if (m_formatDpi != m_dpi || !m_captionFmt || !m_bodyFmt || !m_titleFmt || !m_monoFmt) {
        m_captionFmt = Typography::Format(TypeStyle::Caption, FontWeight::Regular, m_dpi);
        m_bodyFmt    = Typography::Format(TypeStyle::Body, FontWeight::Regular, m_dpi);
        m_titleFmt   = Typography::Format(TypeStyle::Subtitle, FontWeight::SemiBold, m_dpi);
        m_monoFmt    = Typography::MonoFormat(TypeStyle::Caption, FontWeight::Regular, m_dpi);
        m_formatDpi  = m_dpi;
    }
}

void ToolWindow::PaintChrome(ID2D1RenderTarget* rt, const D2D1_SIZE_F& size) {
    const auto& c = Theme::Colors();
    const bool highContrast = Theme::IsHighContrast();
    const float btnR = Dpi::ScaleF(4.0f, m_dpi);

    rt->Clear(ToD2DColor(c.background));

    // ── Library-Drawn Caption Bar ───────────────────────────────
    m_solidBrush->SetColor(ToD2DColor(c.surface));
    rt->FillRectangle(m_captionRect, m_solidBrush.Get());

    const float capPad   = Dpi::ScaleF(12.0f, m_dpi);
    const float badgeSz  = Dpi::ScaleF(20.0f, m_dpi);
    const float badgeY   = (m_captionRect.bottom - badgeSz) * 0.5f;
    const D2D1_RECT_F badgeRc = D2D1::RectF(capPad, badgeY, capPad + badgeSz, badgeY + badgeSz);
    const D2D1_ROUNDED_RECT badgeRounded = D2D1::RoundedRect(badgeRc, btnR, btnR);
    m_solidBrush->SetColor(ToD2DColor(c.accent));
    rt->FillRoundedRectangle(badgeRounded, m_solidBrush.Get());
    const float iconPad = Dpi::ScaleF(3.0f, m_dpi);
    const D2D1_RECT_F capIconRc = D2D1::RectF(
        badgeRc.left + iconPad, badgeRc.top + iconPad,
        badgeRc.right - iconPad, badgeRc.bottom - iconPad);
    const COLORREF badgeFg = highContrast
        ? Theme::SelectedTextColor()
        : Theme::EnsureContrast(c.background, c.accent, 4.5f);
    const uint32_t badgeFgRgb = (static_cast<uint32_t>(GetRValue(badgeFg)) << 16u) |
                                (static_cast<uint32_t>(GetGValue(badgeFg)) << 8u) |
                                static_cast<uint32_t>(GetBValue(badgeFg));
    const char* capIcon = m_config.iconName.empty() ? "system" : m_config.iconName.c_str();
    RenderContext::DrawSvgIcon(rt, capIcon, capIconRc, badgeFgRgb, 1.0f);

    if (m_bodyFmt) {
        const std::wstring capTitle = m_config.title.empty() ? L"Resolute Tool" : m_config.title;
        const D2D1_RECT_F capTextRc = D2D1::RectF(
            badgeRc.right + Dpi::ScaleF(8.0f, m_dpi), 0.0f,
            m_captionButtons[0].left - Dpi::ScaleF(8.0f, m_dpi), m_captionRect.bottom);
        m_solidBrush->SetColor(ToD2DColor(Theme::ControlTextColor()));
        m_bodyFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        m_bodyFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        m_bodyFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        rt->DrawText(capTitle.c_str(), static_cast<UINT32>(capTitle.size()),
                     m_bodyFmt.Get(), capTextRc, m_solidBrush.Get());
    }

    // Caption system buttons (minimize, maximize, close)
    for (int i = 0; i < 3; ++i) {
        const D2D1_RECT_F& br = m_captionButtons[i];
        if (m_hoveredCaptionBtn == i) {
            m_solidBrush->SetColor(ToD2DColor(i == 2 ? c.error : c.surfaceHover));
            rt->FillRectangle(br, m_solidBrush.Get());
        }
        const float cx = (br.left + br.right) * 0.5f;
        const float cy = (br.top + br.bottom) * 0.5f;
        const float g  = Dpi::ScaleF(4.5f, m_dpi);
        m_solidBrush->SetColor(ToD2DColor(Theme::ControlTextColor()));
        if (i == 0) {
            rt->DrawLine(D2D1::Point2F(cx - g, cy), D2D1::Point2F(cx + g, cy), m_solidBrush.Get(), 1.2f);
        } else if (i == 1) {
            rt->DrawRectangle(D2D1::RectF(cx - g, cy - g, cx + g, cy + g), m_solidBrush.Get(), 1.2f);
        } else {
            rt->DrawLine(D2D1::Point2F(cx - g, cy - g), D2D1::Point2F(cx + g, cy + g), m_solidBrush.Get(), 1.2f);
            rt->DrawLine(D2D1::Point2F(cx + g, cy - g), D2D1::Point2F(cx - g, cy + g), m_solidBrush.Get(), 1.2f);
        }
    }

    // Caption bottom separator
    const float capLineY = std::floor(m_captionRect.bottom) - 0.5f;
    m_solidBrush->SetColor(ToD2DColor(c.border, highContrast ? 1.0f : 0.6f));
    rt->DrawLine(D2D1::Point2F(0.0f, capLineY), D2D1::Point2F(size.width, capLineY), m_solidBrush.Get(), 1.0f);

    // ── Content Header (title left, actions right, primary last as accent button) ──
    m_solidBrush->SetColor(ToD2DColor(c.background));
    rt->FillRectangle(m_headerRect, m_solidBrush.Get());

    const float hdrPadX = Dpi::ScaleF(16.0f, m_dpi);
    const float actionsLeft = m_headerButtons.empty()
        ? (m_headerRect.right - hdrPadX)
        : (m_headerButtons.front().bounds.left - Dpi::ScaleF(12.0f, m_dpi));
    m_titleRect = D2D1::RectF(
        m_headerRect.left + hdrPadX, m_headerRect.top,
        (std::max)(m_headerRect.left + hdrPadX + 1.0f, actionsLeft), m_headerRect.bottom);

    m_titleTruncated = false;
    if (m_titleFmt && m_activeSection >= 0 && m_activeSection < static_cast<int>(m_sections.size())) {
        const std::wstring title = m_sections[static_cast<size_t>(m_activeSection)].spec.name;
        const float maxW = m_titleRect.right - m_titleRect.left;
        const float maxH = m_titleRect.bottom - m_titleRect.top;
        m_titleFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        m_titleFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        m_titleFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        m_solidBrush->SetColor(ToD2DColor(c.text));

        if (RenderContext::DWrite()) {
            ComPtr<IDWriteTextLayout> layout;
            if (SUCCEEDED(RenderContext::DWrite()->CreateTextLayout(
                    title.c_str(), static_cast<UINT32>(title.size()),
                    m_titleFmt.Get(), maxW, maxH, &layout))) {
                DWRITE_TEXT_METRICS tm{};
                if (SUCCEEDED(layout->GetMetrics(&tm)) && tm.widthIncludingTrailingWhitespace > maxW) {
                    m_titleTruncated = true;
                }
                ComPtr<IDWriteInlineObject> ellipsis;
                RenderContext::DWrite()->CreateEllipsisTrimmingSign(m_titleFmt.Get(), &ellipsis);
                DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                layout->SetTrimming(&trim, ellipsis.Get());
                rt->DrawTextLayout(D2D1::Point2F(m_titleRect.left, m_titleRect.top), layout.Get(), m_solidBrush.Get());
            }
        } else {
            rt->DrawText(title.c_str(), static_cast<UINT32>(title.size()),
                         m_titleFmt.Get(), m_titleRect, m_solidBrush.Get());
        }
    }

    // Header action buttons
    for (int i = 0; i < static_cast<int>(m_headerButtons.size()); ++i) {
        const auto& btn = m_headerButtons[static_cast<size_t>(i)];
        const bool hov = (m_hoveredHeaderBtn == i);
        const bool prs = (m_pressedHeaderBtn == i);
        const bool foc = (m_headerKbFocus && m_focusedHeaderBtn == i);

        COLORREF bgCol = btn.isPrimary ? c.accent : c.surface;
        if (prs) bgCol = btn.isPrimary ? c.accentPressed : c.surfaceActive;
        else if (hov) bgCol = btn.isPrimary ? c.accentHover : c.surfaceHover;

        const float btnAlpha = btn.enabled ? 1.0f : 0.45f;
        const D2D1_ROUNDED_RECT btnRounded = D2D1::RoundedRect(btn.bounds, btnR, btnR);
        m_solidBrush->SetColor(ToD2DColor(bgCol, btnAlpha));
        rt->FillRoundedRectangle(btnRounded, m_solidBrush.Get());

        if (!btn.isPrimary || highContrast) {
            const COLORREF bdr = highContrast ? c.border : Theme::EnsureContrast(c.border, bgCol, 3.0f);
            m_solidBrush->SetColor(ToD2DColor(bdr, btn.enabled ? (highContrast ? 1.0f : 0.65f) : 0.35f));
            rt->DrawRoundedRectangle(btnRounded, m_solidBrush.Get(), 1.0f);
        }

        if (foc) {
            const float off = Dpi::ScaleF(2.0f, m_dpi);
            const D2D1_RECT_F focRc = D2D1::RectF(
                btn.bounds.left - off, btn.bounds.top - off,
                btn.bounds.right + off, btn.bounds.bottom + off);
            const D2D1_ROUNDED_RECT focRounded = D2D1::RoundedRect(focRc, btnR, btnR);
            const COLORREF focCol = highContrast ? c.accent : Theme::EnsureContrast(c.accent, c.background, 3.0f);
            m_solidBrush->SetColor(ToD2DColor(focCol));
            rt->DrawRoundedRectangle(focRounded, m_solidBrush.Get(), Dpi::ScaleF(2.0f, m_dpi));
        }

        COLORREF fgCol = btn.isPrimary
            ? (highContrast ? Theme::SelectedTextColor() : Theme::EnsureContrast(c.background, bgCol, 4.5f))
            : Theme::ControlTextColor();
        if (!btn.enabled) fgCol = c.textSecondary;

        if (btn.isOverflow) {
            const float ovSz = Dpi::ScaleF(16.0f, m_dpi);
            const float ox = (btn.bounds.left + btn.bounds.right - ovSz) * 0.5f;
            const float oy = (btn.bounds.top + btn.bounds.bottom - ovSz) * 0.5f;
            const uint32_t icoRgb = (static_cast<uint32_t>(GetRValue(fgCol)) << 16u) |
                                    (static_cast<uint32_t>(GetGValue(fgCol)) << 8u) |
                                    static_cast<uint32_t>(GetBValue(fgCol));
            RenderContext::DrawSvgIcon(rt, "ellipsis", D2D1::RectF(ox, oy, ox + ovSz, oy + ovSz), icoRgb, 1.0f);
        } else if (m_bodyFmt) {
            m_solidBrush->SetColor(ToD2DColor(fgCol));
            m_bodyFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            m_bodyFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_bodyFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            DWRITE_TRIMMING trim{};
            trim.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
            ComPtr<IDWriteInlineObject> ellipsis;
            if (RenderContext::DWrite()) {
                RenderContext::DWrite()->CreateEllipsisTrimmingSign(m_bodyFmt.Get(), &ellipsis);
            }
            m_bodyFmt->SetTrimming(&trim, ellipsis.Get());
            const float textPad = Dpi::ScaleF(8.0f, m_dpi);
            const D2D1_RECT_F textRc = D2D1::RectF(
                btn.bounds.left + textPad, btn.bounds.top,
                (std::max)(btn.bounds.left + textPad, btn.bounds.right - textPad), btn.bounds.bottom);
            rt->DrawText(btn.label.c_str(), static_cast<UINT32>(btn.label.size()),
                         m_bodyFmt.Get(), textRc, m_solidBrush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    }

    // Header bottom divider
    const float hdrLineY = std::floor(m_headerRect.bottom) - 0.5f;
    m_solidBrush->SetColor(ToD2DColor(c.border, highContrast ? 1.0f : 0.45f));
    rt->DrawLine(D2D1::Point2F(m_headerRect.left, hdrLineY),
                 D2D1::Point2F(m_headerRect.right, hdrLineY), m_solidBrush.Get(), 1.0f);

    // Header tooltip pill (truncated title or disabled action reason)
    if (!m_headerTooltip.empty() && m_captionFmt) {
        const float tipPad = Dpi::ScaleF(6.0f, m_dpi);
        const float maxTipW = (std::max)(Dpi::ScaleF(60.0f, m_dpi), m_headerRect.right - m_headerRect.left - tipPad * 2.0f);
        m_captionFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        m_captionFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        m_captionFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        float tw = Dpi::ScaleF(120.0f, m_dpi);
        if (RenderContext::DWrite()) {
            ComPtr<IDWriteTextLayout> tl;
            if (SUCCEEDED(RenderContext::DWrite()->CreateTextLayout(
                    m_headerTooltip.c_str(), static_cast<UINT32>(m_headerTooltip.size()),
                    m_captionFmt.Get(), maxTipW, Dpi::ScaleF(24.0f, m_dpi), &tl))) {
                DWRITE_TEXT_METRICS tm{};
                if (SUCCEEDED(tl->GetMetrics(&tm))) {
                    tw = (std::min)(maxTipW, std::ceil(tm.widthIncludingTrailingWhitespace) + 2.0f);
                }
            }
        }
        const float bx = m_hoveredTitle ? m_titleRect.left : (m_headerRect.right - tw - tipPad * 2.0f - hdrPadX);
        const float by = m_headerRect.bottom + Dpi::ScaleF(2.0f, m_dpi);
        const D2D1_RECT_F tipRc = D2D1::RectF(bx, by, bx + tw + tipPad * 2.0f, by + Dpi::ScaleF(24.0f, m_dpi));
        const D2D1_ROUNDED_RECT tipRounded = D2D1::RoundedRect(tipRc, btnR, btnR);
        m_solidBrush->SetColor(ToD2DColor(c.surfaceHigh));
        rt->FillRoundedRectangle(tipRounded, m_solidBrush.Get());
        m_solidBrush->SetColor(ToD2DColor(c.border));
        rt->DrawRoundedRectangle(tipRounded, m_solidBrush.Get(), 1.0f);
        m_solidBrush->SetColor(ToD2DColor(c.text));
        rt->DrawText(m_headerTooltip.c_str(), static_cast<UINT32>(m_headerTooltip.size()),
                     m_captionFmt.Get(),
                     D2D1::RectF(tipRc.left + tipPad, tipRc.top, tipRc.right - tipPad, tipRc.bottom),
                     m_solidBrush.Get());
    }
}

void ToolWindow::OnPaint() {
    if (!m_rt) CreateRenderTarget();
    if (!m_rt) {
        if (SUCCEEDED(m_paintHr)) m_paintHr = E_FAIL;
        return;
    }
    EnsureResources(m_rt.Get());
    if (!m_solidBrush) {
        if (SUCCEEDED(m_paintHr)) m_paintHr = E_FAIL;
        return;
    }

    const D2D1_SIZE_F size = m_rt->GetSize();
    m_rt->BeginDraw();
    PaintChrome(m_rt.Get(), size);
    m_paintHr = m_rt->EndDraw();
    if (m_paintHr == D2DERR_RECREATE_TARGET) {
        ReleaseDeviceResources();
    }
}

bool ToolWindow::RenderTo(ID2D1RenderTarget* target) {
    if (!target) return false;
    const D2D1_SIZE_F size = target->GetSize();
    const int clientW = (std::max)(1, static_cast<int>(std::round(size.width)));
    const int clientH = (std::max)(1, static_cast<int>(std::round(size.height)));
    LayoutChildren(clientW, clientH);

    m_paintHr = S_OK;
    EnsureResources(target);
    if (!m_solidBrush) {
        return false;
    }

    target->BeginDraw();
    PaintChrome(target, size);

    // Helper to composite a child control at its exact rect via CreateCompatibleRenderTarget
    auto compositeChild = [&](const D2D1_RECT_F& destRc, const std::function<bool(ID2D1RenderTarget*)>& drawFn) {
        const float w = destRc.right - destRc.left;
        const float h = destRc.bottom - destRc.top;
        if (w < 1.0f || h < 1.0f) return;
        ComPtr<ID2D1BitmapRenderTarget> subRt;
        if (SUCCEEDED(target->CreateCompatibleRenderTarget(D2D1::SizeF(w, h), &subRt)) && subRt) {
            subRt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
            if (drawFn(subRt.Get())) {
                ComPtr<ID2D1Bitmap> bmp;
                if (SUCCEEDED(subRt->GetBitmap(&bmp)) && bmp) {
                    target->DrawBitmap(bmp.Get(), destRc);
                }
            }
        }
    };

    const D2D1_RECT_F sideRc = D2D1::RectF(0.0f, m_captionRect.bottom,
                                           m_headerRect.left, m_statusRect.top);
    compositeChild(sideRc, [&](ID2D1RenderTarget* sub) { return m_sidebar.RenderTo(sub); });
    // Full-width status bar: single clean prose strip without empty segment dividers (DESIGN.md §16)
    const auto& sc = Theme::Colors();
    m_solidBrush->SetColor(ToD2DColor(sc.statusBar));
    target->FillRectangle(m_statusRect, m_solidBrush.Get());
    const float stLineY = std::floor(m_statusRect.top) + 0.5f;
    m_solidBrush->SetColor(ToD2DColor(sc.border, Theme::IsHighContrast() ? 1.0f : 0.45f));
    target->DrawLine(D2D1::Point2F(m_statusRect.left, stLineY),
                     D2D1::Point2F(m_statusRect.right, stLineY), m_solidBrush.Get(), 1.0f);
    if (m_captionFmt && !m_statusText.empty()) {
        m_solidBrush->SetColor(ToD2DColor(sc.statusBarText));
        m_captionFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        m_captionFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        m_captionFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        const float stPad = Dpi::ScaleF(12.0f, m_dpi);
        target->DrawText(m_statusText.c_str(), static_cast<UINT32>(m_statusText.size()),
                         m_captionFmt.Get(),
                         D2D1::RectF(m_statusRect.left + stPad, m_statusRect.top,
                                     m_statusRect.right - stPad, m_statusRect.bottom),
                         m_solidBrush.Get());
    }

    // Active section content
    if (m_activeSection >= 0 && m_activeSection < static_cast<int>(m_sections.size())) {
        const auto& hs = m_sections[static_cast<size_t>(m_activeSection)];
        if (m_activeSection == m_activityIndex) {
            if (m_activity.empty()) {
                compositeChild(m_contentRect, [&](ID2D1RenderTarget* sub) { return m_activityEmpty.RenderTo(sub); });
            } else {
                compositeChild(m_contentRect, [&](ID2D1RenderTarget* sub) { return m_activityList.RenderTo(sub); });
            }
        } else if (hs.spec.renderContent) {
            target->PushAxisAlignedClip(m_contentRect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            hs.spec.renderContent(target, m_contentRect);
            target->PopAxisAlignedClip();
        }
    }

    m_paintHr = target->EndDraw();
    return SUCCEEDED(m_paintHr);
}

// ── Window Procedures ───────────────────────────────────────────

LRESULT CALLBACK ToolWindow::WindowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    ToolWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        const auto* cs = std::bit_cast<const CREATESTRUCTW*>(lp);
        self = static_cast<ToolWindow*>(cs->lpCreateParams);
        SetPropW(hwnd, kToolWindowSelfProp, static_cast<HANDLE>(self));
        self->m_hwnd = hwnd;
        return TRUE;
    }
    self = static_cast<ToolWindow*>(GetPropW(hwnd, kToolWindowSelfProp));
    if (!self) {
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    if (Theme::IsSystemSettingChangeMessage(msg, wp, lp)) {
        Theme::RefreshHighContrast();
        self->m_sidebar.Repaint();
        self->m_statusBar.Repaint();
        self->m_activityList.Repaint();
        self->m_activityEmpty.Repaint();
        self->Repaint();
        return 0;
    }

    switch (msg) {
    case WM_NCCALCSIZE:
        if (self->m_isTopLevel && wp == TRUE) {
            return 0;  // library draws the caption bar
        }
        break;
    case WM_GETMINMAXINFO: {
        auto* mmi = std::bit_cast<MINMAXINFO*>(lp);
        if (mmi) {
            mmi->ptMinTrackSize.x = Dpi::Scale(BASE_MIN_WIDTH, self->m_dpi);
            mmi->ptMinTrackSize.y = Dpi::Scale(BASE_MIN_HEIGHT, self->m_dpi);
        }
        return 0;
    }
    case WM_NCHITTEST:
        if (self->m_isTopLevel) {
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd, &pt);
            RECT cr{};
            GetClientRect(hwnd, &cr);
            const int border = Dpi::Scale(6, self->m_dpi);
            const bool left   = pt.x < border;
            const bool right  = pt.x >= cr.right - border;
            const bool top    = pt.y < border;
            const bool bottom = pt.y >= cr.bottom - border;
            if (top && left)     return HTTOPLEFT;
            if (top && right)    return HTTOPRIGHT;
            if (bottom && left)  return HTBOTTOMLEFT;
            if (bottom && right) return HTBOTTOMRIGHT;
            if (left)            return HTLEFT;
            if (right)           return HTRIGHT;
            if (top)             return HTTOP;
            if (bottom)          return HTBOTTOM;

            const float fx = static_cast<float>(pt.x);
            const float fy = static_cast<float>(pt.y);
            if (PointInRectF(fx, fy, self->m_captionRect)) {
                for (int i = 0; i < 3; ++i) {
                    if (PointInRectF(fx, fy, self->m_captionButtons[i])) {
                        return HTCLIENT;
                    }
                }
                return HTCAPTION;
            }
        }
        break;
    case WM_SIZE: {
        const int w = LOWORD(lp);
        const int h = HIWORD(lp);
        if (w > 0 && h > 0) {
            self->LayoutChildren(w, h);
            if (self->m_hwndRt) {
                self->m_hwndRt->Resize(D2D1::SizeU(static_cast<UINT32>(w), static_cast<UINT32>(h)));
            }
            self->Repaint();
        }
        return 0;
    }
    case WM_DPICHANGED: {
        const int newDpi = HIWORD(wp);
        const auto* suggested = std::bit_cast<const RECT*>(lp);
        if (suggested) {
            SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                         suggested->right - suggested->left, suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
        self->UpdateDpi(newDpi);
        return 0;
    }
    case WM_COMMAND: {
        const int ctrlId = LOWORD(wp);
        const int notif  = HIWORD(wp);
        if (ctrlId == kSidebarCtrlId) {
            self->ActivateSectionInternal(notif, false);
            return 0;
        }
        break;
    }
    case WM_KILLFOCUS:
        if (self->m_headerKbFocus) {
            self->m_headerKbFocus    = false;
            self->m_focusedHeaderBtn = -1;
            self->Repaint();
        }
        return 0;
    case WM_RESUI_TAB: {
        const bool reverse = (lp != 0);
        self->CycleFocus(reverse);
        return 0;
    }
    case WM_KEYDOWN:
        if (wp == VK_TAB) {
            const bool shift = (static_cast<uint16_t>(GetKeyState(VK_SHIFT)) & 0x8000u) != 0u;
            self->CycleFocus(shift);
            return 0;
        }
        if ((wp == VK_RETURN || wp == VK_SPACE) && self->m_headerKbFocus &&
            self->m_focusedHeaderBtn >= 0 &&
            self->m_focusedHeaderBtn < static_cast<int>(self->m_headerButtons.size())) {
            const auto& btn = self->m_headerButtons[static_cast<size_t>(self->m_focusedHeaderBtn)];
            if (btn.isOverflow) {
                self->OpenOverflowMenu();
            } else {
                self->InvokeAction(btn.actionId);
            }
            return 0;
        }
        break;
    case WM_MOUSEMOVE: {
        const float mx = static_cast<float>(GET_X_LPARAM(lp));
        const float my = static_cast<float>(GET_Y_LPARAM(lp));
        int newCap = -1;
        for (int i = 0; i < 3; ++i) {
            if (PointInRectF(mx, my, self->m_captionButtons[i])) {
                newCap = i;
                break;
            }
        }
        int newBtn = -1;
        std::wstring newTip;
        for (int i = 0; i < static_cast<int>(self->m_headerButtons.size()); ++i) {
            if (PointInRectF(mx, my, self->m_headerButtons[static_cast<size_t>(i)].bounds)) {
                newBtn = i;
                const auto& b = self->m_headerButtons[static_cast<size_t>(i)];
                if (!b.enabled) {
                    const std::wstring& reason = self->DisabledReasonForAction(b.actionId);
                    if (!reason.empty()) {
                        newTip = reason;
                    }
                } else if (b.truncated) {
                    newTip = b.label;
                }
                break;
            }
        }
        const bool newHovTitle = self->m_titleTruncated && PointInRectF(mx, my, self->m_titleRect);
        if (newHovTitle) {
            newTip = self->ActiveSectionName();
        }
        if (newCap != self->m_hoveredCaptionBtn || newBtn != self->m_hoveredHeaderBtn ||
            newHovTitle != self->m_hoveredTitle || newTip != self->m_headerTooltip) {
            self->m_hoveredCaptionBtn = newCap;
            self->m_hoveredHeaderBtn  = newBtn;
            self->m_hoveredTitle      = newHovTitle;
            self->m_headerTooltip     = std::move(newTip);
            self->Repaint();
        }
        TRACKMOUSEEVENT tme{};
        tme.cbSize    = sizeof(tme);
        tme.dwFlags   = TME_LEAVE;
        tme.hwndTrack = hwnd;
        TrackMouseEvent(&tme);
        return 0;
    }
    case WM_MOUSELEAVE:
        self->m_hoveredCaptionBtn = -1;
        self->m_hoveredHeaderBtn  = -1;
        self->m_hoveredTitle      = false;
        self->m_headerTooltip.clear();
        self->Repaint();
        return 0;
    case WM_LBUTTONDOWN: {
        const float mx = static_cast<float>(GET_X_LPARAM(lp));
        const float my = static_cast<float>(GET_Y_LPARAM(lp));
        self->m_pressedCaptionBtn = -1;
        self->m_pressedHeaderBtn  = -1;
        for (int i = 0; i < 3; ++i) {
            if (PointInRectF(mx, my, self->m_captionButtons[i])) {
                self->m_pressedCaptionBtn = i;
                SetCapture(hwnd);
                self->Repaint();
                return 0;
            }
        }
        for (int i = 0; i < static_cast<int>(self->m_headerButtons.size()); ++i) {
            const auto& btn = self->m_headerButtons[static_cast<size_t>(i)];
            if (PointInRectF(mx, my, btn.bounds)) {
                if (btn.enabled) {
                    self->m_pressedHeaderBtn = i;
                    SetCapture(hwnd);
                    self->Repaint();
                } else if (!btn.isOverflow) {
                    // Clicking a disabled action surfaces its disabled reason without arming invoke.
                    self->InvokeAction(btn.actionId);
                }
                return 0;
            }
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        const float mx = static_cast<float>(GET_X_LPARAM(lp));
        const float my = static_cast<float>(GET_Y_LPARAM(lp));
        const int armedCap = self->m_pressedCaptionBtn;
        const int armedHdr = self->m_pressedHeaderBtn;
        self->m_pressedCaptionBtn = -1;
        self->m_pressedHeaderBtn  = -1;
        if (GetCapture() == hwnd) {
            ReleaseCapture();
        }
        if (armedCap >= 0 && armedCap < 3 && PointInRectF(mx, my, self->m_captionButtons[armedCap])) {
            if (armedCap == 0) ShowWindow(hwnd, SW_MINIMIZE);
            else if (armedCap == 1) ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
            else PostMessageW(hwnd, WM_CLOSE, 0, 0);
            return 0;
        }
        if (armedHdr >= 0 && armedHdr < static_cast<int>(self->m_headerButtons.size())) {
            const auto& btn = self->m_headerButtons[static_cast<size_t>(armedHdr)];
            if (btn.enabled && PointInRectF(mx, my, btn.bounds)) {
                if (btn.isOverflow) {
                    self->OpenOverflowMenu();
                } else {
                    self->InvokeAction(btn.actionId);
                }
                self->Repaint();
                return 0;
            }
        }
        self->Repaint();
        return 0;
    }
    case WM_CAPTURECHANGED:
        self->m_pressedCaptionBtn = -1;
        self->m_pressedHeaderBtn  = -1;
        self->Repaint();
        return 0;
    case WM_CANCELMODE:
        self->m_pressedCaptionBtn = -1;
        self->m_pressedHeaderBtn  = -1;
        if (GetCapture() == hwnd) {
            ReleaseCapture();
        }
        self->Repaint();
        return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(hwnd, &ps);
        self->OnPaint();
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_GETOBJECT:
        if (static_cast<long>(lp) == static_cast<long>(UiaRootObjectId)) {
            if (!self->m_uiaProvider) {
                self->m_uiaProvider = new ToolWindowUiaProvider(self);
            }
            return UiaReturnRawElementProvider(hwnd, wp, lp, self->m_uiaProvider);
        }
        break;
    case WM_CLOSE:
        self->SavePlacement();
        DestroyWindow(hwnd);
        return 0;
    case WM_NCDESTROY:
        self->m_hwnd = nullptr;
        RemovePropW(hwnd, kToolWindowSelfProp);
        return DefWindowProcW(hwnd, msg, wp, lp);
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT CALLBACK ToolWindow::SettingsPanelProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        const auto* cs = std::bit_cast<const CREATESTRUCTW*>(lp);
        SetPropW(hwnd, kSettingsPanelSelfProp, static_cast<HANDLE>(cs->lpCreateParams));
        return TRUE;
    }
    auto* self = static_cast<ToolWindow*>(GetPropW(hwnd, kSettingsPanelSelfProp));
    if (msg == WM_COMMAND && self && !self->m_syncingSettingsUi) {
        const int ctrlId = LOWORD(wp);
        const int code   = HIWORD(wp);
        if (ctrlId == kSettingsThemeCtrlId && code == CBN_SELCHANGE && self->m_settingsThemeCombo) {
            const LRESULT sel = SendMessageW(self->m_settingsThemeCombo, CB_GETCURSEL, 0, 0);
            if (sel == 0) self->ApplyThemeMode(Theme::Mode::Dark);
            else if (sel == 1) self->ApplyThemeMode(Theme::Mode::Light);
            else if (sel == 2) self->ApplyThemeMode(Theme::Mode::System);
            return 0;
        }
        if (ctrlId == kSettingsDensityCtrlId && code == CBN_SELCHANGE && self->m_settingsDensityCombo) {
            const LRESULT sel = SendMessageW(self->m_settingsDensityCombo, CB_GETCURSEL, 0, 0);
            if (sel == 0) self->SetDensity(ToolDensity::Compact);
            else if (sel == 1) self->SetDensity(ToolDensity::Normal);
            else if (sel == 2) self->SetDensity(ToolDensity::Comfortable);
            return 0;
        }
        if (ctrlId >= kSettingsOptCtrlBase && code == EN_CHANGE) {
            const size_t idx = static_cast<size_t>(ctrlId - kSettingsOptCtrlBase);
            if (idx < self->m_config.toolOptions.size() && idx < self->m_settingsOptionEdits.size()) {
                HWND edit = self->m_settingsOptionEdits[idx];
                if (edit) {
                    const std::wstring full = ReadWindowTextFull(edit);
                    self->m_syncingSettingsUi = true;
                    self->SetToolOptionValue(self->m_config.toolOptions[idx].key, full);
                    self->m_syncingSettingsUi = false;
                }
            }
            return 0;
        }
    }
    if (msg == WM_SETFOCUS && self) {
        if (self->m_settingsThemeCombo && IsWindowVisible(self->m_settingsThemeCombo) &&
            IsWindowEnabled(self->m_settingsThemeCombo)) {
            ::SetFocus(self->m_settingsThemeCombo);
        }
        return 0;
    }
    if (msg == WM_VSCROLL && self) {
        SCROLLINFO si{};
        si.cbSize = sizeof(si);
        si.fMask  = SIF_ALL;
        GetScrollInfo(hwnd, SB_VERT, &si);
        int pos = si.nPos;
        const int lineStep = Dpi::Scale(36, self->m_dpi);
        switch (LOWORD(wp)) {
        case SB_LINEUP:      pos -= lineStep; break;
        case SB_LINEDOWN:    pos += lineStep; break;
        case SB_PAGEUP:      pos -= static_cast<int>(si.nPage); break;
        case SB_PAGEDOWN:    pos += static_cast<int>(si.nPage); break;
        case SB_THUMBTRACK:  pos  = si.nTrackPos; break;
        case SB_TOP:         pos  = si.nMin; break;
        case SB_BOTTOM:      pos  = si.nMax; break;
        default: break;
        }
        self->ScrollSettingsTo(pos);
        return 0;
    }
    if (msg == WM_MOUSEWHEEL && self) {
        const int delta = GET_WHEEL_DELTA_WPARAM(wp);
        const int step  = Dpi::Scale(36, self->m_dpi);
        self->ScrollSettingsTo(self->m_settingsScrollY - (delta / WHEEL_DELTA) * step);
        return 0;
    }
    if (msg == WM_SIZE && self) {
        self->LayoutSettingsControls();
        return 0;
    }
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        const auto& c = Theme::Colors();
        HBRUSH bg = CreateSolidBrush(c.background);
        FillRect(hdc, &rc, bg);
        DeleteObject(bg);
        if (self) {
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, c.text);
            HGDIOBJ oldFont = self->m_uiFont ? SelectObject(hdc, self->m_uiFont) : nullptr;
            const SettingsLayoutMetrics m = ComputeSettingsMetrics(rc, self->m_dpi);
            int y = m.pad - self->m_settingsScrollY;
            auto drawLabel = [&](const std::wstring& lbl) {
                RECT tr{m.pad, y, m.pad + m.labelW, y + m.ctrlH};
                DrawTextW(hdc, lbl.c_str(), static_cast<int>(lbl.size()), &tr,
                          DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                y += m.rowH;
            };
            drawLabel(L"Theme");
            drawLabel(L"Density");
            for (const auto& opt : self->m_config.toolOptions) {
                drawLabel(opt.label);
            }
            if (oldFont) SelectObject(hdc, oldFont);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_NCDESTROY) {
        RemovePropW(hwnd, kSettingsPanelSelfProp);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT CALLBACK ToolWindow::AboutPanelProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        const auto* cs = std::bit_cast<const CREATESTRUCTW*>(lp);
        SetPropW(hwnd, kAboutPanelSelfProp, static_cast<HANDLE>(cs->lpCreateParams));
        return TRUE;
    }
    auto* self = static_cast<ToolWindow*>(GetPropW(hwnd, kAboutPanelSelfProp));
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        const auto& c = Theme::Colors();
        HBRUSH bg = CreateSolidBrush(c.background);
        FillRect(hdc, &rc, bg);
        DeleteObject(bg);
        if (self) {
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, c.text);
            HGDIOBJ oldFont = self->m_headingFont ? SelectObject(hdc, self->m_headingFont) : nullptr;
            const std::wstring hdr = (self->m_config.title.empty() ? L"Resolute Tool" : self->m_config.title) +
                                     L" " + self->m_config.version;
            const int pad = Dpi::Scale(16, self->m_dpi);
            RECT tr = {pad, pad, rc.right - pad, pad + Dpi::Scale(44, self->m_dpi)};
            DrawTextW(hdc, hdr.c_str(), static_cast<int>(hdr.size()), &tr,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            if (oldFont) SelectObject(hdc, oldFont);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_NCDESTROY) {
        RemovePropW(hwnd, kAboutPanelSelfProp);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace rui
