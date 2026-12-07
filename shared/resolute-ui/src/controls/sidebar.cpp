#include <resolute/controls/sidebar.h>
#include <resolute/typography.h>
#include <oleauto.h>
#include <uiautomation.h>
#include <windowsx.h>  // GET_X_LPARAM, GET_Y_LPARAM
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cwctype>
#include <algorithm>
#include <utility>

namespace rui {

namespace {
// Avoid MinGW's TTTOOLINFOW_V2_SIZE (CCSIZEOF_STRUCT dereferences a null pointer, tripping UBSan).
constexpr UINT kToolInfoV2Size = static_cast<UINT>(offsetof(TTTOOLINFOW, lParam) + sizeof(TTTOOLINFOW::lParam));

bool DefaultSidebarReducedMotion() {
    BOOL clientAreaAnim = TRUE;
    if (!SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &clientAreaAnim, 0)) {
        return false;
    }
    return clientAreaAnim == FALSE;
}

class SidebarItemUiaProvider final
    : public IRawElementProviderSimple
    , public IRawElementProviderFragment
    , public ISelectionItemProvider {
public:
    SidebarItemUiaProvider(SidebarUiaProvider* root, int index);
    ~SidebarItemUiaProvider();
    SidebarItemUiaProvider(const SidebarItemUiaProvider&) = delete;
    SidebarItemUiaProvider& operator=(const SidebarItemUiaProvider&) = delete;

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
        } else if (riid == __uuidof(ISelectionItemProvider)) {
            *ppv = static_cast<ISelectionItemProvider*>(this);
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
        if (patternId == UIA_SelectionItemPatternId) {
            *pRetVal = static_cast<ISelectionItemProvider*>(this);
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
        const int id[] = {UiaAppendRuntimeId, 2000 + m_index};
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

    HRESULT STDMETHODCALLTYPE Select() override;
    HRESULT STDMETHODCALLTYPE AddToSelection() override { return Select(); }
    HRESULT STDMETHODCALLTYPE RemoveFromSelection() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE get_IsSelected(BOOL* pRetVal) override;
    HRESULT STDMETHODCALLTYPE get_SelectionContainer(IRawElementProviderSimple** pRetVal) override;

private:
    SidebarUiaProvider* m_root = nullptr;
    int m_index = 0;
    std::atomic<ULONG> m_refCount{1};
};
}  // namespace

class SidebarUiaProvider final
    : public IRawElementProviderSimple
    , public IRawElementProviderFragment
    , public IRawElementProviderFragmentRoot {
public:
    explicit SidebarUiaProvider(Sidebar* owner) : m_owner(owner) {}
    SidebarUiaProvider(const SidebarUiaProvider&) = delete;
    SidebarUiaProvider& operator=(const SidebarUiaProvider&) = delete;

    void Disconnect() { m_owner.store(nullptr, std::memory_order_release); }
    Sidebar* Owner() const { return m_owner.load(std::memory_order_acquire); }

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
    HRESULT STDMETHODCALLTYPE GetPatternProvider(PATTERNID /*patternId*/, IUnknown** pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        *pRetVal = nullptr;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPropertyValue(PROPERTYID propertyId, VARIANT* pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        VariantInit(pRetVal);
        if (!Owner()) return UIA_E_ELEMENTNOTAVAILABLE;
        if (propertyId == UIA_ControlTypePropertyId) {
            pRetVal->vt   = VT_I4;
            pRetVal->lVal = UIA_ListControlTypeId;
        } else if (propertyId == UIA_NamePropertyId) {
            pRetVal->vt      = VT_BSTR;
            pRetVal->bstrVal = SysAllocString(L"Navigation");
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(IRawElementProviderSimple** pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        Sidebar* owner = Owner();
        if (!owner || !owner->Handle()) {
            *pRetVal = nullptr;
            return S_OK;
        }
        return UiaHostProviderFromHwnd(owner->Handle(), pRetVal);
    }

    HRESULT STDMETHODCALLTYPE Navigate(NavigateDirection direction, IRawElementProviderFragment** pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        *pRetVal = nullptr;
        Sidebar* owner = Owner();
        if (!owner) return UIA_E_ELEMENTNOTAVAILABLE;
        const int n = owner->ItemCount();
        if (n <= 0) return S_OK;
        if (direction == NavigateDirection_FirstChild) {
            *pRetVal = new SidebarItemUiaProvider(this, 0);
        } else if (direction == NavigateDirection_LastChild) {
            *pRetVal = new SidebarItemUiaProvider(this, n - 1);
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
        Sidebar* owner = Owner();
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
        Sidebar* owner = Owner();
        if (!owner || !owner->Handle()) return UIA_E_ELEMENTNOTAVAILABLE;
        const int n = owner->ItemCount();
        for (int i = 0; i < n; ++i) {
            const RECT rc = owner->ItemScreenRect(i);
            if (x >= rc.left && x < rc.right && y >= rc.top && y < rc.bottom) {
                *pRetVal = new SidebarItemUiaProvider(this, i);
                return S_OK;
            }
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFocus(IRawElementProviderFragment** pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        *pRetVal = nullptr;
        Sidebar* owner = Owner();
        if (!owner) return UIA_E_ELEMENTNOTAVAILABLE;
        const int idx = owner->Selected();
        if (idx >= 0 && idx < owner->ItemCount()) {
            *pRetVal = new SidebarItemUiaProvider(this, idx);
        }
        return S_OK;
    }

private:
    std::atomic<Sidebar*> m_owner{nullptr};
    std::atomic<ULONG> m_refCount{1};
};

namespace {
SidebarItemUiaProvider::SidebarItemUiaProvider(SidebarUiaProvider* root, int index)
    : m_root(root), m_index(index) {
    if (m_root) m_root->AddRef();
}
SidebarItemUiaProvider::~SidebarItemUiaProvider() {
    if (m_root) m_root->Release();
}
HRESULT STDMETHODCALLTYPE SidebarItemUiaProvider::GetPropertyValue(PROPERTYID propertyId, VARIANT* pRetVal) {
    if (!pRetVal) return E_INVALIDARG;
    VariantInit(pRetVal);
    Sidebar* owner = m_root ? m_root->Owner() : nullptr;
    if (!owner || m_index < 0 || m_index >= owner->ItemCount()) {
        return UIA_E_ELEMENTNOTAVAILABLE;
    }
    if (propertyId == UIA_ControlTypePropertyId) {
        pRetVal->vt   = VT_I4;
        pRetVal->lVal = UIA_ListItemControlTypeId;
    } else if (propertyId == UIA_NamePropertyId) {
        const std::wstring lbl = owner->ItemLabel(m_index);
        pRetVal->vt      = VT_BSTR;
        pRetVal->bstrVal = SysAllocString(lbl.c_str());
    } else if (propertyId == UIA_IsEnabledPropertyId) {
        pRetVal->vt      = VT_BOOL;
        pRetVal->boolVal = VARIANT_TRUE;
    }
    return S_OK;
}
HRESULT STDMETHODCALLTYPE SidebarItemUiaProvider::get_BoundingRectangle(UiaRect* pRetVal) {
    if (!pRetVal) return E_INVALIDARG;
    Sidebar* owner = m_root ? m_root->Owner() : nullptr;
    if (!owner || m_index < 0 || m_index >= owner->ItemCount()) return UIA_E_ELEMENTNOTAVAILABLE;
    const RECT rc = owner->ItemScreenRect(m_index);
    pRetVal->left   = static_cast<double>(rc.left);
    pRetVal->top    = static_cast<double>(rc.top);
    pRetVal->width  = static_cast<double>(rc.right - rc.left);
    pRetVal->height = static_cast<double>(rc.bottom - rc.top);
    return S_OK;
}
HRESULT STDMETHODCALLTYPE SidebarItemUiaProvider::SetFocus() {
    Sidebar* owner = m_root ? m_root->Owner() : nullptr;
    if (!owner || m_index < 0 || m_index >= owner->ItemCount()) return UIA_E_ELEMENTNOTAVAILABLE;
    owner->SelectAndNotify(m_index);
    return S_OK;
}
HRESULT STDMETHODCALLTYPE SidebarItemUiaProvider::get_FragmentRoot(IRawElementProviderFragmentRoot** pRetVal) {
    if (!pRetVal) return E_INVALIDARG;
    *pRetVal = m_root;
    if (m_root) m_root->AddRef();
    return S_OK;
}
HRESULT STDMETHODCALLTYPE SidebarItemUiaProvider::Select() {
    Sidebar* owner = m_root ? m_root->Owner() : nullptr;
    if (!owner || m_index < 0 || m_index >= owner->ItemCount()) return UIA_E_ELEMENTNOTAVAILABLE;
    owner->SelectAndNotify(m_index);
    return S_OK;
}
HRESULT STDMETHODCALLTYPE SidebarItemUiaProvider::get_IsSelected(BOOL* pRetVal) {
    if (!pRetVal) return E_INVALIDARG;
    Sidebar* owner = m_root ? m_root->Owner() : nullptr;
    if (!owner || m_index < 0 || m_index >= owner->ItemCount()) return UIA_E_ELEMENTNOTAVAILABLE;
    *pRetVal = (owner->Selected() == m_index) ? TRUE : FALSE;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE SidebarItemUiaProvider::get_SelectionContainer(IRawElementProviderSimple** pRetVal) {
    if (!pRetVal) return E_INVALIDARG;
    if (!m_root) {
        *pRetVal = nullptr;
        return S_OK;
    }
    return m_root->QueryInterface(__uuidof(IRawElementProviderSimple),
                                  reinterpret_cast<void**>(pRetVal));
}
HRESULT STDMETHODCALLTYPE SidebarItemUiaProvider::Navigate(NavigateDirection direction,
                                                           IRawElementProviderFragment** pRetVal) {
    if (!pRetVal) return E_INVALIDARG;
    *pRetVal = nullptr;
    Sidebar* owner = m_root ? m_root->Owner() : nullptr;
    if (!owner) return UIA_E_ELEMENTNOTAVAILABLE;
    if (direction == NavigateDirection_Parent) {
        if (m_root) {
            return m_root->QueryInterface(__uuidof(IRawElementProviderFragment),
                                          reinterpret_cast<void**>(pRetVal));
        }
        return S_OK;
    }
    if (direction == NavigateDirection_NextSibling && m_index + 1 < owner->ItemCount()) {
        *pRetVal = new SidebarItemUiaProvider(m_root, m_index + 1);
    } else if (direction == NavigateDirection_PreviousSibling && m_index > 0) {
        *pRetVal = new SidebarItemUiaProvider(m_root, m_index - 1);
    }
    return S_OK;
}
}  // namespace

Sidebar::ReducedMotionQueryFn Sidebar::s_reducedMotionHook      = nullptr;
Sidebar::BadgeDWriteFactoryFn Sidebar::s_badgeDWriteFactoryHook = nullptr;
Sidebar::BadgeTextFormatFn    Sidebar::s_badgeTextFormatHook    = nullptr;

void Sidebar::SetReducedMotionQueryHook(ReducedMotionQueryFn hook) {
    s_reducedMotionHook = hook;
}

void Sidebar::SetBadgeDWriteHooksForTest(BadgeDWriteFactoryFn factoryFn, BadgeTextFormatFn formatFn) {
    s_badgeDWriteFactoryHook = factoryFn;
    s_badgeTextFormatHook    = formatFn;
}

bool Sidebar::IsReducedMotion() {
    return s_reducedMotionHook ? s_reducedMotionHook() : DefaultSidebarReducedMotion();
}

Sidebar::Sidebar() {
    std::vector<SidebarEntry> defaults;
    defaults.reserve(kCategoryCount);
    for (int i = 0; i < kCategoryCount; ++i) {
        defaults.push_back(SidebarEntry{i, kCategories[i].label, kCategories[i].iconName});
    }
    SetItems(defaults);
}

Sidebar::~Sidebar() {
    if (m_windowAlive) {
        *m_windowAlive = false;
        m_windowAlive.reset();
    }
    AnimationManager::Instance().CancelOwner(this);
    if (m_uiaProvider) {
        m_uiaProvider->Disconnect();
        m_uiaProvider->Release();
        m_uiaProvider = nullptr;
    }
    if (m_tooltip) {
        DestroyWindow(m_tooltip);
        m_tooltip = nullptr;
    }
    if (m_hwnd) {
        HWND h = m_hwnd;
        m_hwnd = nullptr;
        SetWindowLongPtrW(h, GWLP_USERDATA, 0);
        if (IsWindow(h)) {
            DestroyWindow(h);
        }
    }
    ReleaseDeviceResources();
    m_hwndRt.Reset();
    m_rt.Reset();
}

RECT Sidebar::ItemScreenRect(int idx) const {
    RECT out{};
    if (!m_hwnd || idx < 0 || idx >= static_cast<int>(m_items.size())) return out;
    RECT client{};
    GetClientRect(m_hwnd, &client);
    const int y = static_cast<int>(YStart()) + idx * ItemHeight();
    POINT tl{0, y};
    POINT br{client.right, y + ItemHeight()};
    ClientToScreen(m_hwnd, &tl);
    ClientToScreen(m_hwnd, &br);
    out.left   = tl.x;
    out.top    = tl.y;
    out.right  = br.x;
    out.bottom = br.y;
    return out;
}

void Sidebar::SelectAndNotify(int idx) {
    if (idx < 0 || idx >= static_cast<int>(m_items.size())) return;
    const auto alive = m_windowAlive;
    Select(idx);
    if (m_parent && m_hwnd) {
        const WORD ctrlId = static_cast<WORD>(GetWindowLongPtrW(m_hwnd, GWLP_ID));
        HWND h = m_hwnd;
        HWND p = m_parent;
        SendMessageW(p, WM_COMMAND, MAKEWPARAM(ctrlId, static_cast<WORD>(idx)),
                     reinterpret_cast<LPARAM>(h));
        if (alive && !*alive) return;
    }
}

// ── Accessors ───────────────────────────────────────────────
int Sidebar::ScaledWidth() const {
    int full = Dpi::Scale(BASE_WIDTH, m_dpi);
    return static_cast<int>(full * m_widthFactor);
}
HWND Sidebar::Handle() const { return m_hwnd; }
int  Sidebar::Selected() const { return m_selected; }
int  Sidebar::SelectedId() const { return ItemId(m_selected); }
int  Sidebar::ItemCount() const { return static_cast<int>(m_items.size()); }
std::wstring Sidebar::ItemLabel(int idx) const {
    if (idx < 0 || idx >= static_cast<int>(m_items.size())) return {};
    return m_items[static_cast<size_t>(idx)].label;
}
int Sidebar::ItemId(int idx) const {
    if (idx < 0 || idx >= static_cast<int>(m_items.size())) return -1;
    return m_items[static_cast<size_t>(idx)].id;
}
void Sidebar::SetReorderEnabled(bool enabled) { m_reorderEnabled = enabled; }
void Sidebar::SetShowSelectionIndicator(bool show) {
    m_showSelectionIndicator = show;
    Repaint();
}

void Sidebar::SetItems(const std::vector<SidebarEntry>& items) {
    AnimationManager::Instance().CancelOwner(this);
    m_selAnimId      = 0;
    m_collapseAnimId = 0;

    m_items = items;
    const size_t n = m_items.size();
    m_badgeCounts.assign(n, 0);
    m_searchVisible.assign(n, true);
    m_iconBitmaps.assign(n, nullptr);
    m_accentIconBitmaps.assign(n, nullptr);
    m_hoverAlpha.assign(n, 0.0f);
    m_hoverAnimId.assign(n, 0);
    m_iconScale.assign(n, 1.0f);
    m_enterAlpha.assign(n, m_entered ? 1.0f : 0.0f);

    if (n == 0) {
        m_selected = -1;
        m_focused  = -1;
    } else {
        if (m_selected < 0 || m_selected >= static_cast<int>(n)) {
            m_selected = 0;
        }
        if (m_focused >= static_cast<int>(n)) {
            m_focused = m_selected;
        }
    }
    m_hovered    = -1;
    m_pressed    = -1;
    m_dragging   = false;
    m_dragSrc    = -1;
    m_dragTarget = -1;
    m_cachedIconSize = 0;
    if (m_selected >= 0) {
        m_selectionY = ItemYCenter(m_selected);
        m_selectionTargetY = m_selectionY;
    }
    if (m_searchLen > 0) {
        ApplyFilter();
    } else {
        Repaint();
    }
}

void Sidebar::Select(int idx, bool notify) {
    const int n = static_cast<int>(m_items.size());
    if (idx < 0 || idx >= n) return;
    if (idx != m_selected) {
        const auto alive = m_windowAlive;
        AnimateSelection(idx);
        m_selected = idx;
        if (m_focused >= 0) {
            m_focused = idx;
        }
        if (notify && m_parent && m_hwnd) {
            SendMessageW(m_parent, WM_COMMAND,
                MAKEWPARAM(GetDlgCtrlID(m_hwnd), m_selected),
                reinterpret_cast<LPARAM>(m_hwnd));
            if (alive && !*alive) return;
        }
        Repaint();
    }
}
int  Sidebar::ItemHeight() const { return Dpi::Scale(BASE_ITEM_HEIGHT, m_dpi); }
int  Sidebar::PaddingX() const { return Dpi::Scale(BASE_PADDING_X, m_dpi); }
int  Sidebar::IconSize() const { return Dpi::Scale(BASE_ICON_SIZE, m_dpi); }

float Sidebar::YStart() const {
    return Dpi::ScaleF(m_showSelectionIndicator ? 8.0f : 44.0f, m_dpi);
}
float Sidebar::ItemYCenter(int idx) const {
    return YStart() + idx * static_cast<float>(ItemHeight()) +
           static_cast<float>(ItemHeight()) * 0.5f;
}

bool  Sidebar::IsCollapsed() const { return m_collapsed; }
int   Sidebar::TargetWidth() const { return ScaledWidth(); }

void Sidebar::SetBadge(int idx, int count) {
    if (idx >= 0 && idx < static_cast<int>(m_badgeCounts.size())) {
        m_badgeCounts[static_cast<size_t>(idx)] = count;
        Repaint();
    }
}
int Sidebar::Badge(int idx) const {
    return (idx >= 0 && idx < static_cast<int>(m_badgeCounts.size()))
        ? m_badgeCounts[static_cast<size_t>(idx)] : 0;
}

int Sidebar::IndexOfId(int id) const {
    for (int i = 0; i < static_cast<int>(m_items.size()); ++i) {
        if (m_items[static_cast<size_t>(i)].id == id) return i;
    }
    return -1;
}

std::string Sidebar::ItemIconName(int idx) const {
    return (idx >= 0 && idx < static_cast<int>(m_items.size()))
        ? m_items[static_cast<size_t>(idx)].iconName : std::string();
}

void Sidebar::SetBadgeById(int id, int count) {
    const int idx = IndexOfId(id);
    if (idx >= 0) {
        SetBadge(idx, count);
    }
}

int Sidebar::BadgeById(int id) const {
    const int idx = IndexOfId(id);
    return (idx >= 0) ? Badge(idx) : 0;
}

bool Sidebar::MoveItem(int fromIdx, int delta) {
    if (!m_reorderEnabled || delta == 0) return false;
    const int n = static_cast<int>(m_items.size());
    if (fromIdx < 0 || fromIdx >= n) return false;
    const int toIdx = fromIdx + delta;
    if (toIdx < 0 || toIdx >= n) return false;

    const auto a = static_cast<size_t>(fromIdx);
    const auto b = static_cast<size_t>(toIdx);
    std::swap(m_items[a], m_items[b]);
    std::swap(m_badgeCounts[a], m_badgeCounts[b]);
    std::swap(m_hoverAlpha[a], m_hoverAlpha[b]);
    std::swap(m_iconScale[a], m_iconScale[b]);
    std::swap(m_enterAlpha[a], m_enterAlpha[b]);
    {
        const bool tmp = m_searchVisible[a];
        m_searchVisible[a] = m_searchVisible[b];
        m_searchVisible[b] = tmp;
    }
    if (a < m_iconBitmaps.size() && b < m_iconBitmaps.size()) {
        std::swap(m_iconBitmaps[a], m_iconBitmaps[b]);
    }
    if (a < m_accentIconBitmaps.size() && b < m_accentIconBitmaps.size()) {
        std::swap(m_accentIconBitmaps[a], m_accentIconBitmaps[b]);
    }

    if (m_selected == fromIdx) {
        m_selected = toIdx;
    } else if (m_selected == toIdx) {
        m_selected = fromIdx;
    }
    if (m_focused == fromIdx) {
        m_focused = toIdx;
    } else if (m_focused == toIdx) {
        m_focused = fromIdx;
    }

    if (m_selected >= 0 && m_selected < n) {
        m_selectionY = ItemYCenter(m_selected);
        m_selectionTargetY = m_selectionY;
    }
    Repaint();
    return true;
}

ID2D1SolidColorBrush* Sidebar::EnsureBrush() {
    if (!m_rt) return nullptr;
    if (m_brushTarget != m_rt.Get() || !m_solidBrush) {
        m_solidBrush.Reset();
        m_brushTarget = nullptr;
        ComPtr<ID2D1SolidColorBrush> br;
        if (SUCCEEDED(m_rt->CreateSolidColorBrush(D2D1::ColorF(0, 0), &br)) && br) {
            m_solidBrush = std::move(br);
            m_brushTarget = m_rt.Get();
            ++m_brushCreateCount;
        }
    }
    return m_solidBrush.Get();
}

void Sidebar::ApplyFilter() {
    const int n = static_cast<int>(m_items.size());
    for (int i = 0; i < n; i++) {
        if (m_searchLen == 0) {
            m_searchVisible[static_cast<size_t>(i)] = true;
            continue;
        }
        // Case-insensitive substring match
        wchar_t lower[64];
        const wchar_t* label = m_items[static_cast<size_t>(i)].label.c_str();
        int len = static_cast<int>(wcslen(label));
        for (int j = 0; j < len && j < 63; j++) lower[j] = towlower(label[j]);
        lower[(std::min)(len, 63)] = 0;

        wchar_t query[64];
        for (int j = 0; j < m_searchLen && j < 63; j++) query[j] = towlower(m_searchText[j]);
        query[(std::min)(m_searchLen, 63)] = 0;

        m_searchVisible[static_cast<size_t>(i)] = wcsstr(lower, query) != nullptr;
    }
    Repaint();
}

// ── Create ──────────────────────────────────────────────────
void Sidebar::Create(HWND parent, HINSTANCE hInst, int id) {
    if (m_hwnd && IsWindow(m_hwnd)) {
        // Route replacement through normal WM_NCDESTROY teardown (disconnects UIA,
        // cancels animations, destroys tooltip, releases device resources, invalidates token).
        DestroyWindow(m_hwnd);
    } else if (m_windowAlive) {
        *m_windowAlive = false;
    }
    m_windowAlive = std::make_shared<bool>(true);
    m_parent = parent;

    const size_t n = m_items.size();
    m_hoverAlpha.assign(n, 0.0f);
    m_hoverAnimId.assign(n, 0);
    m_iconScale.assign(n, 1.0f);
    m_enterAlpha.assign(n, 0.0f);

    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc   = SidebarProc;
    wc.hInstance     = hInst;
    wc.hCursor       = LoadCursorW(nullptr, IDC_HAND);
    wc.lpszClassName = L"ResoluteSidebar";
    RegisterClassExW(&wc);

    m_hwnd = CreateWindowExW(
        0, L"ResoluteSidebar", nullptr,
        WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_TABSTOP,
        0, 0, BASE_WIDTH, 400,
        parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
        hInst, this
    );

    m_dpi = Dpi::Get(m_hwnd);
    m_selectionY = ItemYCenter(m_selected);
    m_selectionTargetY = m_selectionY;
    CreateRenderTarget();

    // Tooltip for icon-only (collapsed) mode
    m_tooltip = CreateWindowExW(
        WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
        WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
        0, 0, 0, 0, m_hwnd, nullptr, hInst, nullptr);
    if (m_tooltip) {
        SendMessageW(m_tooltip, TTM_ACTIVATE, TRUE, 0);
        SendMessageW(m_tooltip, TTM_SETMAXTIPWIDTH, 0, 300);
        // Add internal padding so rounded corners don't clip content
        RECT margins = {6, 4, 6, 4};
        SendMessageW(m_tooltip, TTM_SETMARGIN, 0, reinterpret_cast<LPARAM>(&margins));
        // Single tracked tool for manual show/hide
        TTTOOLINFOW ti{};
        ti.cbSize   = kToolInfoV2Size;
        ti.uFlags   = TTF_TRACK | TTF_ABSOLUTE;
        ti.hwnd     = m_hwnd;
        ti.uId      = 0;
        ti.lpszText = const_cast<wchar_t*>(L"");
        RECT rc; GetClientRect(m_hwnd, &rc);
        ti.rect     = rc;
        SendMessageW(m_tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
    }

    // Trigger staggered entry animation
    AnimateEnter();
}

void Sidebar::Resize(int x, int y, int w, int h) {
    MoveWindow(m_hwnd, x, y, w, h, TRUE);
    if (m_hwndRt) m_hwndRt->Resize(D2D1::SizeU(w, h));
}

void Sidebar::Repaint() { InvalidateRect(m_hwnd, nullptr, FALSE); }

void Sidebar::UpdateDpi(int dpi) {
    m_dpi = dpi;
    m_cachedIconSize = 0;
    m_selectionY = ItemYCenter(m_selected);
    m_selectionTargetY = m_selectionY;
    Repaint();
}

// ── Collapse/Expand ─────────────────────────────────────────
void Sidebar::SetCollapsed(bool collapsed) {
    if (m_collapsed == collapsed) return;
    AnimateCollapse(collapsed);
}

void Sidebar::ToggleCollapsed() {
    SetCollapsed(!m_collapsed);
}

// ── D2D Setup ───────────────────────────────────────────────
void Sidebar::CreateRenderTarget() {
    m_hwndRt = RenderContext::CreateHwndTarget(m_hwnd);
    m_rt     = m_hwndRt;
    m_cachedIconSize = 0;
}

void Sidebar::RebuildIconCache() {
    if (!m_rt) return;
    int displaySz = IconSize();
    uint32_t color = Theme::IconColor();
    uint32_t selectedColor = Theme::SelectedIconColor();
    uint64_t paletteGen = Theme::PaletteGeneration();

    bool needsRebuild = (displaySz != m_cachedIconSize) ||
                        (color != m_cachedIconColor) ||
                        (selectedColor != m_cachedAccentColor) ||
                        (paletteGen != m_cachedPaletteGen);
    if (!needsRebuild) return;

    const size_t n = m_items.size();
    if (m_iconBitmaps.size() != n) m_iconBitmaps.assign(n, nullptr);
    if (m_accentIconBitmaps.size() != n) m_accentIconBitmaps.assign(n, nullptr);
    for (size_t i = 0; i < n; i++) {
        const char* iconName = m_items[i].iconName.c_str();
        // Normal icons — render at exact display size (1:1 pixel mapping)
        m_iconBitmaps[i].Reset();
        auto* rgba = LucideIcons::Render(LucideIcons::Resolve(iconName), displaySz, color);
        if (rgba) {
            m_iconBitmaps[i] = RenderContext::CreateBitmapFromRGBA(
                m_rt.Get(), rgba, displaySz, displaySz);
            LucideIcons::Free(rgba);
        }
        // Selected icons (white in dark, dark in light)
        m_accentIconBitmaps[i].Reset();
        rgba = LucideIcons::Render(LucideIcons::Resolve(iconName), displaySz, selectedColor);
        if (rgba) {
            m_accentIconBitmaps[i] = RenderContext::CreateBitmapFromRGBA(
                m_rt.Get(), rgba, displaySz, displaySz);
            LucideIcons::Free(rgba);
        }
    }
    m_cachedIconSize = displaySz;
    m_cachedIconColor = color;
    m_cachedAccentColor = selectedColor;
    m_cachedPaletteGen = paletteGen;
}

// ── Animation Triggers ──────────────────────────────────────

void Sidebar::AnimateSelection(int newIdx) {
    auto& mgr = AnimationManager::Instance();
    if (m_selAnimId) {
        mgr.Cancel(m_selAnimId);
        m_selAnimId = 0;
    }

    float fromY = m_selectionY;
    float toY   = ItemYCenter(newIdx);
    m_selectionTargetY = toY;

    if (IsReducedMotion()) {
        m_selectionY = toY;
        Repaint();
        return;
    }

    m_selAnimId = mgr.AnimateFor(this, fromY, toY, 250.0f, ease::OutCubic,
        [this](float v, const Animation&) {
            m_selectionY = v;
            Repaint();
        },
        [this]() { m_selAnimId = 0; }
    );
}

void Sidebar::AnimateHover(int idx, bool entering) {
    if (idx < 0 || idx >= static_cast<int>(m_hoverAlpha.size())) return;
    auto& mgr = AnimationManager::Instance();
    if (m_hoverAnimId[static_cast<size_t>(idx)]) mgr.Cancel(m_hoverAnimId[static_cast<size_t>(idx)]);

    float from = m_hoverAlpha[static_cast<size_t>(idx)];
    float to   = entering ? 1.0f : 0.0f;

    m_hoverAnimId[static_cast<size_t>(idx)] = mgr.AnimateFor(this, from, to, 120.0f, ease::OutQuad,
        [this, idx](float v, const Animation&) {
            if (idx < static_cast<int>(m_hoverAlpha.size())) {
                m_hoverAlpha[static_cast<size_t>(idx)] = v;
                Repaint();
            }
        },
        [this, idx]() {
            if (idx < static_cast<int>(m_hoverAnimId.size())) {
                m_hoverAnimId[static_cast<size_t>(idx)] = 0;
            }
        }
    );
}

void Sidebar::AnimateIconPulse(int idx) {
    if (idx < 0 || idx >= static_cast<int>(m_iconScale.size())) return;
    auto& mgr = AnimationManager::Instance();

    // Opacity pulse: briefly brighten then settle back
    // (no scaling — scaling a bitmap always blurs)
    mgr.AnimateFor(this, 1.0f, 1.3f, 100.0f, ease::OutQuad,
        [this, idx](float v, const Animation&) {
            if (idx < static_cast<int>(m_iconScale.size())) {
                m_iconScale[static_cast<size_t>(idx)] = v;  // repurposed as brightness
                Repaint();
            }
        },
        [this, idx]() {
            if (idx < static_cast<int>(m_iconScale.size())) {
                AnimationManager::Instance().AnimateFor(this,
                    m_iconScale[static_cast<size_t>(idx)], 1.0f, 200.0f, ease::OutQuad,
                    [this, idx](float v, const Animation&) {
                        if (idx < static_cast<int>(m_iconScale.size())) {
                            m_iconScale[static_cast<size_t>(idx)] = v;
                            Repaint();
                        }
                    });
            }
        }
    );
}

void Sidebar::AnimateEnter() {
    if (m_entered) return;
    m_entered = true;

    const int n = static_cast<int>(m_items.size());
    if (n <= 0) return;
    auto& mgr = AnimationManager::Instance();
    mgr.AnimateStaggeredFor(this, n, 0.0f, 1.0f, 250.0f, 30.0f,
        ease::OutQuart,
        [this](int i, float v) {
            if (i >= 0 && i < static_cast<int>(m_enterAlpha.size())) {
                m_enterAlpha[static_cast<size_t>(i)] = v;
                Repaint();
            }
        }
    );
}


void Sidebar::AnimateCollapse(bool collapse) {
    auto& mgr = AnimationManager::Instance();
    if (m_collapseAnimId) mgr.Cancel(m_collapseAnimId);

    m_collapsed = collapse;
    m_chevronHovered = false;  // reset hover state
    float from = m_widthFactor;
    float iconOnlyRatio = static_cast<float>(Dpi::Scale(BASE_ICON_SIZE + BASE_PADDING_X * 2, m_dpi))
                        / static_cast<float>(Dpi::Scale(BASE_WIDTH, m_dpi));
    float to = collapse ? iconOnlyRatio : 1.0f;

    m_collapseAnimId = mgr.AnimateFor(this, from, to, 250.0f, ease::OutCubic,
        [this](float v, const Animation&) {
            m_widthFactor = v;
            SendMessageW(m_parent, WM_SIZE, 0, 0);
        },
        [this]() { m_collapseAnimId = 0; }
    );
}

// ── Paint ───────────────────────────────────────────────────
void Sidebar::OnPaint() {
    if (!m_rt) { CreateRenderTarget(); if (!m_rt) return; }
    RebuildIconCache();

    auto& c = Theme::Colors();
    int itemH   = ItemHeight();
    int padX    = PaddingX();
    int iconSz  = IconSize();

    m_rt->BeginDraw();
    m_rt->Clear(ToD2DColor(c.surface));

    auto size = m_rt->GetSize();

    // Single cached solid brush reused across frames via SetColor() (Audit #25)
    ID2D1SolidColorBrush* br = EnsureBrush();
    if (!br) {
        m_paintHr = E_FAIL;
        m_rt->EndDraw();
        return;
    }

    // Right border
    br->SetColor(ToD2DColor(c.border));
    m_rt->DrawLine(
        D2D1::Point2F(size.width - 0.5f, 0),
        D2D1::Point2F(size.width - 0.5f, size.height),
        br, 1.0f
    );

    // Header text + collapse chevron (standalone launcher sidebar only; omitted in ToolWindow per DESIGN.md §16)
    if (!m_showSelectionIndicator && m_widthFactor > 0.6f) {
        float textAlpha = (m_widthFactor - 0.6f) / 0.4f;
        auto headerColor = ToD2DColor(c.textSecondary);
        headerColor.a = textAlpha;
        br->SetColor(headerColor);
        float headerTop = Dpi::ScaleF(14.0f, m_dpi);
        float headerW = size.width - static_cast<float>(padX) * 2 - Dpi::ScaleF(24.0f, m_dpi);
        float headerH = Dpi::ScaleF(20.0f, m_dpi);
        auto headerLayout = Typography::Layout(
            L"CATEGORIES", 10,
            TypeStyle::Caption, FontWeight::SemiBold,
            headerW, headerH, m_dpi);
        if (headerLayout) {
            m_rt->DrawTextLayout(
                D2D1::Point2F(static_cast<float>(padX), headerTop),
                headerLayout.Get(), br);
        }
    }

    // Collapse/expand button (standalone launcher sidebar only; ToolWindow auto-collapses at 600 DIPs)
    if (!m_showSelectionIndicator) {
        float iconSzF = Dpi::ScaleF(14.0f, m_dpi);
        float headerTop = Dpi::ScaleF(14.0f, m_dpi);
        float headerH = Dpi::ScaleF(20.0f, m_dpi);
        float chevX, chevY;
        const char* chevIcon;

        if (m_widthFactor > 0.6f) {
            // Expanded: right side of header
            chevX = size.width - static_cast<float>(padX) - iconSzF;
            chevIcon = "chevron-left";
        } else {
            // Collapsed: centered
            chevX = (size.width - iconSzF) * 0.5f;
            chevIcon = "chevron-right";
        }
        chevY = headerTop + (headerH - iconSzF) * 0.5f;

        // Hover highlight
        if (m_chevronHovered) {
            float pad = Dpi::ScaleF(4.0f, m_dpi);
            D2D1_RECT_F hoverRc = D2D1::RectF(
                chevX - pad, chevY - pad,
                chevX + iconSzF + pad, chevY + iconSzF + pad);
            br->SetColor(ToD2DColor(c.surfaceHover));
            m_rt->FillRoundedRectangle(
                D2D1::RoundedRect(hoverRc, 4.0f, 4.0f), br);
        }

        D2D1_RECT_F chevIconRc = D2D1::RectF(chevX, chevY, chevX + iconSzF, chevY + iconSzF);
        // The theme's icon colour at full strength: the hardcoded grey at
        // 0.7 alpha measured 2.75:1 against the DESIGN.md floor on the
        // D00 T02 section 12 captures (2026-11-09).
        RenderContext::DrawSvgIcon(m_rt.Get(), chevIcon, chevIconRc, Theme::IconColor(), 1.0f);
    }

    auto itemFmt = Typography::Format(TypeStyle::Body, FontWeight::Regular, m_dpi);

    float yStart = YStart();
    float margin = Dpi::ScaleF(4.0f, m_dpi);
    float inflate = Dpi::ScaleF(2.0f, m_dpi);
    float gap = Dpi::ScaleF(8.0f, m_dpi);

    float contentLeft = margin;
    const int itemCount = static_cast<int>(m_items.size());

    // Selected item background + accent-tinted border centered on animated m_selectionY (Audit #24).
    // At rest m_selectionY == ItemYCenter(m_selected), matching settled goldens pixel-for-pixel.
    if (m_selected >= 0 && m_selected < itemCount &&
        m_searchVisible[static_cast<size_t>(m_selected)] &&
        m_enterAlpha[static_cast<size_t>(m_selected)] > 0.0f &&
        !(m_dragging && m_selected == m_dragSrc)) {
        const float selAlpha = m_enterAlpha[static_cast<size_t>(m_selected)];
        const float selTop = m_selectionY - static_cast<float>(itemH) * 0.5f;
        const float selBot = selTop + static_cast<float>(itemH);
        const D2D1_RECT_F selRc = D2D1::RectF(
            contentLeft, selTop + inflate,
            size.width - margin - 2, selBot - inflate);
        br->SetColor(ToD2DColor(c.accentSubtle, selAlpha));
        m_rt->FillRoundedRectangle(D2D1::RoundedRect(selRc, 4.0f, 4.0f), br);
        if (!m_showSelectionIndicator) {
            br->SetColor(ToD2DColor(c.accent, 0.45f * selAlpha));
            m_rt->DrawRoundedRectangle(D2D1::RoundedRect(selRc, 4.0f, 4.0f), br, 1.0f);
        }
    }

    // ── Items ───────────────────────────────────────────────
    int visIdx = 0;  // visible item counter for layout
    for (int i = 0; i < itemCount; i++) {
        if (!m_searchVisible[i]) continue;
        float alpha = m_enterAlpha[i];
        if (alpha <= 0.0f) { visIdx++; continue; }

        float top = yStart + visIdx * static_cast<float>(itemH);
        float bot = top + static_cast<float>(itemH);
        D2D1_RECT_F itemRc = D2D1::RectF(contentLeft, top + inflate,
                                           size.width - margin - 2, bot - inflate);

        bool isSelected = (i == m_selected);
        bool isPressed  = (i == m_pressed);
        bool isDragItem = (m_dragging && i == m_dragSrc);

        // Skip dragged item in normal rendering (drawn as ghost later)
        if (isDragItem) continue;

        // Hover background (shows on non-selected items; selected item already shows accentSubtle pill)
        if (!isSelected && m_hoverAlpha[i] > 0.001f) {
            auto hoverColor = ToD2DColor(c.surfaceHover);
            hoverColor.a = m_hoverAlpha[i] * alpha;
            br->SetColor(hoverColor);
            m_rt->FillRoundedRectangle(
                D2D1::RoundedRect(itemRc, 4.0f, 4.0f), br);

            // Contrast border on hover (system border in high contrast; subtle contrast tint otherwise)
            D2D1_COLOR_F hoverBorderColor = Theme::IsHighContrast()
                ? ToD2DColor(c.border, m_hoverAlpha[i] * alpha)
                : (Theme::IsDark()
                    ? D2D1::ColorF(1.0f, 1.0f, 1.0f, m_hoverAlpha[i] * 0.15f * alpha)
                    : D2D1::ColorF(0.0f, 0.0f, 0.0f, m_hoverAlpha[i] * 0.15f * alpha));
            br->SetColor(hoverBorderColor);
            D2D1_RECT_F hoverBorderRc = Theme::IsHighContrast()
                ? D2D1::RectF(
                    std::floor(itemRc.left) + 0.5f, std::floor(itemRc.top) + 0.5f,
                    std::ceil(itemRc.right) - 0.5f, std::ceil(itemRc.bottom) - 0.5f)
                : itemRc;
            m_rt->DrawRoundedRectangle(
                D2D1::RoundedRect(hoverBorderRc, 4.0f, 4.0f),
                br, 1.0f);
        }

        // ── Active State Depth (darker on mousedown press) ──────
        if (isPressed) {
            br->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.15f * alpha));
            m_rt->FillRoundedRectangle(
                D2D1::RoundedRect(itemRc, 4.0f, 4.0f), br);
        }

        // Icon (center horizontally when collapsed, pad when expanded)
        float fIconSz = static_cast<float>(iconSz);
        float iconX;
        if (m_widthFactor < 0.8f) {
            // Collapsed: center icon within content area (margin to size.width - margin - 2)
            float contentMid = (contentLeft + size.width - margin - 2.0f) * 0.5f;
            iconX = contentMid - fIconSz * 0.5f;
        } else {
            iconX = itemRc.left + static_cast<float>(padX);
        }
        float iconY = (top + bot - fIconSz) * 0.5f;

        uint32_t iconColor = isSelected ? Theme::SelectedIconColor() : Theme::IconColor();

        // m_iconScale repurposed as brightness (1.0 = normal, >1 = bright)
        float brightness = m_iconScale[i];
        float baseOpacity = isSelected ? 1.0f : 0.7f;
        float iconOpacity = (baseOpacity * brightness * alpha);
        if (iconOpacity > 1.0f) iconOpacity = 1.0f;

        D2D1_RECT_F iconRc = D2D1::RectF(
            iconX, iconY, iconX + fIconSz, iconY + fIconSz);

        // Try native D2D SVG rendering, fall back to bitmap
        if (!RenderContext::DrawSvgIcon(m_rt.Get(), m_items[static_cast<size_t>(i)].iconName.c_str(),
                                         iconRc, iconColor, iconOpacity)) {
            // Bitmap fallback
            auto& bmp = isSelected ? m_accentIconBitmaps[static_cast<size_t>(i)] : m_iconBitmaps[static_cast<size_t>(i)];
            if (bmp) {
                m_rt->DrawBitmap(bmp.Get(), iconRc, iconOpacity);
            }
        }

        // Label (fade with enter alpha, hide when collapsed)
        if (m_widthFactor > 0.6f) {
            float labelAlpha = alpha * ((m_widthFactor - 0.6f) / 0.4f);

            D2D1_COLOR_F textColor = ToD2DColor(
                isSelected ? Theme::SelectedTextColor() : c.text, labelAlpha);
            br->SetColor(textColor);

            float labelX = iconX + static_cast<float>(iconSz) + gap;
            D2D1_RECT_F labelRc = D2D1::RectF(labelX, top, size.width - margin - padX, bot);
            const auto& itemLbl = m_items[static_cast<size_t>(i)].label;
            m_rt->DrawText(itemLbl.c_str(),
                static_cast<UINT32>(itemLbl.size()),
                itemFmt.Get(), labelRc, br);

            // Badge pill (right-aligned)
            if (m_badgeCounts[i] > 0) {
                IDWriteFactory* dwrite = s_badgeDWriteFactoryHook
                    ? s_badgeDWriteFactoryHook()
                    : RenderContext::DWrite();
                auto badgeFmt = s_badgeTextFormatHook
                    ? s_badgeTextFormatHook(m_dpi)
                    : Typography::Format(TypeStyle::Caption, FontWeight::Medium, m_dpi);
                if (dwrite && badgeFmt) {
                    wchar_t badge[16];
                    int badgeLen = swprintf(badge, 16, L"%d", m_badgeCounts[i]);

                    float pillH = Dpi::ScaleF(18.0f, m_dpi);
                    float pillPadX = Dpi::ScaleF(6.0f, m_dpi);
                    float pillMinW = Dpi::ScaleF(22.0f, m_dpi);
                    float pillR = pillH * 0.5f;

                    // Measure badge text width
                    ComPtr<IDWriteTextLayout> badgeLayout;
                    dwrite->CreateTextLayout(
                        badge, badgeLen, badgeFmt.Get(), 100.0f, pillH, &badgeLayout);
                    DWRITE_TEXT_METRICS badgeMetrics{};
                    if (badgeLayout) badgeLayout->GetMetrics(&badgeMetrics);
                    float textW = badgeMetrics.width;
                    float pillW = (std::max)(pillMinW, textW + pillPadX * 2);

                    float pillRight = size.width - margin - Dpi::ScaleF(10.0f, m_dpi);
                    float pillLeft = pillRight - pillW;
                    float pillTop = (top + bot - pillH) * 0.5f;

                    D2D1_RECT_F pillRc = D2D1::RectF(pillLeft, pillTop, pillRight, pillTop + pillH);

                    // Background: subtle accent-tinted pill
                    auto pillBg = ToD2DColor(c.accent);
                    pillBg.a = 0.15f * labelAlpha;
                    br->SetColor(pillBg);
                    const D2D1_ROUNDED_RECT pillRounded = D2D1::RoundedRect(pillRc, pillR, pillR);
                    m_rt->FillRoundedRectangle(pillRounded, br);

                    // Text: contrast-safe accent color (>= 4.5:1 on actual row + tinted pill ground)
                    COLORREF rowBg = c.surface;
                    if (!isSelected && m_hoverAlpha[i] > 0.001f) {
                        rowBg = Theme::BlendOver(c.surfaceHover, rowBg, m_hoverAlpha[i] * alpha);
                    }
                    if (isSelected) {
                        rowBg = Theme::BlendOver(c.accentSubtle, rowBg, alpha);
                    }
                    if (isPressed) {
                        rowBg = Theme::BlendOver(c.scrim, rowBg, 0.15f * alpha);
                    }
                    COLORREF pillGround = Theme::BlendOver(c.accent, rowBg, 0.15f * labelAlpha);
                    auto pillTextColor = ToD2DColor(Theme::EnsureContrast(c.accent, pillGround, 4.5f));
                    pillTextColor.a = labelAlpha;
                    br->SetColor(pillTextColor);
                    D2D1_RECT_F pillTextRc = D2D1::RectF(
                        pillLeft, pillTop, pillRight, pillTop + pillH);
                    badgeFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                    badgeFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    m_rt->DrawText(badge, badgeLen, badgeFmt.Get(),
                        pillTextRc, br);
                }
            }
        }
        visIdx++;
    }



    // ── Sliding Accent Selection Indicator (ToolWindow / DESIGN.md §16) ──
    if (m_showSelectionIndicator && m_selected >= 0 && m_selected < itemCount) {
        const float barW = Dpi::ScaleF(3.0f, m_dpi);
        const float barH = static_cast<float>(itemH) * 0.5f;
        const float barTop = m_selectionY - barH * 0.5f;
        const float barLeft = contentLeft;
        const COLORREF indCol = Theme::IsHighContrast()
            ? c.accent
            : Theme::EnsureContrast(c.accent, c.surface, 3.0f);
        br->SetColor(ToD2DColor(indCol));
        const float barR = barW * 0.5f;
        const D2D1_ROUNDED_RECT barRounded = D2D1::RoundedRect(
            D2D1::RectF(barLeft, barTop, barLeft + barW, barTop + barH), barR, barR);
        m_rt->FillRoundedRectangle(barRounded, br);
    }

    // ── Focus Ring (keyboard navigation only, not on click) ──
    if (m_kbFocus && m_focused >= 0 && m_focused < itemCount
        && m_focused != m_selected) {
        float focusTop = yStart + m_focused * static_cast<float>(itemH);
        float focusBotF = focusTop + static_cast<float>(itemH);
        float focusOffset = Dpi::ScaleF(1.0f, m_dpi);
        D2D1_RECT_F focusRc = D2D1::RectF(
            contentLeft - focusOffset, focusTop + inflate - focusOffset,
            size.width - margin - 2 + focusOffset, focusBotF - inflate + focusOffset);

        // Contrast-safe accent ring (>= 3:1 against sidebar surface/hover ground)
        COLORREF focusBg = c.surface;
        if (m_hoverAlpha[m_focused] > 0.001f) {
            focusBg = Theme::BlendOver(c.surfaceHover, focusBg, m_hoverAlpha[m_focused]);
        }
        auto focusColor = ToD2DColor(Theme::EnsureContrast(c.accent, focusBg, 3.0f));
        focusColor.a = 1.0f;
        br->SetColor(focusColor);
        float focusStroke = Dpi::ScaleF(2.0f, m_dpi);
        m_rt->DrawRoundedRectangle(
            D2D1::RoundedRect(focusRc, 5.0f, 5.0f),
            br, focusStroke);
    }

    // ── Drag Ghost Preview ──────────────────────────────────
    if (m_dragging && m_dragSrc >= 0 && m_dragSrc < itemCount) {
        float ghostTop = m_dragY - m_dragOffsetY;
        float ghostBot = ghostTop + static_cast<float>(itemH);
        D2D1_RECT_F ghostRc = D2D1::RectF(
            contentLeft, ghostTop + inflate,
            size.width - margin - 2, ghostBot - inflate);

        // Ghost background
        D2D1_COLOR_F ghostBg = ToD2DColor(c.surfaceHover);
        ghostBg.a = 0.7f;
        br->SetColor(ghostBg);
        m_rt->FillRoundedRectangle(
            D2D1::RoundedRect(ghostRc, 4.0f, 4.0f), br);

        // Ghost outline
        auto ghostBorder = ToD2DColor(c.accent);
        ghostBorder.a = 0.4f;
        br->SetColor(ghostBorder);
        m_rt->DrawRoundedRectangle(
            D2D1::RoundedRect(ghostRc, 4.0f, 4.0f),
            br, 1.0f);

        // Ghost icon
        int di = m_dragSrc;
        float fIconSz = static_cast<float>(iconSz);
        float gIconX = ghostRc.left + static_cast<float>(padX);
        float gIconY = (ghostTop + ghostBot - fIconSz) * 0.5f;
        D2D1_RECT_F gIconRc = D2D1::RectF(gIconX, gIconY, gIconX + fIconSz, gIconY + fIconSz);

        uint32_t ghostIconColor = (di == m_selected)
            ? Theme::SelectedIconColor()
            : Theme::IconColor();

        if (!RenderContext::DrawSvgIcon(m_rt.Get(), m_items[static_cast<size_t>(di)].iconName.c_str(),
                                         gIconRc, ghostIconColor, 0.6f)) {
            auto& ghostBmp = (di == m_selected) ? m_accentIconBitmaps[di] : m_iconBitmaps[di];
            if (ghostBmp) {
                m_rt->DrawBitmap(ghostBmp.Get(), gIconRc, 0.6f);
            }
        }

        // Ghost label
        if (m_widthFactor > 0.6f) {
            auto ghostTextColor = ToD2DColor(c.text);
            ghostTextColor.a = 0.6f;
            br->SetColor(ghostTextColor);
            float gLabelX = ghostRc.left + static_cast<float>(padX) +
                            static_cast<float>(iconSz) + gap;
            D2D1_RECT_F gLabelRc = D2D1::RectF(gLabelX, ghostTop, size.width, ghostBot);
            const auto& ghostLbl = m_items[static_cast<size_t>(di)].label;
            m_rt->DrawText(ghostLbl.c_str(),
                static_cast<UINT32>(ghostLbl.size()),
                itemFmt.Get(), gLabelRc, br);
        }

        // Drop target indicator line
        if (m_dragTarget >= 0 && m_dragTarget < itemCount && m_dragTarget != m_dragSrc) {
            float lineY = yStart + m_dragTarget * static_cast<float>(itemH);
            br->SetColor(ToD2DColor(c.accent));
            m_rt->DrawLine(
                D2D1::Point2F(contentLeft, lineY),
                D2D1::Point2F(size.width - margin - 2, lineY),
                br, Dpi::ScaleF(2.0f, m_dpi));
        }
    }

    HRESULT hr = m_rt->EndDraw();
    m_paintHr = hr;
    // Only the window's own target is recreated here: an offscreen target
    // RenderTo lent is the caller's, and the window target stays intact
    // (panel round 4 of the D00 T02 §9 review).
    if (hr == D2DERR_RECREATE_TARGET && m_rt.Get() == static_cast<ID2D1RenderTarget*>(m_hwndRt.Get())) {
        ReleaseDeviceResources();
        m_rt.Reset();
        m_hwndRt.Reset();
    }


}

// ── Hit Test ────────────────────────────────────────────────
// Maps a Y coordinate to an item index, accounting for filtered items
int Sidebar::HitTest(int y) {
    int yStartI = static_cast<int>(YStart());
    if (y < yStartI) return -1;  // click is in header area
    int itemH  = ItemHeight();
    int slot = (y - yStartI) / itemH;

    int vis = 0;
    const int n = static_cast<int>(m_items.size());
    for (int i = 0; i < n; i++) {
        if (!m_searchVisible[i]) continue;
        if (vis == slot) return i;
        vis++;
    }
    return -1;
}

// ── Window Proc ─────────────────────────────────────────────
LRESULT CALLBACK Sidebar::SidebarProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    Sidebar* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<Sidebar*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
    } else {
        self = reinterpret_cast<Sidebar*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_NOTIFY: {
        auto* nmhdr = reinterpret_cast<NMHDR*>(lp);
        if (nmhdr->hwndFrom == self->m_tooltip && nmhdr->code == TTN_SHOW) {
            // Use DWM rounded corners (Windows 11+) — preserves the border
            constexpr DWORD DWMWA_WINDOW_CORNER_PREFERENCE_VAL = 33;
            DWORD pref = 3;  // DWMWCP_ROUNDSMALL (~4px corners)
            DwmSetWindowAttribute(self->m_tooltip,
                DWMWA_WINDOW_CORNER_PREFERENCE_VAL, &pref, sizeof(pref));
        }
        break;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        self->OnPaint();
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_SIZE:
        if (self->m_hwndRt) {
            RECT rc;
            GetClientRect(hwnd, &rc);
            self->m_hwndRt->Resize(D2D1::SizeU(rc.right, rc.bottom));
        }
        return 0;

    case WM_LBUTTONDOWN: {
        const auto alive = self->m_windowAlive;
        float clickX = static_cast<float>(GET_X_LPARAM(lp));
        float clickY = static_cast<float>(GET_Y_LPARAM(lp));

        // Chevron click detection (header area, works in both states)
        {
            float chevTop = Dpi::ScaleF(14.0f, self->m_dpi);
            float chevH = Dpi::ScaleF(20.0f, self->m_dpi);
            float iconSzF = Dpi::ScaleF(14.0f, self->m_dpi);
            float pad = Dpi::ScaleF(4.0f, self->m_dpi);
            RECT rc;
            GetClientRect(hwnd, &rc);
            float chevX;
            if (self->m_widthFactor > 0.6f) {
                chevX = static_cast<float>(rc.right) - Dpi::ScaleF(16.0f, self->m_dpi) - iconSzF;
            } else {
                chevX = (static_cast<float>(rc.right) - iconSzF) * 0.5f;
            }
            if (clickX >= chevX - pad && clickX <= chevX + iconSzF + pad &&
                clickY >= chevTop - pad && clickY <= chevTop + chevH + pad) {
                self->ToggleCollapsed();
                SendMessageW(self->m_parent, WM_SIZE, 0, 0);
                return 0;
            }
        }

        int idx = self->HitTest(static_cast<int>(clickY));

        if (idx >= 0) {
            // Active depth press
            self->m_pressed = idx;

            // Start drag tracking only when reordering is enabled
            if (self->m_reorderEnabled) {
                self->m_dragSrc = idx;
                self->m_dragY = clickY;
                float yStartF = self->YStart();
                self->m_dragOffsetY = clickY - (yStartF + idx * static_cast<float>(self->ItemHeight()));
            }

            SetCapture(hwnd);
            InvalidateRect(hwnd, nullptr, FALSE);
        }

        if (idx >= 0 && idx != self->m_selected) {
            self->AnimateSelection(idx);
            self->m_selected = idx;
            SendMessageW(self->m_parent, WM_COMMAND,
                MAKEWPARAM(GetDlgCtrlID(hwnd), idx),
                reinterpret_cast<LPARAM>(hwnd));
            if (!alive || !*alive) return 0;
        }

        // Set keyboard focus but don't show focus ring for mouse clicks
        SetFocus(hwnd);
        if (!alive || !*alive) return 0;
        self->m_kbFocus = false;  // mouse click, not keyboard nav
        self->m_focused = idx >= 0 ? idx : self->m_focused;
        return 0;
    }

    case WM_LBUTTONUP: {
        self->m_pressed = -1;

        if (self->m_reorderEnabled && self->m_dragging && self->m_dragSrc >= 0 && self->m_dragTarget >= 0
            && self->m_dragTarget != self->m_dragSrc) {
            int src = self->m_dragSrc;
            int dst = self->m_dragTarget;

            // Save the source item data
            SidebarEntry tmpItem = std::move(self->m_items[static_cast<size_t>(src)]);
            int tmpBadge = self->m_badgeCounts[src];
            bool tmpVis = self->m_searchVisible[src];
            auto tmpIcon = std::move(self->m_iconBitmaps[src]);
            auto tmpAccent = std::move(self->m_accentIconBitmaps[src]);

            // Shift elements
            if (src < dst) {
                for (int j = src; j < dst; j++) {
                    self->m_items[j] = self->m_items[j + 1];
                    self->m_badgeCounts[j] = self->m_badgeCounts[j + 1];
                    self->m_searchVisible[j] = self->m_searchVisible[j + 1];
                    self->m_iconBitmaps[j] = std::move(self->m_iconBitmaps[j + 1]);
                    self->m_accentIconBitmaps[j] = std::move(self->m_accentIconBitmaps[j + 1]);
                }
            } else {
                for (int j = src; j > dst; j--) {
                    self->m_items[j] = self->m_items[j - 1];
                    self->m_badgeCounts[j] = self->m_badgeCounts[j - 1];
                    self->m_searchVisible[j] = self->m_searchVisible[j - 1];
                    self->m_iconBitmaps[j] = std::move(self->m_iconBitmaps[j - 1]);
                    self->m_accentIconBitmaps[j] = std::move(self->m_accentIconBitmaps[j - 1]);
                }
            }
            self->m_items[static_cast<size_t>(dst)] = std::move(tmpItem);
            self->m_badgeCounts[dst] = tmpBadge;
            self->m_searchVisible[dst] = tmpVis;
            self->m_iconBitmaps[dst] = std::move(tmpIcon);
            self->m_accentIconBitmaps[dst] = std::move(tmpAccent);

            // Track selection to follow the moved item
            if (self->m_selected == src) {
                self->m_selected = dst;
            } else if (src < dst && self->m_selected > src && self->m_selected <= dst) {
                self->m_selected--;
            } else if (src > dst && self->m_selected >= dst && self->m_selected < src) {
                self->m_selected++;
            }
            self->m_selectionY = self->ItemYCenter(self->m_selected);
            self->m_selectionTargetY = self->m_selectionY;
        }

        if (self->m_dragging) {
            self->m_dragging = false;
            SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        }
        self->m_dragSrc = -1;
        self->m_dragTarget = -1;
        if (GetCapture() == hwnd) {
            ReleaseCapture();
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_CAPTURECHANGED:
        self->m_pressed    = -1;
        self->m_dragging   = false;
        self->m_dragSrc    = -1;
        self->m_dragTarget = -1;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_CANCELMODE:
        self->m_pressed    = -1;
        self->m_dragging   = false;
        self->m_dragSrc    = -1;
        self->m_dragTarget = -1;
        if (GetCapture() == hwnd) {
            ReleaseCapture();
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return DefWindowProcW(hwnd, msg, wp, lp);

    case WM_RBUTTONUP: {
        if (!self->m_reorderEnabled) return 0;
        const auto alive = self->m_windowAlive;
        const int nItems = static_cast<int>(self->m_items.size());
        int mouseY = GET_Y_LPARAM(lp);
        int idx = self->HitTest(mouseY);
        if (idx < 0 || idx >= nItems) return 0;

        HMENU popup = CreatePopupMenu();
        constexpr UINT IDM_CTX_MOVEUP   = 9001;
        constexpr UINT IDM_CTX_MOVEDOWN = 9002;

        if (idx > 0)
            AppendMenuW(popup, MF_STRING, IDM_CTX_MOVEUP,   L"Move Up");
        if (idx < nItems - 1)
            AppendMenuW(popup, MF_STRING, IDM_CTX_MOVEDOWN, L"Move Down");

        POINT pt;
        GetCursorPos(&pt);
        UINT cmd = TrackPopupMenu(popup, TPM_RETURNCMD | TPM_RIGHTBUTTON,
            pt.x, pt.y, 0, hwnd, nullptr);
        DestroyMenu(popup);
        if (!alive || !*alive) return 0;
        const int curCount = static_cast<int>(self->m_items.size());
        if (idx < 0 || idx >= curCount) return 0;

        if (cmd == IDM_CTX_MOVEUP && idx > 0) {
            const size_t curIdx  = static_cast<size_t>(idx);
            const size_t prevIdx = curIdx - 1u;
            std::swap(self->m_items[curIdx], self->m_items[prevIdx]);
            std::swap(self->m_badgeCounts[curIdx], self->m_badgeCounts[prevIdx]);
            const bool v0 = self->m_searchVisible[curIdx];
            const bool v1 = self->m_searchVisible[prevIdx];
            self->m_searchVisible[curIdx]  = v1;
            self->m_searchVisible[prevIdx] = v0;
            std::swap(self->m_iconBitmaps[curIdx], self->m_iconBitmaps[prevIdx]);
            std::swap(self->m_accentIconBitmaps[curIdx], self->m_accentIconBitmaps[prevIdx]);
            if (self->m_selected == idx) self->m_selected = idx - 1;
            else if (self->m_selected == idx - 1) self->m_selected = idx;
            self->m_selectionY = self->ItemYCenter(self->m_selected);
            self->m_selectionTargetY = self->m_selectionY;
        } else if (cmd == IDM_CTX_MOVEDOWN && idx < curCount - 1) {
            const size_t curIdx  = static_cast<size_t>(idx);
            const size_t nextIdx = curIdx + 1u;
            std::swap(self->m_items[curIdx], self->m_items[nextIdx]);
            std::swap(self->m_badgeCounts[curIdx], self->m_badgeCounts[nextIdx]);
            const bool v0 = self->m_searchVisible[curIdx];
            const bool v1 = self->m_searchVisible[nextIdx];
            self->m_searchVisible[curIdx]  = v1;
            self->m_searchVisible[nextIdx] = v0;
            std::swap(self->m_iconBitmaps[curIdx], self->m_iconBitmaps[nextIdx]);
            std::swap(self->m_accentIconBitmaps[curIdx], self->m_accentIconBitmaps[nextIdx]);
            if (self->m_selected == idx) self->m_selected = idx + 1;
            else if (self->m_selected == idx + 1) self->m_selected = idx;
            self->m_selectionY = self->ItemYCenter(self->m_selected);
            self->m_selectionTargetY = self->m_selectionY;
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_MOUSEMOVE: {
        int mouseY = GET_Y_LPARAM(lp);
        int mouseX = GET_X_LPARAM(lp);

        // Relay mouse event to tooltip
        if (self->m_tooltip) {
            MSG relayMsg{};
            relayMsg.hwnd    = hwnd;
            relayMsg.message = msg;
            relayMsg.wParam  = wp;
            relayMsg.lParam  = lp;
            relayMsg.time    = GetMessageTime();
            DWORD pos = GetMessagePos();
            relayMsg.pt = {GET_X_LPARAM(pos), GET_Y_LPARAM(pos)};
            SendMessageW(self->m_tooltip, TTM_RELAYEVENT, 0,
                reinterpret_cast<LPARAM>(&relayMsg));
        }

        // Drag detection: if mouse moved > 5px while button held
        if (self->m_dragSrc >= 0 && !self->m_dragging) {
            float dist = static_cast<float>(mouseY) - self->m_dragY;
            if (dist > 5.0f || dist < -5.0f) {
                self->m_dragging = true;
                SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
            }
        }

        if (self->m_dragging) {
            self->m_dragY = static_cast<float>(mouseY);
            int target = self->HitTest(mouseY);
            if (target >= 0) self->m_dragTarget = target;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        // Chevron hover tracking
        {
            float chevTop = Dpi::ScaleF(14.0f, self->m_dpi);
            float chevH = Dpi::ScaleF(20.0f, self->m_dpi);
            float iconSzF = Dpi::ScaleF(14.0f, self->m_dpi);
            float pad = Dpi::ScaleF(4.0f, self->m_dpi);
            RECT rc;
            GetClientRect(hwnd, &rc);
            float chevX;
            if (self->m_widthFactor > 0.6f) {
                chevX = static_cast<float>(rc.right) - Dpi::ScaleF(16.0f, self->m_dpi) - iconSzF;
            } else {
                chevX = (static_cast<float>(rc.right) - iconSzF) * 0.5f;
            }
            bool wasHovered = self->m_chevronHovered;
            self->m_chevronHovered = (
                static_cast<float>(mouseX) >= chevX - pad &&
                static_cast<float>(mouseX) <= chevX + iconSzF + pad &&
                static_cast<float>(mouseY) >= chevTop - pad &&
                static_cast<float>(mouseY) <= chevTop + chevH + pad);
            if (self->m_chevronHovered != wasHovered) {
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }

        int idx = self->HitTest(mouseY);
        if (idx != self->m_hovered) {
            int prev = self->m_hovered;
            self->m_hovered = idx;

            // Fade out + reset scale on previous
            if (prev >= 0) {
                self->AnimateHover(prev, false);
                self->m_iconScale[prev] = 1.0f;  // snap reset
            }
            // Fade in + pulse on new
            if (idx >= 0) {
                self->AnimateHover(idx, true);
                self->AnimateIconPulse(idx);
            }

            TRACKMOUSEEVENT tme{};
            tme.cbSize    = sizeof(tme);
            tme.dwFlags   = TME_LEAVE;
            tme.hwndTrack = hwnd;
            TrackMouseEvent(&tme);
        }

        // Manual tooltip: show when collapsed and hovering an item
        if (self->m_tooltip) {
            int hovIdx = self->HitTest(mouseY);
            if (self->m_widthFactor < 0.8f && hovIdx >= 0 && hovIdx < static_cast<int>(self->m_items.size())) {
                // Update tooltip text
                TTTOOLINFOW ti{};
                ti.cbSize   = kToolInfoV2Size;
                ti.hwnd     = self->m_hwnd;
                ti.uId      = 0;
                ti.lpszText = const_cast<wchar_t*>(self->m_items[static_cast<size_t>(hovIdx)].label.c_str());
                SendMessageW(self->m_tooltip, TTM_UPDATETIPTEXTW, 0,
                    reinterpret_cast<LPARAM>(&ti));

                // Position at right edge of sidebar, vertically centered on item
                RECT rc;
                GetClientRect(hwnd, &rc);
                POINT screenPt = {rc.right, static_cast<int>(self->YStart()) +
                    hovIdx * self->ItemHeight() + self->ItemHeight() / 2};
                ClientToScreen(hwnd, &screenPt);
                SendMessageW(self->m_tooltip, TTM_TRACKPOSITION, 0,
                    MAKELPARAM(screenPt.x + 4, screenPt.y - 10));

                // Set theme colors
                const auto& c    = Theme::Colors();
                COLORREF tipBg   = c.surfaceHigh;
                COLORREF tipText = c.text;
                SendMessageW(self->m_tooltip, TTM_SETTIPBKCOLOR, tipBg, 0);
                SendMessageW(self->m_tooltip, TTM_SETTIPTEXTCOLOR, tipText, 0);

                // Activate
                ti.lpszText = nullptr;
                SendMessageW(self->m_tooltip, TTM_TRACKACTIVATE, TRUE,
                    reinterpret_cast<LPARAM>(&ti));
            } else {
                TTTOOLINFOW ti{};
                ti.cbSize = kToolInfoV2Size;
                ti.hwnd   = self->m_hwnd;
                ti.uId    = 0;
                SendMessageW(self->m_tooltip, TTM_TRACKACTIVATE, FALSE,
                    reinterpret_cast<LPARAM>(&ti));
            }
        }

        return 0;
    }

    case WM_MOUSELEAVE:
        if (self->m_hovered >= 0) {
            self->AnimateHover(self->m_hovered, false);
            self->m_iconScale[self->m_hovered] = 1.0f;
            self->m_hovered = -1;
        }
        // Hide tooltip on mouse leave
        if (self->m_tooltip) {
            TTTOOLINFOW ti{};
            ti.cbSize = kToolInfoV2Size;
            ti.hwnd   = self->m_hwnd;
            ti.uId    = 0;
            SendMessageW(self->m_tooltip, TTM_TRACKACTIVATE, FALSE,
                reinterpret_cast<LPARAM>(&ti));
        }
        self->m_chevronHovered = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_SETFOCUS:
        // Only show focus ring if gained via keyboard (Tab), not mouse
        // m_kbFocus is set explicitly in WM_KEYDOWN
        if (self->m_focused < 0) self->m_focused = self->m_selected;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_KILLFOCUS:
        self->m_kbFocus = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_SYSKEYDOWN:
        if ((static_cast<ULONG_PTR>(lp) & (1ULL << 29U)) != 0 && (wp == VK_UP || wp == VK_DOWN)) {
            self->m_kbFocus = true;
            const int targetIdx = (self->m_focused >= 0) ? self->m_focused : self->m_selected;
            self->MoveItem(targetIdx, (wp == VK_UP) ? -1 : 1);
            return 0;
        }
        break;

    case WM_KEYDOWN: {
        const bool ctrlShift = ((static_cast<USHORT>(GetKeyState(VK_CONTROL)) & 0x8000U) != 0) &&
                               ((static_cast<USHORT>(GetKeyState(VK_SHIFT)) & 0x8000U) != 0);
        switch (wp) {
        case VK_UP:
            self->m_kbFocus = true;
            if (ctrlShift) {
                const int targetIdx = (self->m_focused >= 0) ? self->m_focused : self->m_selected;
                self->MoveItem(targetIdx, -1);
                return 0;
            }
            if (self->m_focused > 0) {
                self->m_focused--;
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case VK_DOWN:
            self->m_kbFocus = true;
            if (ctrlShift) {
                const int targetIdx = (self->m_focused >= 0) ? self->m_focused : self->m_selected;
                self->MoveItem(targetIdx, 1);
                return 0;
            }
            if (self->m_focused < static_cast<int>(self->m_items.size()) - 1) {
                self->m_focused++;
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case VK_RETURN:
        case VK_SPACE:
            if (self->m_focused >= 0 && self->m_focused != self->m_selected) {
                const auto alive = self->m_windowAlive;
                self->AnimateSelection(self->m_focused);
                self->m_selected = self->m_focused;
                SendMessageW(self->m_parent, WM_COMMAND,
                    MAKEWPARAM(GetDlgCtrlID(hwnd), self->m_selected),
                    reinterpret_cast<LPARAM>(hwnd));
                if (!alive || !*alive) return 0;
            }
            return 0;
        case VK_ESCAPE:
            [[fallthrough]];
        case VK_TAB: {
            LPARAM shift = (wp == VK_TAB && (GetKeyState(VK_SHIFT) & 0x8000)) ? 1 : 0;
            SendMessageW(self->m_parent, WM_RESUI_TAB,
                reinterpret_cast<WPARAM>(hwnd), shift);
            return 0;
        }
        }
        break;
    }


    case WM_GETDLGCODE: {
        LRESULT code = DLGC_WANTARROWS | DLGC_WANTTAB | DLGC_WANTCHARS;
        auto* pmsg = reinterpret_cast<MSG*>(lp);
        if (pmsg && (pmsg->message == WM_KEYDOWN || pmsg->message == WM_KEYUP)) {
            if (pmsg->wParam == VK_RETURN || pmsg->wParam == VK_SPACE ||
                pmsg->wParam == VK_ESCAPE || pmsg->wParam == VK_BACK)
                code |= DLGC_WANTMESSAGE;
        }
        return code;
    }

    case WM_GETOBJECT:
        if (static_cast<long>(lp) == static_cast<long>(UiaRootObjectId)) {
            if (!self->m_uiaProvider) {
                self->m_uiaProvider = new SidebarUiaProvider(self);
            }
            return UiaReturnRawElementProvider(hwnd, wp, lp, self->m_uiaProvider);
        }
        break;

    case WM_NCDESTROY:
        if (self->m_windowAlive) {
            *self->m_windowAlive = false;
            self->m_windowAlive.reset();
        }
        AnimationManager::Instance().CancelOwner(self);
        if (self->m_uiaProvider) {
            self->m_uiaProvider->Disconnect();
            self->m_uiaProvider->Release();
            self->m_uiaProvider = nullptr;
        }
        if (self->m_tooltip) {
            DestroyWindow(self->m_tooltip);
            self->m_tooltip = nullptr;
        }
        self->ReleaseDeviceResources();
        self->m_hwndRt.Reset();
        self->m_rt.Reset();
        self->m_hwnd = nullptr;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        return DefWindowProcW(hwnd, msg, wp, lp);

    case WM_ERASEBKGND:
        return 1;
    }

    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ── Offscreen rendering (D00 T02 §9) ────────────────────────
void Sidebar::ReleaseDeviceResources() {
    m_solidBrush.Reset();
    m_brushTarget = nullptr;
    for (auto& b : m_iconBitmaps) b.Reset();
    for (auto& b : m_accentIconBitmaps) b.Reset();
    m_cachedIconSize = 0;
}

bool Sidebar::RenderTo(ID2D1RenderTarget* target) {
    if (!target) return false;
    // Device-bound resources belong to one target: release them, and the
    // shared SVG documents, on the way in and on the way out.
    ReleaseDeviceResources();
    RenderContext::ClearSvgCache();
    ComPtr<ID2D1RenderTarget> saved = m_rt;
    m_rt = target;
    // A paint that returns before EndDraw leaves this unset, and fails.
    m_paintHr = E_PENDING;
    OnPaint();
    const bool drew = SUCCEEDED(m_paintHr);
    m_rt = m_hwndRt ? ComPtr<ID2D1RenderTarget>(m_hwndRt) : saved;
    ReleaseDeviceResources();
    RenderContext::ClearSvgCache();
    return drew;
}

} // namespace rui
