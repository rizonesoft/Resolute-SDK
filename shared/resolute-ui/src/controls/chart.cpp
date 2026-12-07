#include <resolute/controls/chart.h>

#include <oleauto.h>
#include <uiautomation.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cwchar>
#include <limits>
#include <utility>

namespace rui {

namespace {

constexpr UINT    kMsgFocusSeries  = WM_APP + 0x41;
constexpr UINT    kMsgFocusRoot    = WM_APP + 0x42;
constexpr LRESULT kFocusBlocked    = 1;
constexpr LRESULT kFocusAcquired   = 2;

constexpr int64_t kEpochDiff100Ns = 116444736000000000LL;  // 1601-01-01 to 1970-01-01 in 100ns
constexpr int64_t kTicksPerMs     = 10000LL;

bool UnixMsToSystemTimeUtc(int64_t timestampMs, SYSTEMTIME& outUtc) {
    int64_t ticks = kEpochDiff100Ns + timestampMs * kTicksPerMs;
    if (ticks < 0) {
        ticks = 0;
    }
    FILETIME ft{};
    ft.dwLowDateTime  = static_cast<DWORD>(static_cast<uint64_t>(ticks) & 0xFFFFFFFFULL);
    ft.dwHighDateTime = static_cast<DWORD>(static_cast<uint64_t>(ticks) >> 32u);
    return FileTimeToSystemTime(&ft, &outUtc) != 0;
}

bool SystemTimeToUnixMs(const SYSTEMTIME& st, int64_t& outMs) {
    FILETIME ft{};
    if (!SystemTimeToFileTime(&st, &ft)) {
        return false;
    }
    const uint64_t ticks =
        (static_cast<uint64_t>(ft.dwHighDateTime) << 32u) | static_cast<uint64_t>(ft.dwLowDateTime);
    outMs = (static_cast<int64_t>(ticks) - kEpochDiff100Ns) / kTicksPerMs;
    return true;
}

bool ToConfiguredLocalTime(int64_t timestampMs, const ChartTimeConfig& cfg, SYSTEMTIME& outLocal,
                           int& outOffsetMinutes) {
    SYSTEMTIME utc{};
    if (!UnixMsToSystemTimeUtc(timestampMs, utc)) {
        return false;
    }
    if (cfg.timeZone.has_value()) {
        TIME_ZONE_INFORMATION tz = *cfg.timeZone;
        if (!SystemTimeToTzSpecificLocalTime(&tz, &utc, &outLocal)) {
            outLocal = utc;
            outOffsetMinutes = 0;
            return true;
        }
    } else if (cfg.useUtc) {
        outLocal = utc;
        outOffsetMinutes = 0;
        return true;
    } else {
        if (!SystemTimeToTzSpecificLocalTime(nullptr, &utc, &outLocal)) {
            outLocal = utc;
            outOffsetMinutes = 0;
            return true;
        }
    }
    int64_t localAsUtcMs = 0;
    if (SystemTimeToUnixMs(outLocal, localAsUtcMs)) {
        outOffsetMinutes = static_cast<int>((localAsUtcMs - timestampMs) / 60000LL);
    } else {
        outOffsetMinutes = 0;
    }
    return true;
}

std::wstring FormatUtcOffset(int offsetMinutes) {
    const wchar_t sign = offsetMinutes < 0 ? L'-' : L'+';
    const int absMin = offsetMinutes < 0 ? -offsetMinutes : offsetMinutes;
    const int hh = absMin / 60;
    const int mm = absMin % 60;
    wchar_t buf[16]{};
    swprintf(buf, 16, L" UTC%c%02d:%02d", sign, hh, mm);
    return buf;
}

bool RectsIntersect(const D2D1_RECT_F& a, const D2D1_RECT_F& b, float pad = 2.0f) {
    return !(a.right + pad <= b.left || b.right + pad <= a.left ||
             a.bottom <= b.top || b.bottom <= a.top);
}

double NiceStep(double rawStep) {
    if (rawStep <= 0.0 || !std::isfinite(rawStep)) {
        return 1.0;
    }
    const double exp10 = std::pow(10.0, std::floor(std::log10(rawStep)));
    const double frac  = rawStep / exp10;
    double niceFrac = 1.0;
    if (frac <= 1.0)      niceFrac = 1.0;
    else if (frac <= 2.0) niceFrac = 2.0;
    else if (frac <= 5.0) niceFrac = 5.0;
    else                  niceFrac = 10.0;
    return niceFrac * exp10;
}

bool DefaultReducedMotionQuery() {
    BOOL clientAreaAnim = TRUE;
    if (!SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &clientAreaAnim, 0)) {
        return false;
    }
    return clientAreaAnim == FALSE;
}

} // namespace

namespace {

constexpr wchar_t kChartSelfProp[] = L"ResoluteChartSelf";

class ChartSeriesUiaProvider final
    : public IRawElementProviderSimple
    , public IRawElementProviderFragment
    , public IValueProvider {
public:
    ChartSeriesUiaProvider(ChartUiaProvider* root, Chart* chart, int seriesIndex);
    ~ChartSeriesUiaProvider();

    void Disconnect();

    // IUnknown
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_refCount; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --m_refCount;
        if (r == 0) {
            delete this;
        }
        return r;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_INVALIDARG;
        *ppv = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IRawElementProviderSimple)) {
            *ppv = static_cast<IRawElementProviderSimple*>(this);
        } else if (riid == __uuidof(IRawElementProviderFragment)) {
            *ppv = static_cast<IRawElementProviderFragment*>(this);
        } else if (riid == __uuidof(IValueProvider)) {
            *ppv = static_cast<IValueProvider*>(this);
        } else {
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    // IRawElementProviderSimple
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
        if (!m_chart || !m_chart->IsAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        switch (propertyId) {
        case UIA_ControlTypePropertyId:
            pRetVal->vt   = VT_I4;
            pRetVal->lVal = UIA_DataItemControlTypeId;
            break;
        case UIA_NamePropertyId: {
            std::wstring name = m_chart->UiaSeriesName(m_seriesIndex);
            pRetVal->vt      = VT_BSTR;
            pRetVal->bstrVal = SysAllocString(name.c_str());
            break;
        }
        case UIA_IsControlElementPropertyId:
        case UIA_IsContentElementPropertyId:
        case UIA_IsKeyboardFocusablePropertyId:
            pRetVal->vt      = VT_BOOL;
            pRetVal->boolVal = VARIANT_TRUE;
            break;
        case UIA_HasKeyboardFocusPropertyId:
            pRetVal->vt      = VT_BOOL;
            pRetVal->boolVal = (m_chart->HasKeyboardFocus() && m_chart->FocusedSeriesIndex() == m_seriesIndex)
                ? VARIANT_TRUE : VARIANT_FALSE;
            break;
        default:
            break;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(IRawElementProviderSimple** pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        *pRetVal = nullptr;
        return S_OK;
    }

    // IRawElementProviderFragment
    HRESULT STDMETHODCALLTYPE Navigate(NavigateDirection direction, IRawElementProviderFragment** pRetVal) override;
    HRESULT STDMETHODCALLTYPE GetRuntimeId(SAFEARRAY** pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        int runtimeId[2] = { UiaAppendRuntimeId, m_seriesIndex + 1 };
        SAFEARRAY* psa = SafeArrayCreateVector(VT_I4, 0, 2);
        if (!psa) return E_OUTOFMEMORY;
        for (LONG i = 0; i < 2; ++i) {
            SafeArrayPutElement(psa, &i, &runtimeId[i]);
        }
        *pRetVal = psa;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_BoundingRectangle(UiaRect* pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        if (!m_chart || !m_chart->IsAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        D2D1_RECT_F rc = m_chart->UiaSeriesBoundsScreen(m_seriesIndex);
        pRetVal->left   = rc.left;
        pRetVal->top    = rc.top;
        pRetVal->width  = (std::max)(0.0f, rc.right - rc.left);
        pRetVal->height = (std::max)(0.0f, rc.bottom - rc.top);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetEmbeddedFragmentRoots(SAFEARRAY** pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        *pRetVal = nullptr;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetFocus() override {
        HWND hwnd = m_hwnd.load(std::memory_order_acquire);
        if (!hwnd || !IsWindow(hwnd)) return UIA_E_ELEMENTNOTAVAILABLE;
        const LRESULT r = SendMessageW(hwnd, kMsgFocusSeries, static_cast<WPARAM>(m_seriesIndex), 0);
        if (r == kFocusAcquired) return S_OK;
        if (r == kFocusBlocked) return UIA_E_INVALIDOPERATION;
        return UIA_E_ELEMENTNOTAVAILABLE;
    }
    HRESULT STDMETHODCALLTYPE get_FragmentRoot(IRawElementProviderFragmentRoot** pRetVal) override;

    // IValueProvider
    HRESULT STDMETHODCALLTYPE SetValue(LPCWSTR) override {
        return E_ACCESSDENIED;
    }
    HRESULT STDMETHODCALLTYPE get_Value(BSTR* pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        *pRetVal = nullptr;
        if (!m_chart || !m_chart->IsAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        std::wstring val = m_chart->UiaSeriesValue(m_seriesIndex);
        *pRetVal = SysAllocString(val.c_str());
        return *pRetVal ? S_OK : E_OUTOFMEMORY;
    }
    HRESULT STDMETHODCALLTYPE get_IsReadOnly(BOOL* pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        *pRetVal = TRUE;
        return S_OK;
    }

private:
    std::atomic<ULONG> m_refCount{1};
    std::atomic<HWND>  m_hwnd{nullptr};
    ChartUiaProvider*  m_root        = nullptr;
    Chart*             m_chart       = nullptr;
    int                m_seriesIndex = 0;
};

} // namespace

class ChartUiaProvider final
    : public IRawElementProviderSimple
    , public IRawElementProviderFragmentRoot
    , public IRawElementProviderFragment
    , public IValueProvider {
public:
    explicit ChartUiaProvider(Chart* chart)
        : m_hwnd(chart ? chart->Handle() : nullptr), m_chart(chart) {}
    ~ChartUiaProvider() {
        for (auto* child : m_children) {
            if (child) {
                child->Disconnect();
                child->Release();
            }
        }
        m_children.clear();
    }

    void Disconnect() {
        m_hwnd.store(nullptr, std::memory_order_release);
        m_chart = nullptr;
        ClearChildren();
    }

    ChartSeriesUiaProvider* GetOrCreateChild(int index) {
        if (!m_chart || index < 0 || index >= m_chart->SeriesCount()) {
            return nullptr;
        }
        if (static_cast<int>(m_children.size()) < m_chart->SeriesCount()) {
            m_children.resize(static_cast<size_t>(m_chart->SeriesCount()), nullptr);
        }
        if (!m_children[static_cast<size_t>(index)]) {
            m_children[static_cast<size_t>(index)] = new ChartSeriesUiaProvider(this, m_chart, index);
        }
        return m_children[static_cast<size_t>(index)];
    }

    void ClearChildren() {
        for (auto* child : m_children) {
            if (child) {
                child->Disconnect();
                child->Release();
            }
        }
        m_children.clear();
    }

    // IUnknown
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_refCount; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --m_refCount;
        if (r == 0) {
            delete this;
        }
        return r;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_INVALIDARG;
        *ppv = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IRawElementProviderSimple)) {
            *ppv = static_cast<IRawElementProviderSimple*>(this);
        } else if (riid == __uuidof(IRawElementProviderFragmentRoot)) {
            *ppv = static_cast<IRawElementProviderFragmentRoot*>(this);
        } else if (riid == __uuidof(IRawElementProviderFragment)) {
            *ppv = static_cast<IRawElementProviderFragment*>(this);
        } else if (riid == __uuidof(IValueProvider)) {
            *ppv = static_cast<IValueProvider*>(this);
        } else {
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    // IRawElementProviderSimple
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
        if (!m_chart || !m_chart->IsAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        switch (propertyId) {
        case UIA_ControlTypePropertyId:
            pRetVal->vt   = VT_I4;
            pRetVal->lVal = UIA_PaneControlTypeId;
            break;
        case UIA_NamePropertyId:
            pRetVal->vt      = VT_BSTR;
            pRetVal->bstrVal = SysAllocString(m_chart->Title().c_str());
            break;
        case UIA_IsControlElementPropertyId:
        case UIA_IsContentElementPropertyId:
        case UIA_IsKeyboardFocusablePropertyId:
            pRetVal->vt      = VT_BOOL;
            pRetVal->boolVal = VARIANT_TRUE;
            break;
        case UIA_HasKeyboardFocusPropertyId:
            pRetVal->vt      = VT_BOOL;
            pRetVal->boolVal = m_chart->HasKeyboardFocus() ? VARIANT_TRUE : VARIANT_FALSE;
            break;
        default:
            break;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(IRawElementProviderSimple** pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        if (!m_chart || !m_chart->IsAlive()) {
            *pRetVal = nullptr;
            return S_OK;
        }
        return UiaHostProviderFromHwnd(m_chart->Handle(), pRetVal);
    }

    // IRawElementProviderFragment
    HRESULT STDMETHODCALLTYPE Navigate(NavigateDirection direction, IRawElementProviderFragment** pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        *pRetVal = nullptr;
        if (!m_chart || !m_chart->IsAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        const int count = m_chart->SeriesCount();
        if (count <= 0) return S_OK;
        if (direction == NavigateDirection_FirstChild) {
            auto* child = GetOrCreateChild(0);
            if (child) {
                child->AddRef();
                *pRetVal = child;
            }
        } else if (direction == NavigateDirection_LastChild) {
            auto* child = GetOrCreateChild(count - 1);
            if (child) {
                child->AddRef();
                *pRetVal = child;
            }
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
        if (!m_chart || !m_chart->IsAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        RECT rc{};
        GetWindowRect(m_chart->Handle(), &rc);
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
    HRESULT STDMETHODCALLTYPE SetFocus() override {
        HWND hwnd = m_hwnd.load(std::memory_order_acquire);
        if (!hwnd || !IsWindow(hwnd)) return UIA_E_ELEMENTNOTAVAILABLE;
        const LRESULT r = SendMessageW(hwnd, kMsgFocusRoot, 0, 0);
        if (r == kFocusAcquired) return S_OK;
        if (r == kFocusBlocked) return UIA_E_INVALIDOPERATION;
        return UIA_E_ELEMENTNOTAVAILABLE;
    }
    HRESULT STDMETHODCALLTYPE get_FragmentRoot(IRawElementProviderFragmentRoot** pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        *pRetVal = static_cast<IRawElementProviderFragmentRoot*>(this);
        AddRef();
        return S_OK;
    }

    // IRawElementProviderFragmentRoot
    HRESULT STDMETHODCALLTYPE ElementProviderFromPoint(double, double, IRawElementProviderFragment** pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        *pRetVal = static_cast<IRawElementProviderFragment*>(this);
        AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFocus(IRawElementProviderFragment** pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        *pRetVal = nullptr;
        if (!m_chart || !m_chart->IsAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        const int focused = m_chart->FocusedSeriesIndex();
        if (m_chart->HasKeyboardFocus() && focused >= 0 && focused < m_chart->SeriesCount()) {
            auto* child = GetOrCreateChild(focused);
            if (child) {
                child->AddRef();
                *pRetVal = child;
                return S_OK;
            }
        }
        *pRetVal = static_cast<IRawElementProviderFragment*>(this);
        AddRef();
        return S_OK;
    }

    // IValueProvider
    HRESULT STDMETHODCALLTYPE SetValue(LPCWSTR) override {
        return E_ACCESSDENIED;
    }
    HRESULT STDMETHODCALLTYPE get_Value(BSTR* pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        *pRetVal = nullptr;
        if (!m_chart || !m_chart->IsAlive()) return UIA_E_ELEMENTNOTAVAILABLE;
        std::wstring val = m_chart->UiaRootValue();
        *pRetVal = SysAllocString(val.c_str());
        return *pRetVal ? S_OK : E_OUTOFMEMORY;
    }
    HRESULT STDMETHODCALLTYPE get_IsReadOnly(BOOL* pRetVal) override {
        if (!pRetVal) return E_INVALIDARG;
        *pRetVal = TRUE;
        return S_OK;
    }

private:
    std::atomic<ULONG>                    m_refCount{1};
    std::atomic<HWND>                     m_hwnd{nullptr};
    Chart*                                m_chart = nullptr;
    std::vector<ChartSeriesUiaProvider*>  m_children;
};

ChartSeriesUiaProvider::ChartSeriesUiaProvider(ChartUiaProvider* root, Chart* chart, int seriesIndex)
    : m_hwnd(chart ? chart->Handle() : nullptr), m_root(root), m_chart(chart), m_seriesIndex(seriesIndex) {
    if (m_root) m_root->AddRef();
}

ChartSeriesUiaProvider::~ChartSeriesUiaProvider() {
    if (m_root) {
        m_root->Release();
        m_root = nullptr;
    }
}

void ChartSeriesUiaProvider::Disconnect() {
    m_hwnd.store(nullptr, std::memory_order_release);
    m_chart = nullptr;
    if (m_root) {
        ChartUiaProvider* r = m_root;
        m_root = nullptr;
        r->Release();
    }
}

HRESULT STDMETHODCALLTYPE ChartSeriesUiaProvider::Navigate(
    NavigateDirection direction, IRawElementProviderFragment** pRetVal) {
    if (!pRetVal) return E_INVALIDARG;
    *pRetVal = nullptr;
    if (!m_chart || !m_chart->IsAlive() || !m_root) return UIA_E_ELEMENTNOTAVAILABLE;
    switch (direction) {
    case NavigateDirection_Parent:
        m_root->AddRef();
        *pRetVal = static_cast<IRawElementProviderFragment*>(m_root);
        break;
    case NavigateDirection_NextSibling:
        if (m_seriesIndex + 1 < m_chart->SeriesCount()) {
            auto* next = m_root->GetOrCreateChild(m_seriesIndex + 1);
            if (next) {
                next->AddRef();
                *pRetVal = next;
            }
        }
        break;
    case NavigateDirection_PreviousSibling:
        if (m_seriesIndex > 0) {
            auto* prev = m_root->GetOrCreateChild(m_seriesIndex - 1);
            if (prev) {
                prev->AddRef();
                *pRetVal = prev;
            }
        }
        break;
    default:
        break;
    }
    return S_OK;
}

HRESULT STDMETHODCALLTYPE ChartSeriesUiaProvider::get_FragmentRoot(IRawElementProviderFragmentRoot** pRetVal) {
    if (!pRetVal) return E_INVALIDARG;
    if (!m_root) {
        *pRetVal = nullptr;
        return S_OK;
    }
    m_root->AddRef();
    *pRetVal = static_cast<IRawElementProviderFragmentRoot*>(m_root);
    return S_OK;
}

// ── Chart Static State ──────────────────────────────────────────

Chart::ReducedMotionQueryFn Chart::s_reducedMotionHook = nullptr;

void Chart::SetReducedMotionQueryHook(ReducedMotionQueryFn hook) {
    s_reducedMotionHook = hook;
}

bool Chart::IsReducedMotion() {
    return s_reducedMotionHook ? s_reducedMotionHook() : DefaultReducedMotionQuery();
}

void Chart::RefreshReducedMotion() {
    if (IsReducedMotion() && m_pointAnimId != 0) {
        AnimationManager::Instance().Cancel(m_pointAnimId);
        m_pointAnimId       = 0;
        m_pointAnimProgress = 1.0f;
        m_animSeriesIndex   = -1;
        Repaint();
    }
}

// ── Lifecycle ───────────────────────────────────────────────────

Chart::~Chart() {
    AnimationManager::Instance().CancelOwner(this);
    m_pointAnimId = 0;
    if (m_uiaProvider) {
        m_uiaProvider->Disconnect();
        m_uiaProvider->Release();
        m_uiaProvider = nullptr;
    }
    if (m_hwnd) {
        RemovePropW(m_hwnd, kChartSelfProp);
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
    ReleaseDeviceResources();
}

void Chart::Create(HWND parent, HINSTANCE hInst, int id) {
    m_parent = parent;
    m_dpi    = Dpi::Get(parent);

    static const bool classRegistered = [hInst]() {
        WNDCLASSEXW wc{};
        wc.cbSize        = sizeof(wc);
        wc.style         = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc   = ChartProc;
        wc.hInstance     = hInst;
        wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"ResoluteChart";
        if (RegisterClassExW(&wc) != 0) {
            return true;
        }
        return GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    }();
    if (!classRegistered) {
        m_hwnd = nullptr;
        return;
    }

    m_hwnd = CreateWindowExW(
        0, L"ResoluteChart", m_title.c_str(),
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPCHILDREN,
        0, 0, BASE_MIN_WIDTH, BASE_MIN_HEIGHT,
        parent, nullptr, hInst, this);
    if (m_hwnd && id != 0) {
        SetWindowLongPtrW(m_hwnd, GWLP_ID, static_cast<LONG_PTR>(id));
    }
}

void Chart::Resize(int x, int y, int w, int h) {
    if (!m_hwnd) return;
    MoveWindow(m_hwnd, x, y, w, h, TRUE);
    if (m_hwndRt) {
        m_hwndRt->Resize(D2D1::SizeU(
            static_cast<UINT32>((std::max)(1, w)),
            static_cast<UINT32>((std::max)(1, h))));
    }
}

void Chart::Repaint() {
    if (m_hwnd) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void Chart::UpdateDpi(int dpi) {
    m_dpi = (std::max)(96, dpi);
    m_formatDpi = 0;
    Repaint();
}

void Chart::CreateRenderTarget() {
    if (!m_hwnd) return;
    m_hwndRt = RenderContext::CreateHwndTarget(m_hwnd);
    m_rt     = m_hwndRt;
}

void Chart::ReleaseDeviceResources() {
    m_solidBrush.Reset();
    m_brushTarget = nullptr;
    m_hwndRt.Reset();
    m_rt.Reset();
}

void Chart::EnsureResources(ID2D1RenderTarget* rt) {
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
    if (!m_strokeStyles[0] && RenderContext::D2D()) {
        auto* factory = RenderContext::D2D();
        D2D1_STROKE_STYLE_PROPERTIES solidProps = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
            D2D1_LINE_JOIN_ROUND, 10.0f, D2D1_DASH_STYLE_SOLID, 0.0f);
        factory->CreateStrokeStyle(solidProps, nullptr, 0, &m_strokeStyles[0]);

        const float dashPat[] = { 4.0f, 2.5f };
        D2D1_STROKE_STYLE_PROPERTIES dashProps = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
            D2D1_LINE_JOIN_ROUND, 10.0f, D2D1_DASH_STYLE_CUSTOM, 0.0f);
        factory->CreateStrokeStyle(dashProps, dashPat, 2, &m_strokeStyles[1]);

        const float dotPat[] = { 1.2f, 2.5f };
        factory->CreateStrokeStyle(dashProps, dotPat, 2, &m_strokeStyles[2]);

        const float dashDotPat[] = { 4.0f, 2.0f, 1.2f, 2.0f };
        factory->CreateStrokeStyle(dashProps, dashDotPat, 4, &m_strokeStyles[3]);
    }
    if (m_formatDpi != m_dpi || !m_captionFmt || !m_monoCaptionFmt || !m_bodyFmt) {
        m_captionFmt     = Typography::Format(TypeStyle::Caption, FontWeight::Regular, m_dpi);
        m_monoCaptionFmt = Typography::MonoFormat(TypeStyle::Caption, FontWeight::Regular, m_dpi);
        m_bodyFmt        = Typography::Format(TypeStyle::Body, FontWeight::Regular, m_dpi);
        m_formatDpi      = m_dpi;
    }
}

bool Chart::RenderTo(ID2D1RenderTarget* target) {
    if (!target) return false;
    ComPtr<ID2D1RenderTarget> savedRt = m_rt;
    m_rt = target;
    m_paintHr = S_OK;
    OnPaint();
    m_rt = std::move(savedRt);
    return SUCCEEDED(m_paintHr);
}

// ── Model API ───────────────────────────────────────────────────

int Chart::AddSeries(const ChartSeries& series) {
    ChartSeries clean = series;
    clean.points.clear();
    clean.points.reserve(series.points.size());
    for (const auto& pt : series.points) {
        if (std::isfinite(pt.value)) {
            clean.points.push_back(pt);
        }
    }
    std::stable_sort(clean.points.begin(), clean.points.end(),
        [](const ChartPoint& a, const ChartPoint& b) { return a.timestampMs < b.timestampMs; });
    m_series.push_back(std::move(clean));
    if (m_uiaProvider) {
        m_uiaProvider->ClearChildren();
    }
    m_lastMetrics.valid = false;
    ClampSelectionsToWindow();
    Repaint();
    return static_cast<int>(m_series.size()) - 1;
}

void Chart::ClearSeries() {
    AnimationManager::Instance().CancelOwner(this);
    m_pointAnimId       = 0;
    m_pointAnimProgress = 1.0f;
    m_animSeriesIndex   = -1;
    m_series.clear();
    m_focusedSeries = -1;
    m_focusedPoint  = -1;
    m_hoveredSeries      = -1;
    m_hoveredPoint       = -1;
    m_hoveredLegendIndex = -1;
    m_hasHover           = false;
    m_lastLegendSlots.clear();
    m_lastMetrics.valid = false;
    if (m_uiaProvider) {
        m_uiaProvider->ClearChildren();
    }
    Repaint();
}

const ChartSeries* Chart::GetSeries(int index) const {
    if (index < 0 || index >= static_cast<int>(m_series.size())) {
        return nullptr;
    }
    return &m_series[static_cast<size_t>(index)];
}

bool Chart::SetSeriesPoints(int index, const std::vector<ChartPoint>& points) {
    if (index < 0 || index >= static_cast<int>(m_series.size())) {
        return false;
    }
    // Build replacement vector first so self-aliasing (SetSeriesPoints(i, GetSeries(i)->points)) works safely.
    std::vector<ChartPoint> filtered;
    filtered.reserve(points.size());
    for (const auto& pt : points) {
        if (std::isfinite(pt.value)) {
            filtered.push_back(pt);
        }
    }
    std::stable_sort(filtered.begin(), filtered.end(),
        [](const ChartPoint& a, const ChartPoint& b) { return a.timestampMs < b.timestampMs; });
    m_series[static_cast<size_t>(index)].points = std::move(filtered);
    m_lastMetrics.valid = false;
    ClampSelectionsToWindow();
    Repaint();
    return true;
}

bool Chart::AppendPoint(int index, int64_t timestampMs, double value) {
    if (index < 0 || index >= static_cast<int>(m_series.size()) || !std::isfinite(value)) {
        return false;
    }
    auto& pts = m_series[static_cast<size_t>(index)].points;
    ChartPoint pt{timestampMs, value};
    if (pts.empty() || timestampMs >= pts.back().timestampMs) {
        pts.push_back(pt);
    } else {
        auto it = std::upper_bound(pts.begin(), pts.end(), timestampMs,
            [](int64_t ts, const ChartPoint& p) { return ts < p.timestampMs; });
        pts.insert(it, pt);
    }

    if (m_pointAnimId != 0) {
        AnimationManager::Instance().Cancel(m_pointAnimId);
        m_pointAnimId = 0;
    }

    if (IsReducedMotion()) {
        m_pointAnimProgress = 1.0f;
        m_animSeriesIndex   = -1;
    } else {
        m_pointAnimProgress = 0.0f;
        m_animSeriesIndex   = index;
        m_pointAnimId = AnimationManager::Instance().AnimateFor(
            this, 0.0f, 1.0f, 150.0f, ease::OutCubic,
            [this](float v, const Animation&) {
                if (IsReducedMotion()) {
                    m_pointAnimProgress = 1.0f;
                    m_animSeriesIndex   = -1;
                    if (m_pointAnimId != 0) {
                        uint32_t id = m_pointAnimId;
                        m_pointAnimId = 0;
                        AnimationManager::Instance().Cancel(id);
                    }
                    Repaint();
                    return;
                }
                m_pointAnimProgress = v;
                Repaint();
            },
            [this]() {
                m_pointAnimProgress = 1.0f;
                m_pointAnimId       = 0;
                m_animSeriesIndex   = -1;
                Repaint();
            });
    }

    m_lastMetrics.valid = false;
    ClampSelectionsToWindow();
    Repaint();
    NotifyUiaValueChanged(index);
    return true;
}

void Chart::SetTimeWindowMs(int64_t windowMs) {
    m_timeWindowMs      = (std::max)(static_cast<int64_t>(1000), windowMs);
    m_hasCustomTime     = false;
    m_lastMetrics.valid = false;
    ClampSelectionsToWindow();
    Repaint();
}

void Chart::SetVisibleTimeRange(int64_t startMs, int64_t endMs) {
    if (endMs <= startMs) {
        endMs = startMs + 1000;
    }
    m_hasCustomTime     = true;
    m_customStartMs     = startMs;
    m_customEndMs       = endMs;
    m_lastMetrics.valid = false;
    ClampSelectionsToWindow();
    Repaint();
}

void Chart::ClearVisibleTimeRange() {
    m_hasCustomTime     = false;
    m_lastMetrics.valid = false;
    ClampSelectionsToWindow();
    Repaint();
}

void Chart::SetValueRange(double minVal, double maxVal) {
    if (!std::isfinite(minVal) || !std::isfinite(maxVal) || maxVal <= minVal) {
        return;
    }
    m_hasCustomValue    = true;
    m_customMinVal      = minVal;
    m_customMaxVal      = maxVal;
    m_lastMetrics.valid = false;
    Repaint();
}

void Chart::ClearAutoValueRange() {
    m_hasCustomValue = false;
    Repaint();
}

void Chart::SetUnit(const std::wstring& unit) {
    m_unit = unit;
    Repaint();
}

void Chart::SetTitle(const std::wstring& title) {
    m_title = title.empty() ? L"Chart" : title;
    if (m_hwnd) {
        SetWindowTextW(m_hwnd, m_title.c_str());
    }
}

void Chart::SetTimeConfig(const ChartTimeConfig& cfg) {
    m_timeConfig = cfg;
    Repaint();
}

// ── Window & Range Calculations ─────────────────────────────────

void Chart::ComputeVisibleRange(int64_t& outStartMs, int64_t& outEndMs) const {
    if (m_hasCustomTime) {
        outStartMs = m_customStartMs;
        outEndMs   = m_customEndMs;
        return;
    }
    bool hasAny = false;
    int64_t minTs = (std::numeric_limits<int64_t>::max)();
    int64_t maxTs = (std::numeric_limits<int64_t>::min)();
    for (const auto& s : m_series) {
        if (s.points.empty()) continue;
        hasAny = true;
        minTs = (std::min)(minTs, s.points.front().timestampMs);
        maxTs = (std::max)(maxTs, s.points.back().timestampMs);
    }
    if (!hasAny) {
        outStartMs = 0;
        outEndMs   = m_timeWindowMs;
        return;
    }
    if (m_timeWindowMs > 0) {
        outEndMs   = maxTs;
        outStartMs = (std::max)(minTs, maxTs - m_timeWindowMs);
        if (outEndMs <= outStartMs) {
            outStartMs = maxTs - m_timeWindowMs;
        }
    } else {
        outStartMs = minTs;
        outEndMs   = (maxTs > minTs) ? maxTs : (minTs + 1000);
    }
}

void Chart::VisibleIndexBounds(int seriesIdx, int64_t startMs, int64_t endMs,
                               int& outFirst, int& outLast) const {
    outFirst = 0;
    outLast  = -1;
    if (seriesIdx < 0 || seriesIdx >= static_cast<int>(m_series.size())) {
        return;
    }
    const auto& pts = m_series[static_cast<size_t>(seriesIdx)].points;
    if (pts.empty()) return;

    auto lo = std::lower_bound(pts.begin(), pts.end(), startMs,
        [](const ChartPoint& p, int64_t ts) { return p.timestampMs < ts; });
    auto hi = std::upper_bound(pts.begin(), pts.end(), endMs,
        [](int64_t ts, const ChartPoint& p) { return ts < p.timestampMs; });
    if (lo >= hi) return;
    outFirst = static_cast<int>(std::distance(pts.begin(), lo));
    outLast  = static_cast<int>(std::distance(pts.begin(), hi)) - 1;
}

void Chart::ComputeValueRange(int64_t startMs, int64_t endMs,
                              double& outMinVal, double& outMaxVal) const {
    if (m_hasCustomValue) {
        outMinVal = m_customMinVal;
        outMaxVal = m_customMaxVal;
        return;
    }
    bool hasAny = false;
    double mn = (std::numeric_limits<double>::max)();
    double mx = std::numeric_limits<double>::lowest();
    for (int s = 0; s < static_cast<int>(m_series.size()); ++s) {
        int first = 0, last = -1;
        VisibleIndexBounds(s, startMs, endMs, first, last);
        if (last < first) continue;
        const auto& pts = m_series[static_cast<size_t>(s)].points;
        for (int i = first; i <= last; ++i) {
            hasAny = true;
            mn = (std::min)(mn, pts[static_cast<size_t>(i)].value);
            mx = (std::max)(mx, pts[static_cast<size_t>(i)].value);
        }
    }
    if (!hasAny) {
        outMinVal = 0.0;
        outMaxVal = 100.0;
        return;
    }
    if (std::abs(mx - mn) < 1e-9) {
        // Constant or single-point value: pad symmetrically around value without divide-by-zero.
        double pad = (std::abs(mn) > 1e-9) ? std::abs(mn) * 0.2 : 1.0;
        outMinVal = (mn >= 0.0) ? (std::max)(0.0, mn - pad) : (mn - pad);
        outMaxVal = mx + pad;
        if (outMaxVal <= outMinVal) {
            outMaxVal = outMinVal + 1.0;
        }
        return;
    }
    const double span = mx - mn;
    const double step = NiceStep(span / 4.0);
    outMinVal = std::floor(mn / step) * step;
    if (mn >= 0.0 && outMinVal < 0.0) {
        outMinVal = 0.0;
    }
    outMaxVal = std::ceil(mx / step) * step;
    if (outMaxVal <= outMinVal) {
        outMaxVal = outMinVal + step;
    }
}

void Chart::ClampSelectionsToWindow() {
    int64_t startMs = 0, endMs = 0;
    ComputeVisibleRange(startMs, endMs);

    auto clampOne = [&](int& sIdx, int& pIdx) {
        if (sIdx < 0 || sIdx >= static_cast<int>(m_series.size())) {
            sIdx = -1;
            pIdx = -1;
            return;
        }
        int first = 0, last = -1;
        VisibleIndexBounds(sIdx, startMs, endMs, first, last);
        if (last < first) {
            pIdx = -1;
        } else if (pIdx < first) {
            pIdx = first;
        } else if (pIdx > last) {
            pIdx = last;
        }
    };

    if (m_focusedSeries >= 0) {
        clampOne(m_focusedSeries, m_focusedPoint);
    }
    if (m_hoveredSeries >= 0) {
        clampOne(m_hoveredSeries, m_hoveredPoint);
        if (m_hoveredPoint < 0) {
            m_hasHover = false;
        }
    }
}

// ── Formatting & Colours ────────────────────────────────────────

COLORREF Chart::SeriesColor(const ChartSeries& s, const ColorPalette& c) const {
    switch (s.role) {
    case ChartSeriesRole::Accent:  return c.accent;
    case ChartSeriesRole::Info:    return c.info;
    case ChartSeriesRole::Success: return c.success;
    case ChartSeriesRole::Warning: return c.warning;
    case ChartSeriesRole::Error:   return c.error;
    }
    return c.accent;
}

std::wstring Chart::EffectiveUnit(int seriesIdx) const {
    if (seriesIdx >= 0 && seriesIdx < static_cast<int>(m_series.size()) &&
        !m_series[static_cast<size_t>(seriesIdx)].unit.empty()) {
        return m_series[static_cast<size_t>(seriesIdx)].unit;
    }
    return m_unit;
}

bool Chart::WindowHasRepeatedLocalHour(int64_t startMs, int64_t endMs) const {
    if (endMs <= startMs) return false;
    SYSTEMTIME stStart{}, stEnd{};
    int offStart = 0, offEnd = 0;
    if (!ToConfiguredLocalTime(startMs, m_timeConfig, stStart, offStart) ||
        !ToConfiguredLocalTime(endMs, m_timeConfig, stEnd, offEnd)) {
        return false;
    }
    // DST fallback decreases UTC offset (for example -04:00 -> -05:00), creating a repeated local hour.
    return offEnd < offStart;
}

std::wstring Chart::FormatTimestamp(int64_t timestampMs, bool includeDate, bool includeOffset,
                                    bool includeSeconds) const {
    SYSTEMTIME local{};
    int offsetMin = 0;
    if (!ToConfiguredLocalTime(timestampMs, m_timeConfig, local, offsetMin)) {
        return L"";
    }
    const wchar_t* locale = m_timeConfig.localeName.empty()
        ? LOCALE_NAME_USER_DEFAULT
        : m_timeConfig.localeName.c_str();

    wchar_t timeBuf[64]{};
    const DWORD timeFlags = includeSeconds ? 0u : TIME_NOSECONDS;
    if (GetTimeFormatEx(locale, timeFlags, &local, nullptr, timeBuf, 64) == 0) {
        if (includeSeconds) {
            swprintf(timeBuf, 64, L"%02u:%02u:%02u", local.wHour, local.wMinute, local.wSecond);
        } else {
            swprintf(timeBuf, 64, L"%02u:%02u", local.wHour, local.wMinute);
        }
    }

    std::wstring out;
    if (includeDate) {
        wchar_t dateBuf[64]{};
        if (GetDateFormatEx(locale, DATE_SHORTDATE, &local, nullptr, dateBuf, 64, nullptr) == 0) {
            swprintf(dateBuf, 64, L"%04u-%02u-%02u", local.wYear, local.wMonth, local.wDay);
        }
        out = std::wstring(dateBuf) + L" " + timeBuf;
    } else {
        out = timeBuf;
    }
    if (includeOffset) {
        out += FormatUtcOffset(offsetMin);
    }
    return out;
}

std::wstring Chart::FormatValue(double val, const std::wstring& unit, bool highPrecision) const {
    wchar_t buf[64]{};
    if (highPrecision) {
        swprintf(buf, 64, L"%.4f", val);
        std::wstring num(buf);
        const size_t dot = num.find(L'.');
        if (dot != std::wstring::npos) {
            while (!num.empty() && num.back() == L'0') {
                num.pop_back();
            }
            if (!num.empty() && num.back() == L'.') {
                num.pop_back();
            }
        }
        if (num == L"-0") {
            num = L"0";
        }
        if (!unit.empty()) {
            num += L' ';
            num += unit;
        }
        return num;
    }
    const double rounded = std::round(val);
    if (std::abs(val - rounded) < 0.05) {
        swprintf(buf, 64, L"%.0f", rounded);
    } else {
        swprintf(buf, 64, L"%.1f", val);
    }
    std::wstring out(buf);
    if (!unit.empty()) {
        out += L' ';
        out += unit;
    }
    return out;
}

ChartReadout Chart::BuildReadout(int seriesIdx, int pointIdx) const {
    ChartReadout r;
    if (seriesIdx < 0 || seriesIdx >= static_cast<int>(m_series.size())) {
        return r;
    }
    const auto& s = m_series[static_cast<size_t>(seriesIdx)];
    if (pointIdx < 0 || pointIdx >= static_cast<int>(s.points.size())) {
        return r;
    }
    int64_t startMs = 0, endMs = 0;
    ComputeVisibleRange(startMs, endMs);
    const bool repeatedHour = WindowHasRepeatedLocalHour(startMs, endMs);

    const auto& pt = s.points[static_cast<size_t>(pointIdx)];
    r.valid          = true;
    r.seriesIndex    = seriesIdx;
    r.pointIndex     = pointIdx;
    r.timestampMs    = pt.timestampMs;
    r.value          = pt.value;
    r.seriesName     = s.name;
    r.unit           = EffectiveUnit(seriesIdx);
    r.formattedTime  = FormatTimestamp(pt.timestampMs, true, repeatedHour, true);
    r.formattedValue = FormatValue(pt.value, r.unit, true);
    return r;
}

ChartReadout Chart::FocusedReadout() const {
    if (!m_hasFocus) return {};
    return BuildReadout(m_focusedSeries, m_focusedPoint);
}

ChartReadout Chart::HoveredReadout() const {
    if (!m_hasHover) return {};
    return BuildReadout(m_hoveredSeries, m_hoveredPoint);
}

ChartReadout Chart::ActiveReadout() const {
    if (m_hasFocus && m_focusedSeries >= 0 && m_focusedPoint >= 0) {
        return FocusedReadout();
    }
    if (m_hasHover && m_hoveredSeries >= 0 && m_hoveredPoint >= 0) {
        return HoveredReadout();
    }
    return {};
}

std::wstring Chart::ActiveLegendTooltip() const {
    if (m_hoveredLegendIndex >= 0 &&
        m_hoveredLegendIndex < static_cast<int>(m_lastLegendSlots.size()) &&
        m_lastLegendSlots[static_cast<size_t>(m_hoveredLegendIndex)].truncated) {
        return m_lastLegendSlots[static_cast<size_t>(m_hoveredLegendIndex)].fullText;
    }
    return {};
}

// ── UIA Helpers ─────────────────────────────────────────────────

std::wstring Chart::UiaRootValue() const {
    const auto r = ActiveReadout();
    if (r.valid) {
        return r.seriesName + L": " + r.formattedValue + L" at " + r.formattedTime;
    }
    // If no active focus/hover, report latest point of first non-empty series or "No data".
    int64_t startMs = 0, endMs = 0;
    ComputeVisibleRange(startMs, endMs);
    for (int s = 0; s < static_cast<int>(m_series.size()); ++s) {
        int first = 0, last = -1;
        VisibleIndexBounds(s, startMs, endMs, first, last);
        if (last >= first) {
            const auto fallback = BuildReadout(s, last);
            return fallback.seriesName + L": " + fallback.formattedValue + L" at " + fallback.formattedTime;
        }
    }
    return L"No data";
}

std::wstring Chart::UiaSeriesName(int seriesIndex) const {
    if (seriesIndex < 0 || seriesIndex >= static_cast<int>(m_series.size())) {
        return L"";
    }
    const auto& s = m_series[static_cast<size_t>(seriesIndex)];
    const std::wstring u = EffectiveUnit(seriesIndex);
    if (u.empty()) {
        return s.name;
    }
    return s.name + L" (" + u + L")";
}

std::wstring Chart::UiaSeriesValue(int seriesIndex) const {
    if (seriesIndex < 0 || seriesIndex >= static_cast<int>(m_series.size())) {
        return L"No data";
    }
    if (m_hasFocus && m_focusedSeries == seriesIndex && m_focusedPoint >= 0) {
        const auto r = BuildReadout(seriesIndex, m_focusedPoint);
        if (r.valid) {
            return r.formattedValue + L" at " + r.formattedTime;
        }
    }
    int64_t startMs = 0, endMs = 0;
    ComputeVisibleRange(startMs, endMs);
    int first = 0, last = -1;
    VisibleIndexBounds(seriesIndex, startMs, endMs, first, last);
    if (last >= first) {
        const auto r = BuildReadout(seriesIndex, last);
        if (r.valid) {
            return r.formattedValue + L" at " + r.formattedTime;
        }
    }
    return L"No data";
}

D2D1_RECT_F Chart::UiaSeriesBoundsScreen(int seriesIndex) const {
    if (!m_hwnd) return D2D1::RectF(0, 0, 0, 0);
    RECT rc{};
    GetWindowRect(m_hwnd, &rc);
    if (!m_lastMetrics.valid || seriesIndex < 0) {
        return D2D1::RectF(static_cast<float>(rc.left), static_cast<float>(rc.top),
                           static_cast<float>(rc.right), static_cast<float>(rc.bottom));
    }
    return D2D1::RectF(
        static_cast<float>(rc.left) + m_lastMetrics.plotRect.left,
        static_cast<float>(rc.top)  + m_lastMetrics.plotRect.top,
        static_cast<float>(rc.left) + m_lastMetrics.plotRect.right,
        static_cast<float>(rc.top)  + m_lastMetrics.plotRect.bottom);
}

void Chart::NotifyUiaValueChanged(int seriesIdx) {
    if (!m_uiaProvider || !UiaClientsAreListening()) {
        return;
    }
    VARIANT empty{};
    VariantInit(&empty);

    VARIANT rootVal{};
    VariantInit(&rootVal);
    std::wstring rv = UiaRootValue();
    rootVal.vt      = VT_BSTR;
    rootVal.bstrVal = SysAllocString(rv.c_str());
    UiaRaiseAutomationPropertyChangedEvent(
        static_cast<IRawElementProviderSimple*>(m_uiaProvider),
        UIA_ValueValuePropertyId, empty, rootVal);
    VariantClear(&rootVal);

    if (seriesIdx >= 0 && seriesIdx < static_cast<int>(m_series.size())) {
        auto* child = m_uiaProvider->GetOrCreateChild(seriesIdx);
        if (child) {
            VARIANT childVal{};
            VariantInit(&childVal);
            std::wstring cv = UiaSeriesValue(seriesIdx);
            childVal.vt      = VT_BSTR;
            childVal.bstrVal = SysAllocString(cv.c_str());
            UiaRaiseAutomationPropertyChangedEvent(
                static_cast<IRawElementProviderSimple*>(child),
                UIA_ValueValuePropertyId, empty, childVal);
            VariantClear(&childVal);
            if (m_hasFocus && m_focusedSeries == seriesIdx) {
                UiaRaiseAutomationEvent(
                    static_cast<IRawElementProviderSimple*>(child),
                    UIA_AutomationFocusChangedEventId);
            }
        }
    }
}

bool Chart::FocusSeries(int seriesIndex) {
    if (m_hwnd && GetCurrentThreadId() != GetWindowThreadProcessId(m_hwnd, nullptr)) {
        return SendMessageW(m_hwnd, kMsgFocusSeries, static_cast<WPARAM>(seriesIndex), 0) == kFocusAcquired;
    }
    if (seriesIndex < 0 || seriesIndex >= static_cast<int>(m_series.size())) {
        return false;
    }
    m_focusedSeries = seriesIndex;
    int64_t startMs = 0, endMs = 0;
    ComputeVisibleRange(startMs, endMs);
    int first = 0, last = -1;
    VisibleIndexBounds(seriesIndex, startMs, endMs, first, last);
    if (last >= first) {
        if (m_focusedPoint < first || m_focusedPoint > last) {
            m_focusedPoint = last;
        }
    } else {
        m_focusedPoint = -1;
    }
    bool gotOsFocus = false;
    if (m_hwnd && IsWindowVisible(m_hwnd) && IsWindowEnabled(m_hwnd)) {
        HWND rootWnd = GetAncestor(m_hwnd, GA_ROOT);
        if (!rootWnd || IsWindowEnabled(rootWnd)) {
            ::SetFocus(m_hwnd);
            gotOsFocus = (::GetFocus() == m_hwnd);
        }
    }
    if (gotOsFocus) {
        m_hasFocus = true;
    }
    Repaint();
    NotifyUiaValueChanged(seriesIndex);
    if (gotOsFocus && m_uiaProvider && UiaClientsAreListening()) {
        if (auto* child = m_uiaProvider->GetOrCreateChild(seriesIndex)) {
            UiaRaiseAutomationEvent(static_cast<IRawElementProviderSimple*>(child),
                                    UIA_AutomationFocusChangedEventId);
        }
    }
    return gotOsFocus;
}

bool Chart::QueryUiaFocusedElement(std::wstring& outName, std::vector<int>& outRuntimeId, bool& outHasFocus) {
    outName.clear();
    outRuntimeId.clear();
    outHasFocus = false;
    if (!m_hwnd) return false;
    if (!m_uiaProvider) {
        m_uiaProvider = new ChartUiaProvider(this);
    }
    ComPtr<IRawElementProviderFragment> frag;
    if (FAILED(m_uiaProvider->GetFocus(&frag)) || !frag) return false;

    SAFEARRAY* psa = nullptr;
    if (SUCCEEDED(frag->GetRuntimeId(&psa)) && psa) {
        LONG lb = 0, ub = -1;
        if (SUCCEEDED(SafeArrayGetLBound(psa, 1, &lb)) && SUCCEEDED(SafeArrayGetUBound(psa, 1, &ub))) {
            for (LONG i = lb; i <= ub; ++i) {
                int v = 0;
                if (SUCCEEDED(SafeArrayGetElement(psa, &i, &v))) {
                    outRuntimeId.push_back(v);
                }
            }
        }
        SafeArrayDestroy(psa);
    }

    ComPtr<IRawElementProviderSimple> simple;
    if (SUCCEEDED(frag.As(&simple)) && simple) {
        VARIANT vName;
        VariantInit(&vName);
        if (SUCCEEDED(simple->GetPropertyValue(UIA_NamePropertyId, &vName)) &&
            vName.vt == VT_BSTR && vName.bstrVal) {
            outName = vName.bstrVal;
        }
        VariantClear(&vName);

        VARIANT vFocus;
        VariantInit(&vFocus);
        if (SUCCEEDED(simple->GetPropertyValue(UIA_HasKeyboardFocusPropertyId, &vFocus)) &&
            vFocus.vt == VT_BOOL) {
            outHasFocus = (vFocus.boolVal == VARIANT_TRUE);
        }
        VariantClear(&vFocus);
    }
    return true;
}

// ── Interaction (Always Over Original Unreduced Visible Samples) ─

void Chart::UpdateHoverAt(int x, int y) {
    m_hoverPos = {x, y};

    // Check truncated legend slots first so hovering an ellipsized name shows its full-text tooltip.
    const float hfx = static_cast<float>(x);
    const float hfy = static_cast<float>(y);
    int hitLegend = -1;
    for (int i = 0; i < static_cast<int>(m_lastLegendSlots.size()); ++i) {
        const auto& slot = m_lastLegendSlots[static_cast<size_t>(i)];
        if (slot.truncated &&
            hfx >= slot.bounds.left && hfx <= slot.bounds.right &&
            hfy >= slot.bounds.top && hfy <= slot.bounds.bottom) {
            hitLegend = i;
            break;
        }
    }
    if (hitLegend >= 0) {
        m_hoveredLegendIndex = hitLegend;
        m_hasHover           = false;
        m_hoveredSeries      = -1;
        m_hoveredPoint       = -1;
        Repaint();
        return;
    }
    m_hoveredLegendIndex = -1;

    int64_t startMs = 0, endMs = 0;
    double minVal = 0.0, maxVal = 1.0;
    D2D1_RECT_F plot = D2D1::RectF(0, 0, 0, 0);

    // Reuse cached painted frame metrics when valid so WM_MOUSEMOVE stays O(S * log N).
    if (m_lastMetrics.valid) {
        plot    = m_lastMetrics.plotRect;
        startMs = m_lastMetrics.minTimestampMs;
        endMs   = m_lastMetrics.maxTimestampMs;
        minVal  = m_lastMetrics.minValue;
        maxVal  = m_lastMetrics.maxValue;
    } else {
        ComputeVisibleRange(startMs, endMs);
        ComputeValueRange(startMs, endMs, minVal, maxVal);
        if (m_hwnd) {
            RECT cr{};
            GetClientRect(m_hwnd, &cr);
            const float leftPad   = Dpi::ScaleF(56.0f, m_dpi);
            const float rightPad  = Dpi::ScaleF(16.0f, m_dpi);
            const float topPad    = Dpi::ScaleF(36.0f, m_dpi);
            const float bottomPad = Dpi::ScaleF(34.0f, m_dpi);
            plot = D2D1::RectF(leftPad, topPad,
                               (std::max)(leftPad + 1.0f, static_cast<float>(cr.right) - rightPad),
                               (std::max)(topPad + 1.0f, static_cast<float>(cr.bottom) - bottomPad));
        }
    }

    const float plotW = plot.right - plot.left;
    const float plotH = plot.bottom - plot.top;
    if (plotW <= 1.0f || plotH <= 1.0f || endMs <= startMs || maxVal <= minVal) {
        m_hasHover = false;
        return;
    }

    const float fx = static_cast<float>(x);
    const float fy = static_cast<float>(y);
    const double tFrac = (std::max)(0.0, (std::min)(1.0, static_cast<double>(fx - plot.left) / plotW));
    const int64_t targetTs = startMs + static_cast<int64_t>(std::llround(tFrac * static_cast<double>(endMs - startMs)));

    int bestSeries = -1;
    int bestPoint  = -1;
    double bestDx  = (std::numeric_limits<double>::max)();
    double bestDy  = (std::numeric_limits<double>::max)();

    auto considerIndex = [&](int s, int idx, const std::vector<ChartPoint>& pts) {
        const auto& pt = pts[static_cast<size_t>(idx)];
        const double px = plot.left +
            (static_cast<double>(pt.timestampMs - startMs) / static_cast<double>(endMs - startMs)) * plotW;
        const double py = plot.bottom - ((pt.value - minVal) / (maxVal - minVal)) * plotH;
        const double dx = std::abs(px - fx);
        const double dy = std::abs(py - fy);

        // Primary key: nearest X within 1px tie tolerance; secondary key: nearest Y (handles crossing/equal-time).
        constexpr double kTiePx = 1.0;
        const bool better = (bestSeries < 0) || (dx + kTiePx < bestDx) ||
                            (std::abs(dx - bestDx) <= kTiePx && dy + 0.5 < bestDy);
        if (better) {
            bestSeries = s;
            bestPoint  = idx;
            bestDx     = dx;
            bestDy     = dy;
        }
    };

    for (int s = 0; s < static_cast<int>(m_series.size()); ++s) {
        int first = 0, last = -1;
        VisibleIndexBounds(s, startMs, endMs, first, last);
        if (last < first) continue;
        const auto& pts = m_series[static_cast<size_t>(s)].points;

        auto beginIt = pts.begin() + first;
        auto endIt   = pts.begin() + last + 1;
        auto it = std::lower_bound(beginIt, endIt, targetTs,
            [](const ChartPoint& p, int64_t ts) { return p.timestampMs < ts; });

        // Include the full equal-timestamp run at `it` and the full equal-timestamp run before `it`.
        if (it != endIt) {
            const int64_t eqTs = it->timestampMs;
            for (auto cur = it; cur != endIt && cur->timestampMs == eqTs; ++cur) {
                considerIndex(s, static_cast<int>(std::distance(pts.begin(), cur)), pts);
            }
        }
        if (it != beginIt) {
            auto prev = it - 1;
            const int64_t prevTs = prev->timestampMs;
            while (true) {
                considerIndex(s, static_cast<int>(std::distance(pts.begin(), prev)), pts);
                if (prev == beginIt) break;
                --prev;
                if (prev->timestampMs != prevTs) break;
            }
        }
    }

    if (bestSeries >= 0 && bestPoint >= 0) {
        m_hasHover      = true;
        m_hoveredSeries = bestSeries;
        m_hoveredPoint  = bestPoint;
    } else {
        m_hasHover      = false;
        m_hoveredSeries = -1;
        m_hoveredPoint  = -1;
    }
    Repaint();
}

void Chart::MoveKeyboardPoint(int delta) {
    if (m_series.empty()) return;
    int64_t startMs = 0, endMs = 0;
    ComputeVisibleRange(startMs, endMs);

    if (m_focusedSeries < 0 || m_focusedSeries >= static_cast<int>(m_series.size())) {
        m_focusedSeries = 0;
    }
    int first = 0, last = -1;
    VisibleIndexBounds(m_focusedSeries, startMs, endMs, first, last);
    if (last < first) {
        m_focusedPoint = -1;
        return;
    }
    if (m_focusedPoint < first || m_focusedPoint > last) {
        m_focusedPoint = last;
    } else {
        m_focusedPoint = (std::max)(first, (std::min)(last, m_focusedPoint + delta));
    }
    Repaint();
    NotifyUiaValueChanged(m_focusedSeries);
}

void Chart::MoveKeyboardSeries(int delta) {
    const int count = static_cast<int>(m_series.size());
    if (count <= 0) return;
    int64_t startMs = 0, endMs = 0;
    ComputeVisibleRange(startMs, endMs);

    int64_t anchorTs = endMs;
    if (m_focusedSeries >= 0 && m_focusedSeries < count &&
        m_focusedPoint >= 0 && m_focusedPoint < static_cast<int>(m_series[static_cast<size_t>(m_focusedSeries)].points.size())) {
        anchorTs = m_series[static_cast<size_t>(m_focusedSeries)].points[static_cast<size_t>(m_focusedPoint)].timestampMs;
    }

    int target = (m_focusedSeries < 0) ? 0 : (std::max)(0, (std::min)(count - 1, m_focusedSeries + delta));
    m_focusedSeries = target;

    int first = 0, last = -1;
    VisibleIndexBounds(target, startMs, endMs, first, last);
    if (last < first) {
        m_focusedPoint = -1;
    } else {
        const auto& pts = m_series[static_cast<size_t>(target)].points;
        auto beginIt = pts.begin() + first;
        auto endIt   = pts.begin() + last + 1;
        auto it = std::lower_bound(beginIt, endIt, anchorTs,
            [](const ChartPoint& p, int64_t ts) { return p.timestampMs < ts; });
        if (it == endIt) {
            m_focusedPoint = last;
        } else if (it == beginIt) {
            m_focusedPoint = first;
        } else {
            auto prevIt = it - 1;
            const int64_t dCur  = std::abs(it->timestampMs - anchorTs);
            const int64_t dPrev = std::abs(prevIt->timestampMs - anchorTs);
            m_focusedPoint = static_cast<int>(std::distance(pts.begin(), (dPrev <= dCur) ? prevIt : it));
        }
    }
    Repaint();
    NotifyUiaValueChanged(m_focusedSeries);
}

void Chart::JumpKeyboardEndpoint(bool toEnd) {
    if (m_series.empty()) return;
    int64_t startMs = 0, endMs = 0;
    ComputeVisibleRange(startMs, endMs);
    if (m_focusedSeries < 0 || m_focusedSeries >= static_cast<int>(m_series.size())) {
        m_focusedSeries = 0;
    }
    int first = 0, last = -1;
    VisibleIndexBounds(m_focusedSeries, startMs, endMs, first, last);
    if (last < first) {
        m_focusedPoint = -1;
        return;
    }
    m_focusedPoint = toEnd ? last : first;
    Repaint();
    NotifyUiaValueChanged(m_focusedSeries);
}

// ── Rendering ───────────────────────────────────────────────────

void Chart::OnPaint() {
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

    const auto& c = Theme::Colors();
    const bool highContrast = Theme::IsHighContrast();
    const D2D1_SIZE_F size = m_rt->GetSize();

    m_lastDrawnPoints     = 0;
    m_lastLegendItemCount = 0;
    m_lastLegendSlots.clear();
    m_lastXLabels.clear();
    m_lastYLabels.clear();

    m_rt->BeginDraw();
    m_rt->Clear(ToD2DColor(c.surface));

    const float padOuter  = Dpi::ScaleF(8.0f, m_dpi);
    const float legendH   = Dpi::ScaleF(28.0f, m_dpi);
    const float yAxisW    = Dpi::ScaleF(48.0f, m_dpi);
    const float xAxisH    = Dpi::ScaleF(26.0f, m_dpi);
    const float rightPad  = Dpi::ScaleF(16.0f, m_dpi);
    const float cardR     = Dpi::ScaleF(4.0f, m_dpi);

    // Outer card border (1px crisp half-pixel aligned)
    const D2D1_RECT_F cardRc = D2D1::RectF(0.5f, 0.5f, size.width - 0.5f, size.height - 0.5f);
    const D2D1_ROUNDED_RECT cardRounded = D2D1::RoundedRect(cardRc, cardR, cardR);
    m_solidBrush->SetColor(ToD2DColor(c.border, highContrast ? 1.0f : 0.45f));
    m_rt->DrawRoundedRectangle(cardRounded, m_solidBrush.Get(), 1.0f);

    const D2D1_RECT_F plotRc = D2D1::RectF(
        padOuter + yAxisW,
        padOuter + legendH,
        (std::max)(padOuter + yAxisW + 1.0f, size.width - rightPad),
        (std::max)(padOuter + legendH + 1.0f, size.height - padOuter - xAxisH));

    const float plotW = plotRc.right - plotRc.left;
    const float plotH = plotRc.bottom - plotRc.top;
    m_lastPlotWidthPx = (std::max)(1, static_cast<int>(std::ceil(plotW)));

    int64_t startMs = 0, endMs = 0;
    ComputeVisibleRange(startMs, endMs);
    double minVal = 0.0, maxVal = 100.0;
    ComputeValueRange(startMs, endMs, minVal, maxVal);

    m_lastMetrics.plotRect       = plotRc;
    m_lastMetrics.minTimestampMs = startMs;
    m_lastMetrics.maxTimestampMs = endMs;
    m_lastMetrics.minValue       = minVal;
    m_lastMetrics.maxValue       = maxVal;
    m_lastMetrics.valid          = (plotW > 1.0f && plotH > 1.0f);

    // ── Y-Axis Unit Caption & UTC Zone Caption (top row) ────────
    IDWriteTextFormat* axisFmt = m_monoCaptionFmt ? m_monoCaptionFmt.Get() : m_captionFmt.Get();
    const float legendRowH = Dpi::ScaleF(18.0f, m_dpi);
    const std::wstring topUnit = EffectiveUnit(0);
    if (axisFmt && !topUnit.empty()) {
        D2D1_RECT_F unitRc = D2D1::RectF(
            padOuter, padOuter,
            plotRc.left - Dpi::ScaleF(6.0f, m_dpi), padOuter + legendRowH);
        m_solidBrush->SetColor(ToD2DColor(highContrast ? c.text : c.textSecondary));
        axisFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
        axisFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        axisFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        m_rt->DrawText(topUnit.c_str(), static_cast<UINT32>(topUnit.size()),
                       axisFmt, unitRc, m_solidBrush.Get());
        m_lastYLabels.push_back(ChartAxisLabel{topUnit, unitRc, false});
    }

    float legendMaxRight = plotRc.right;
    if (axisFmt && m_timeConfig.useUtc && !m_timeConfig.timeZone.has_value()) {
        const wchar_t* utcTxt = L"UTC";
        const float utcW = Dpi::ScaleF(28.0f, m_dpi);
        D2D1_RECT_F utcRc = D2D1::RectF(plotRc.right - utcW, padOuter, plotRc.right, padOuter + legendRowH);
        m_solidBrush->SetColor(ToD2DColor(highContrast ? c.text : c.textSecondary));
        axisFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
        axisFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        axisFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        m_rt->DrawText(utcTxt, 3, axisFmt, utcRc, m_solidBrush.Get());
        legendMaxRight = utcRc.left - Dpi::ScaleF(8.0f, m_dpi);
    }

    // ── Legend Strip (top, filled swatch for area + latest value, ellipsis on overflow) ──
    if (m_captionFmt && !m_series.empty()) {
        float lx = plotRc.left;
        const float ly = padOuter;
        const float swatchW = Dpi::ScaleF(14.0f, m_dpi);
        const float swatchH = Dpi::ScaleF(8.0f, m_dpi);
        const float gap     = Dpi::ScaleF(6.0f, m_dpi);
        const float itemGap = Dpi::ScaleF(16.0f, m_dpi);
        const float availW  = (std::max)(1.0f, legendMaxRight - plotRc.left);
        const int   nSeries = static_cast<int>(m_series.size());

        ComPtr<IDWriteInlineObject> ellipsisSign;
        if (RenderContext::DWrite()) {
            RenderContext::DWrite()->CreateEllipsisTrimmingSign(m_captionFmt.Get(), &ellipsisSign);
        }

        auto measureText = [&](const std::wstring& txt) -> float {
            ComPtr<IDWriteTextLayout> layout;
            if (RenderContext::DWrite() &&
                SUCCEEDED(RenderContext::DWrite()->CreateTextLayout(
                    txt.c_str(), static_cast<UINT32>(txt.size()),
                    m_captionFmt.Get(), availW, legendRowH, &layout))) {
                DWRITE_TEXT_METRICS tm{};
                if (SUCCEEDED(layout->GetMetrics(&tm))) {
                    return std::ceil(tm.widthIncludingTrailingWhitespace) + 2.0f;
                }
            }
            return Dpi::ScaleF(48.0f, m_dpi);
        };

        std::vector<std::wstring> fullLabels(static_cast<size_t>(nSeries));
        std::vector<std::wstring> labels(static_cast<size_t>(nSeries));
        std::vector<float>        widths(static_cast<size_t>(nSeries), 0.0f);
        float totalNaturalW = 0.0f;
        for (int s = 0; s < nSeries; ++s) {
            const auto& series = m_series[static_cast<size_t>(s)];
            int first = 0, last = -1;
            VisibleIndexBounds(s, startMs, endMs, first, last);
            std::wstring fullLabel = series.name;
            if (last >= first) {
                fullLabel += L"  ";
                fullLabel += FormatValue(series.points[static_cast<size_t>(last)].value, EffectiveUnit(s));
            }
            fullLabels[static_cast<size_t>(s)] = fullLabel;
            labels[static_cast<size_t>(s)]     = std::move(fullLabel);
            widths[static_cast<size_t>(s)]     = measureText(labels[static_cast<size_t>(s)]);
            totalNaturalW += swatchW + gap + widths[static_cast<size_t>(s)] + 2.0f;
            if (s > 0) totalNaturalW += itemGap;
        }

        // If full labels with values overflow, fall back to series names first.
        if (totalNaturalW > availW) {
            totalNaturalW = 0.0f;
            for (int s = 0; s < nSeries; ++s) {
                labels[static_cast<size_t>(s)] = m_series[static_cast<size_t>(s)].name;
                widths[static_cast<size_t>(s)] = measureText(labels[static_cast<size_t>(s)]);
                totalNaturalW += swatchW + gap + widths[static_cast<size_t>(s)] + 2.0f;
                if (s > 0) totalNaturalW += itemGap;
            }
        }

        // If names still overflow, allocate bounded equal slots with ellipsis trimming so no series is dropped.
        const float compactGap = (totalNaturalW > availW) ? Dpi::ScaleF(8.0f, m_dpi) : itemGap;
        const float maxSlotW   = (nSeries > 0)
            ? (std::max)(swatchW + gap + Dpi::ScaleF(12.0f, m_dpi),
                         (availW - compactGap * static_cast<float>(nSeries - 1)) / static_cast<float>(nSeries))
            : availW;

        for (int s = 0; s < nSeries; ++s) {
            const auto& series = m_series[static_cast<size_t>(s)];
            const COLORREF rawCol = SeriesColor(series, c);
            const COLORREF col = highContrast ? rawCol : Theme::EnsureContrast(rawCol, c.surface, 3.0f);
            const float midY = ly + legendRowH * 0.5f;

            const float remaining = legendMaxRight - lx;
            if (remaining < swatchW + 2.0f) {
                break;
            }
            const float naturalTextW = widths[static_cast<size_t>(s)] + 2.0f;
            const float maxTextW = (totalNaturalW > availW)
                ? (std::max)(1.0f, (std::min)(maxSlotW, remaining) - swatchW - gap)
                : (std::min)(naturalTextW, (std::max)(1.0f, remaining - swatchW - gap));

            auto* style = m_strokeStyles[s % 4].Get();
            if (series.style == ChartSeriesStyle::FilledArea) {
                const D2D1_RECT_F swRc = D2D1::RectF(lx, midY - swatchH * 0.5f, lx + swatchW, midY + swatchH * 0.5f);
                m_solidBrush->SetColor(ToD2DColor(col, highContrast ? 0.35f : 0.24f));
                m_rt->FillRectangle(swRc, m_solidBrush.Get());
                m_solidBrush->SetColor(ToD2DColor(col));
                m_rt->DrawLine(D2D1::Point2F(swRc.left, swRc.top + 1.0f),
                               D2D1::Point2F(swRc.right, swRc.top + 1.0f),
                               m_solidBrush.Get(), Dpi::ScaleF(2.0f, m_dpi), style);
            } else {
                m_solidBrush->SetColor(ToD2DColor(col));
                m_rt->DrawLine(D2D1::Point2F(lx, midY), D2D1::Point2F(lx + swatchW, midY),
                               m_solidBrush.Get(), Dpi::ScaleF(2.0f, m_dpi), style);
            }

            const std::wstring& label = labels[static_cast<size_t>(s)];
            m_solidBrush->SetColor(ToD2DColor(c.text));
            m_captionFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            m_captionFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_captionFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

            if (RenderContext::DWrite() && maxTextW < naturalTextW) {
                ComPtr<IDWriteTextLayout> layout;
                if (SUCCEEDED(RenderContext::DWrite()->CreateTextLayout(
                        label.c_str(), static_cast<UINT32>(label.size()),
                        m_captionFmt.Get(), maxTextW, legendRowH, &layout))) {
                    DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                    layout->SetTrimming(&trim, ellipsisSign.Get());
                    m_rt->DrawTextLayout(D2D1::Point2F(lx + swatchW + gap, ly), layout.Get(), m_solidBrush.Get());
                }
            } else {
                D2D1_RECT_F tr = D2D1::RectF(lx + swatchW + gap, ly, lx + swatchW + gap + maxTextW, ly + legendRowH);
                m_rt->DrawText(label.c_str(), static_cast<UINT32>(label.size()),
                               m_captionFmt.Get(), tr, m_solidBrush.Get());
            }

            const D2D1_RECT_F slotRc = D2D1::RectF(lx, ly, lx + swatchW + gap + maxTextW, ly + legendRowH);
            const bool isTruncated = (maxTextW < naturalTextW) || (label != fullLabels[static_cast<size_t>(s)]);
            m_lastLegendSlots.push_back(ChartLegendSlot{fullLabels[static_cast<size_t>(s)], slotRc, isTruncated});
            ++m_lastLegendItemCount;
            lx += swatchW + gap + maxTextW + compactGap;
        }
    }

    // Check if any series has visible data
    bool hasVisibleData = false;
    for (int s = 0; s < static_cast<int>(m_series.size()); ++s) {
        int first = 0, last = -1;
        VisibleIndexBounds(s, startMs, endMs, first, last);
        if (last >= first) {
            hasVisibleData = true;
            break;
        }
    }

    // ── Y-Axis Labels (monospace, right-aligned) ────────────────
    constexpr int kYTicks = 4;
    const float yLabelH = Dpi::ScaleF(14.0f, m_dpi);
    if (axisFmt) {
        for (int i = 0; i <= kYTicks; ++i) {
            const double frac = static_cast<double>(i) / static_cast<double>(kYTicks);
            const double val  = minVal + frac * (maxVal - minVal);
            const float  py   = std::floor(plotRc.bottom - static_cast<float>(frac) * plotH) + 0.5f;

            const std::wstring lbl = FormatValue(val, L"");
            D2D1_RECT_F yRect = D2D1::RectF(
                padOuter, py - yLabelH * 0.5f,
                plotRc.left - Dpi::ScaleF(6.0f, m_dpi), py + yLabelH * 0.5f);
            bool overlaps = false;
            for (const auto& existing : m_lastYLabels) {
                if (RectsIntersect(yRect, existing.bounds, 1.0f)) {
                    overlaps = true;
                    break;
                }
            }
            if (!overlaps && yRect.top >= 0.0f && yRect.bottom <= size.height) {
                m_solidBrush->SetColor(ToD2DColor(highContrast ? c.text : c.textSecondary));
                axisFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
                axisFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                axisFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                m_rt->DrawText(lbl.c_str(), static_cast<UINT32>(lbl.size()),
                               axisFmt, yRect, m_solidBrush.Get());
                m_lastYLabels.push_back(ChartAxisLabel{lbl, yRect, false});
            }
        }
    }

    // ── X-Axis Ticks (Nice Even Intervals + Tick Marks + Collision Avoidance) ──
    const float axisX = std::floor(plotRc.left) + 0.5f;
    const float axisY = std::floor(plotRc.bottom) + 0.5f;
    if (axisFmt && endMs > startMs) {
        static constexpr int64_t kNiceTimeSteps[] = {
            1000LL, 2000LL, 5000LL, 10000LL, 15000LL, 30000LL,
            60000LL, 120000LL, 300000LL, 600000LL, 900000LL, 1800000LL,
            3600000LL, 7200000LL, 21600000LL, 43200000LL, 86400000LL,
        };
        const int64_t spanMs = endMs - startMs;
        int64_t stepMs = kNiceTimeSteps[sizeof(kNiceTimeSteps) / sizeof(kNiceTimeSteps[0]) - 1];
        for (int64_t candStep : kNiceTimeSteps) {
            if (spanMs / candStep <= 6) {
                stepMs = candStep;
                break;
            }
        }

        struct CandidateTick {
            int64_t tsMs = 0;
            float   x    = 0.0f;
            bool    isRollover = false;
            int     priority   = 0;
        };
        std::vector<CandidateTick> cands;
        int64_t firstTick = ((startMs + stepMs - 1) / stepMs) * stepMs;
        if (firstTick < startMs) firstTick += stepMs;

        SYSTEMTIME prevLocal{};
        bool hasPrevLocal = false;
        for (int64_t ts = firstTick; ts <= endMs && cands.size() < 12; ts += stepMs) {
            const double frac = static_cast<double>(ts - startMs) / static_cast<double>(spanMs);
            const float  tx   = plotRc.left + static_cast<float>(frac) * plotW;

            SYSTEMTIME curLocal{};
            int offMin = 0;
            bool rollover = false;
            if (ToConfiguredLocalTime(ts, m_timeConfig, curLocal, offMin)) {
                if (hasPrevLocal &&
                    (curLocal.wYear != prevLocal.wYear ||
                     curLocal.wMonth != prevLocal.wMonth ||
                     curLocal.wDay != prevLocal.wDay)) {
                    rollover = true;
                }
                prevLocal    = curLocal;
                hasPrevLocal = true;
            }
            cands.push_back(CandidateTick{ts, tx, rollover, rollover ? 3 : 1});
        }

        // Fallback to 5 evenly-spaced ticks when the window has fewer than 2 round multiples.
        if (cands.size() < 2) {
            cands.clear();
            hasPrevLocal = false;
            constexpr int kFallbackTicks = 5;
            for (int i = 0; i < kFallbackTicks; ++i) {
                const double frac = static_cast<double>(i) / static_cast<double>(kFallbackTicks - 1);
                const int64_t ts  = startMs + static_cast<int64_t>(std::llround(frac * static_cast<double>(spanMs)));
                const float   tx  = plotRc.left + static_cast<float>(frac) * plotW;
                SYSTEMTIME curLocal{};
                int offMin = 0;
                bool rollover = false;
                if (ToConfiguredLocalTime(ts, m_timeConfig, curLocal, offMin)) {
                    if (hasPrevLocal &&
                        (curLocal.wYear != prevLocal.wYear ||
                         curLocal.wMonth != prevLocal.wMonth ||
                         curLocal.wDay != prevLocal.wDay)) {
                        rollover = true;
                    }
                    prevLocal    = curLocal;
                    hasPrevLocal = true;
                }
                cands.push_back(CandidateTick{ts, tx, rollover, rollover ? 3 : 1});
            }
        }

        if (!cands.empty()) {
            if (cands.front().priority < 2) cands.front().priority = 2;
            if (cands.back().priority < 2)  cands.back().priority  = 2;
        }

        std::vector<size_t> order(cands.size());
        for (size_t i = 0; i < order.size(); ++i) order[i] = i;
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
            return cands[a].priority > cands[b].priority;
        });

        const float tickH     = Dpi::ScaleF(4.0f, m_dpi);
        const float xLabelTop = plotRc.bottom + tickH + Dpi::ScaleF(2.0f, m_dpi);
        const float xLabelBot = (std::min)(size.height - 1.0f, xLabelTop + Dpi::ScaleF(16.0f, m_dpi));

        for (size_t idx : order) {
            const auto& ct = cands[idx];
            const std::wstring lbl = FormatTimestamp(ct.tsMs, ct.isRollover, false);
            if (lbl.empty()) continue;

            float textW = Dpi::ScaleF(36.0f, m_dpi);
            ComPtr<IDWriteTextLayout> layout;
            if (RenderContext::DWrite() &&
                SUCCEEDED(RenderContext::DWrite()->CreateTextLayout(
                    lbl.c_str(), static_cast<UINT32>(lbl.size()),
                    axisFmt, size.width, xLabelBot - xLabelTop, &layout))) {
                DWRITE_TEXT_METRICS tm{};
                if (SUCCEEDED(layout->GetMetrics(&tm))) {
                    textW = std::ceil(tm.widthIncludingTrailingWhitespace) + 2.0f;
                }
            }

            // Center every label on its tick; clamp endpoints inward only as far as needed to fit.
            float left = ct.x - textW * 0.5f;
            if (left < padOuter) left = padOuter;
            if (left + textW > size.width - padOuter) left = size.width - padOuter - textW;
            if (left < 0.0f) continue;

            D2D1_RECT_F lr = D2D1::RectF(left, xLabelTop, left + textW, xLabelBot);
            bool collides = false;
            for (const auto& placed : m_lastXLabels) {
                if (RectsIntersect(lr, placed.bounds, Dpi::ScaleF(4.0f, m_dpi))) {
                    collides = true;
                    break;
                }
            }
            if (collides) continue;

            // Draw crisp 1px tick mark at the exact sample timestamp X.
            const float tickX = std::floor(ct.x) + 0.5f;
            m_solidBrush->SetColor(ToD2DColor(c.border, highContrast ? 1.0f : 0.7f));
            m_rt->DrawLine(D2D1::Point2F(tickX, axisY), D2D1::Point2F(tickX, axisY + tickH),
                           m_solidBrush.Get(), 1.0f);

            m_solidBrush->SetColor(ToD2DColor(highContrast ? c.text : c.textSecondary));
            axisFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            axisFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            axisFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            m_rt->DrawText(lbl.c_str(), static_cast<UINT32>(lbl.size()),
                           axisFmt, lr, m_solidBrush.Get());
            m_lastXLabels.push_back(ChartAxisLabel{lbl, lr, ct.isRollover});
        }
    }

    auto drawGridAndAxes = [&]() {
        const float gridAlpha = highContrast ? 0.65f : (Theme::IsDark() ? 0.42f : 0.28f);
        m_solidBrush->SetColor(ToD2DColor(c.border, gridAlpha));
        for (int i = 0; i <= kYTicks; ++i) {
            const double frac = static_cast<double>(i) / static_cast<double>(kYTicks);
            const float  py   = std::floor(plotRc.bottom - static_cast<float>(frac) * plotH) + 0.5f;
            m_rt->DrawLine(D2D1::Point2F(plotRc.left, py), D2D1::Point2F(plotRc.right, py),
                           m_solidBrush.Get(), 1.0f);
        }
        m_solidBrush->SetColor(ToD2DColor(c.border, highContrast ? 1.0f : 0.7f));
        m_rt->DrawLine(D2D1::Point2F(axisX, plotRc.top), D2D1::Point2F(axisX, axisY), m_solidBrush.Get(), 1.0f);
        m_rt->DrawLine(D2D1::Point2F(axisX, axisY), D2D1::Point2F(plotRc.right, axisY), m_solidBrush.Get(), 1.0f);
    };

    // ── Empty State ─────────────────────────────────────────────
    if (!hasVisibleData) {
        drawGridAndAxes();
        if (m_bodyFmt) {
            const wchar_t* emptyMsg = L"No data";
            m_solidBrush->SetColor(ToD2DColor(highContrast ? c.text : c.textSecondary));
            m_bodyFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            m_bodyFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_rt->DrawText(emptyMsg, static_cast<UINT32>(wcslen(emptyMsg)),
                           m_bodyFmt.Get(), plotRc, m_solidBrush.Get());
        }
    } else if (endMs > startMs && maxVal > minVal) {
        // ── Plot Series (Clipped strictly to plotRc) ────────────
        m_rt->PushAxisAlignedClip(plotRc, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

        const int numCols = (std::max)(1, static_cast<int>(std::ceil(plotW)));
        const double invTimeSpan  = 1.0 / static_cast<double>(endMs - startMs);
        const double invValueSpan = 1.0 / (maxVal - minVal);
        const float strokeW = Dpi::ScaleF(highContrast ? 2.5f : 2.0f, m_dpi);

        struct PreparedSeries {
            int                        seriesIndex = 0;
            COLORREF                   strokeCol   = 0;
            ChartSeriesStyle           style       = ChartSeriesStyle::Line;
            std::vector<ReducedColumn> cols;
        };
        std::vector<PreparedSeries> prepared;
        prepared.reserve(m_series.size());

        for (int s = 0; s < static_cast<int>(m_series.size()); ++s) {
            int first = 0, last = -1;
            VisibleIndexBounds(s, startMs, endMs, first, last);
            if (last < first) continue;

            const auto& series = m_series[static_cast<size_t>(s)];
            const auto& pts    = series.points;
            const COLORREF rawCol = SeriesColor(series, c);
            const COLORREF strokeCol = highContrast
                ? rawCol
                : Theme::EnsureContrast(rawCol, c.surface, 3.0f);

            PreparedSeries ps;
            ps.seriesIndex = s;
            ps.strokeCol   = strokeCol;
            ps.style       = series.style;
            ps.cols.reserve(static_cast<size_t>(numCols));

            int curCol = -1;
            double sumY = 0.0;
            int countInCol = 0;
            float colMinY = 0.0f;
            float colMaxY = 0.0f;
            float colX    = 0.0f;

            auto flushCol = [&]() {
                if (countInCol <= 0) return;
                const float meanY = static_cast<float>(sumY / static_cast<double>(countInCol));
                const float dMin = std::abs(colMinY - meanY);
                const float dMax = std::abs(colMaxY - meanY);
                const float repY = (dMin >= dMax) ? colMinY : colMaxY;
                const bool hasWick = (colMaxY - colMinY) > 1.0f;
                ps.cols.push_back(ReducedColumn{colX, repY, colMinY, colMaxY, hasWick});
            };

            for (int i = first; i <= last; ++i) {
                double val = pts[static_cast<size_t>(i)].value;
                if (s == m_animSeriesIndex && i == last && m_pointAnimProgress < 1.0f && i > first) {
                    const double prevVal = pts[static_cast<size_t>(i - 1)].value;
                    val = prevVal + (val - prevVal) * static_cast<double>(m_pointAnimProgress);
                }
                const double tFrac = static_cast<double>(pts[static_cast<size_t>(i)].timestampMs - startMs) * invTimeSpan;
                const float px = plotRc.left + static_cast<float>(tFrac) * plotW;
                const float py = plotRc.bottom - static_cast<float>((val - minVal) * invValueSpan) * plotH;
                const int colIdx = (std::max)(0, (std::min)(numCols - 1, static_cast<int>(std::floor(px - plotRc.left))));

                if (colIdx != curCol) {
                    flushCol();
                    curCol     = colIdx;
                    colX       = px;
                    colMinY    = py;
                    colMaxY    = py;
                    sumY       = py;
                    countInCol = 1;
                } else {
                    colMinY = (std::min)(colMinY, py);
                    colMaxY = (std::max)(colMaxY, py);
                    sumY   += py;
                    ++countInCol;
                }
            }
            flushCol();
            m_lastDrawnPoints = (std::max)(m_lastDrawnPoints, ps.cols.size());
            prepared.push_back(std::move(ps));
        }

        // Pass 1: Filled areas under curves
        for (const auto& ps : prepared) {
            if (ps.style == ChartSeriesStyle::FilledArea && ps.cols.size() >= 2 && RenderContext::D2D()) {
                ComPtr<ID2D1PathGeometry> areaGeom;
                if (SUCCEEDED(RenderContext::D2D()->CreatePathGeometry(&areaGeom))) {
                    ComPtr<ID2D1GeometrySink> sink;
                    if (SUCCEEDED(areaGeom->Open(&sink))) {
                        sink->BeginFigure(D2D1::Point2F(ps.cols.front().x, plotRc.bottom), D2D1_FIGURE_BEGIN_FILLED);
                        for (const auto& col : ps.cols) {
                            sink->AddLine(D2D1::Point2F(col.x, col.repY));
                        }
                        sink->AddLine(D2D1::Point2F(ps.cols.back().x, plotRc.bottom));
                        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                        sink->Close();
                        m_solidBrush->SetColor(ToD2DColor(ps.strokeCol, highContrast ? 0.22f : 0.16f));
                        m_rt->FillGeometry(areaGeom.Get(), m_solidBrush.Get());
                    }
                }
            }
        }

        // Pass 2: Gridlines and axes drawn over area fills so dark-theme levels stay crisp
        m_rt->PopAxisAlignedClip();
        drawGridAndAxes();
        m_rt->PushAxisAlignedClip(plotRc, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

        // Pass 3: Spike wicks and distinct per-series stroke polylines on top of gridlines
        for (const auto& ps : prepared) {
            if (ps.cols.size() == 1) {
                const float dotR = Dpi::ScaleF(3.5f, m_dpi);
                m_solidBrush->SetColor(ToD2DColor(ps.strokeCol));
                m_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ps.cols[0].x, ps.cols[0].repY), dotR, dotR),
                                  m_solidBrush.Get());
            } else if (ps.cols.size() >= 2 && RenderContext::D2D()) {
                m_solidBrush->SetColor(ToD2DColor(ps.strokeCol, highContrast ? 1.0f : 0.75f));
                for (const auto& col : ps.cols) {
                    if (col.hasWick) {
                        const float wx = std::floor(col.x) + 0.5f;
                        m_rt->DrawLine(D2D1::Point2F(wx, col.minY), D2D1::Point2F(wx, col.maxY),
                                       m_solidBrush.Get(), 1.0f);
                    }
                }

                ComPtr<ID2D1PathGeometry> lineGeom;
                if (SUCCEEDED(RenderContext::D2D()->CreatePathGeometry(&lineGeom))) {
                    ComPtr<ID2D1GeometrySink> sink;
                    if (SUCCEEDED(lineGeom->Open(&sink))) {
                        sink->BeginFigure(D2D1::Point2F(ps.cols.front().x, ps.cols.front().repY),
                                          D2D1_FIGURE_BEGIN_HOLLOW);
                        for (size_t i = 1; i < ps.cols.size(); ++i) {
                            sink->AddLine(D2D1::Point2F(ps.cols[i].x, ps.cols[i].repY));
                        }
                        sink->EndFigure(D2D1_FIGURE_END_OPEN);
                        sink->Close();
                        m_solidBrush->SetColor(ToD2DColor(ps.strokeCol));
                        auto* strokeStyle = m_strokeStyles[ps.seriesIndex % 4].Get();
                        m_rt->DrawGeometry(lineGeom.Get(), m_solidBrush.Get(), strokeW, strokeStyle);
                    }
                }
            }
        }

        // ── Active Hover / Focus Crosshair & Callout ────────────
        const auto readout = ActiveReadout();
        if (readout.valid && readout.timestampMs >= startMs && readout.timestampMs <= endMs) {
            const double tFrac = static_cast<double>(readout.timestampMs - startMs) * invTimeSpan;
            const float cx = std::floor(plotRc.left + static_cast<float>(tFrac) * plotW) + 0.5f;
            const float cy = plotRc.bottom - static_cast<float>((readout.value - minVal) * invValueSpan) * plotH;

            m_solidBrush->SetColor(ToD2DColor(c.border, highContrast ? 1.0f : 0.7f));
            m_rt->DrawLine(D2D1::Point2F(cx, plotRc.top), D2D1::Point2F(cx, plotRc.bottom),
                           m_solidBrush.Get(), 1.0f);

            const COLORREF ptCol = SeriesColor(m_series[static_cast<size_t>(readout.seriesIndex)], c);
            const float markerR = Dpi::ScaleF(4.0f, m_dpi);
            m_solidBrush->SetColor(ToD2DColor(c.surface));
            m_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), markerR + 1.5f, markerR + 1.5f),
                              m_solidBrush.Get());
            m_solidBrush->SetColor(ToD2DColor(ptCol));
            m_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), markerR, markerR),
                              m_solidBrush.Get());

            if (m_captionFmt) {
                const std::wstring tipText =
                    readout.seriesName + L": " + readout.formattedValue + L"\n" + readout.formattedTime;
                const float tipPad = Dpi::ScaleF(6.0f, m_dpi);
                float tipW = Dpi::ScaleF(120.0f, m_dpi);
                float tipH = Dpi::ScaleF(32.0f, m_dpi);
                ComPtr<IDWriteTextLayout> tipLayout;
                if (RenderContext::DWrite() &&
                    SUCCEEDED(RenderContext::DWrite()->CreateTextLayout(
                        tipText.c_str(), static_cast<UINT32>(tipText.size()),
                        m_captionFmt.Get(), plotW * 0.8f, plotH * 0.8f, &tipLayout))) {
                    DWRITE_TEXT_METRICS tm{};
                    if (SUCCEEDED(tipLayout->GetMetrics(&tm))) {
                        tipW = std::ceil(tm.widthIncludingTrailingWhitespace) + tipPad * 2.0f;
                        tipH = std::ceil(tm.height) + tipPad * 2.0f;
                    }
                }

                float tx = cx + Dpi::ScaleF(8.0f, m_dpi);
                if (tx + tipW > plotRc.right - 2.0f) {
                    tx = cx - Dpi::ScaleF(8.0f, m_dpi) - tipW;
                }
                if (tx < plotRc.left + 2.0f) tx = plotRc.left + 2.0f;
                float ty = plotRc.top + Dpi::ScaleF(4.0f, m_dpi);
                if (ty + tipH > plotRc.bottom - 2.0f) ty = (std::max)(plotRc.top, plotRc.bottom - tipH - 2.0f);

                const D2D1_RECT_F tipRc = D2D1::RectF(tx, ty, tx + tipW, ty + tipH);
                const D2D1_ROUNDED_RECT tipRounded = D2D1::RoundedRect(tipRc, cardR, cardR);
                m_solidBrush->SetColor(ToD2DColor(highContrast ? c.background : c.surfaceHigh));
                m_rt->FillRoundedRectangle(tipRounded, m_solidBrush.Get());
                m_solidBrush->SetColor(ToD2DColor(c.border));
                m_rt->DrawRoundedRectangle(tipRounded, m_solidBrush.Get(), 1.0f);

                m_solidBrush->SetColor(ToD2DColor(c.text));
                m_captionFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                m_captionFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                m_captionFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                D2D1_RECT_F tipTextRc = D2D1::RectF(
                    tipRc.left + tipPad, tipRc.top + tipPad * 0.5f,
                    tipRc.right - tipPad, tipRc.bottom - tipPad * 0.5f);
                m_rt->DrawText(tipText.c_str(), static_cast<UINT32>(tipText.size()),
                               m_captionFmt.Get(), tipTextRc, m_solidBrush.Get());
            }
        }

        m_rt->PopAxisAlignedClip();
    }

    // ── Truncated Legend Full-Text Tooltip (DESIGN.md §4) ───────
    if (m_captionFmt && m_hoveredLegendIndex >= 0 &&
        m_hoveredLegendIndex < static_cast<int>(m_lastLegendSlots.size()) &&
        m_lastLegendSlots[static_cast<size_t>(m_hoveredLegendIndex)].truncated) {
        const auto& slot = m_lastLegendSlots[static_cast<size_t>(m_hoveredLegendIndex)];
        const float tipPad = Dpi::ScaleF(6.0f, m_dpi);
        const float maxTipW = (std::max)(Dpi::ScaleF(40.0f, m_dpi), size.width - padOuter * 2.0f - tipPad * 2.0f);
        const float maxTipH = (std::max)(Dpi::ScaleF(24.0f, m_dpi), size.height - slot.bounds.bottom - padOuter - tipPad);

        // Configure wrapped text format BEFORE measuring so measurement and draw share one layout.
        m_captionFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        m_captionFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        m_captionFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);

        float tipTextW = maxTipW;
        float tipTextH = Dpi::ScaleF(16.0f, m_dpi);
        ComPtr<IDWriteTextLayout> tipLayout;
        if (RenderContext::DWrite() &&
            SUCCEEDED(RenderContext::DWrite()->CreateTextLayout(
                slot.fullText.c_str(), static_cast<UINT32>(slot.fullText.size()),
                m_captionFmt.Get(), maxTipW, maxTipH, &tipLayout))) {
            DWRITE_TEXT_METRICS tm{};
            if (SUCCEEDED(tipLayout->GetMetrics(&tm))) {
                tipTextW = (std::min)(maxTipW, std::ceil(tm.widthIncludingTrailingWhitespace) + 2.0f);
                tipTextH = (std::min)(maxTipH, std::ceil(tm.height) + 2.0f);
            }
        }
        const float boxW = tipTextW + tipPad * 2.0f;
        const float boxH = tipTextH + tipPad;
        float tx = slot.bounds.left;
        if (tx + boxW > size.width - padOuter) tx = size.width - padOuter - boxW;
        if (tx < padOuter) tx = padOuter;
        const float ty = slot.bounds.bottom + Dpi::ScaleF(2.0f, m_dpi);
        const D2D1_RECT_F tipRc = D2D1::RectF(tx, ty, tx + boxW, (std::min)(size.height - padOuter, ty + boxH));
        const D2D1_ROUNDED_RECT tipRounded = D2D1::RoundedRect(tipRc, cardR, cardR);
        m_solidBrush->SetColor(ToD2DColor(c.surfaceHigh));
        m_rt->FillRoundedRectangle(tipRounded, m_solidBrush.Get());
        m_solidBrush->SetColor(ToD2DColor(c.border, highContrast ? 1.0f : 0.85f));
        m_rt->DrawRoundedRectangle(tipRounded, m_solidBrush.Get(), 1.0f);
        m_solidBrush->SetColor(ToD2DColor(c.text));
        if (tipLayout) {
            m_rt->DrawTextLayout(D2D1::Point2F(tipRc.left + tipPad, tipRc.top + tipPad * 0.5f),
                                 tipLayout.Get(), m_solidBrush.Get());
        } else {
            const D2D1_RECT_F tipTextRc = D2D1::RectF(
                tipRc.left + tipPad, tipRc.top + tipPad * 0.5f,
                tipRc.right - tipPad, tipRc.bottom - tipPad * 0.5f);
            m_rt->DrawText(slot.fullText.c_str(), static_cast<UINT32>(slot.fullText.size()),
                           m_captionFmt.Get(), tipTextRc, m_solidBrush.Get());
        }
    }

    // ── Keyboard Focus Ring (DESIGN.md §9: 2px accent ring with 1px offset) ──
    if (m_hasFocus) {
        const float focusOff = Dpi::ScaleF(1.0f, m_dpi);
        const float focusW   = Dpi::ScaleF(2.0f, m_dpi);
        const float inset    = focusOff + focusW * 0.5f;
        const D2D1_RECT_F focusRc = D2D1::RectF(
            inset, inset, size.width - inset, size.height - inset);
        const COLORREF focusCol = highContrast
            ? c.accent
            : Theme::EnsureContrast(c.accent, c.surface, 3.0f);
        m_solidBrush->SetColor(ToD2DColor(focusCol));
        m_rt->DrawRoundedRectangle(D2D1::RoundedRect(focusRc, cardR, cardR), m_solidBrush.Get(), focusW);
    }

    m_paintHr = m_rt->EndDraw();
    if (m_paintHr == D2DERR_RECREATE_TARGET) {
        ReleaseDeviceResources();
    }
}

// ── Window Procedure ────────────────────────────────────────────

LRESULT CALLBACK Chart::ChartProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    Chart* self = nullptr;
    if (msg == WM_NCCREATE) {
        const auto* cs = std::bit_cast<const CREATESTRUCTW*>(lp);
        self = static_cast<Chart*>(cs->lpCreateParams);
        SetPropW(hwnd, kChartSelfProp, static_cast<HANDLE>(self));
        self->m_hwnd = hwnd;
        return TRUE;
    }
    self = static_cast<Chart*>(GetPropW(hwnd, kChartSelfProp));
    if (!self) {
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(hwnd, &ps);
        self->OnPaint();
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE:
        if (self->m_hwndRt) {
            self->m_hwndRt->Resize(D2D1::SizeU(
                (std::max)(1u, static_cast<UINT32>(LOWORD(lp))),
                (std::max)(1u, static_cast<UINT32>(HIWORD(lp)))));
        }
        return 0;
    case WM_GETDLGCODE:
        return DLGC_WANTARROWS;
    case kMsgFocusSeries:
        return self->FocusSeries(static_cast<int>(wp)) ? kFocusAcquired : kFocusBlocked;
    case kMsgFocusRoot: {
        if (IsWindowVisible(hwnd) && IsWindowEnabled(hwnd)) {
            HWND rootWnd = GetAncestor(hwnd, GA_ROOT);
            if (!rootWnd || IsWindowEnabled(rootWnd)) {
                ::SetFocus(hwnd);
                if (::GetFocus() == hwnd) return kFocusAcquired;
            }
        }
        return kFocusBlocked;
    }
    case WM_GETOBJECT:
        if (static_cast<long>(lp) == UiaRootObjectId) {
            if (!self->m_uiaProvider) {
                self->m_uiaProvider = new ChartUiaProvider(self);
            }
            return UiaReturnRawElementProvider(
                hwnd, wp, lp, static_cast<IRawElementProviderSimple*>(self->m_uiaProvider));
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_SETFOCUS:
        self->m_hasFocus = true;
        if (!self->m_series.empty()) {
            if (self->m_focusedSeries < 0 || self->m_focusedSeries >= static_cast<int>(self->m_series.size())) {
                self->m_focusedSeries = 0;
            }
            int64_t sMs = 0, eMs = 0;
            self->ComputeVisibleRange(sMs, eMs);
            int first = 0, last = -1;
            self->VisibleIndexBounds(self->m_focusedSeries, sMs, eMs, first, last);
            if (last >= first && (self->m_focusedPoint < first || self->m_focusedPoint > last)) {
                self->m_focusedPoint = last;
            }
        }
        self->Repaint();
        self->NotifyUiaValueChanged(self->m_focusedSeries);
        return 0;
    case WM_KILLFOCUS:
        self->m_hasFocus = false;
        self->Repaint();
        return 0;
    case WM_KEYDOWN:
        switch (wp) {
        case VK_LEFT:   self->MoveKeyboardPoint(-1); return 0;
        case VK_RIGHT:  self->MoveKeyboardPoint(1);  return 0;
        case VK_UP:     self->MoveKeyboardSeries(-1); return 0;
        case VK_DOWN:   self->MoveKeyboardSeries(1);  return 0;
        case VK_HOME:   self->JumpKeyboardEndpoint(false); return 0;
        case VK_END:    self->JumpKeyboardEndpoint(true);  return 0;
        case VK_ESCAPE:
            self->m_hasFocus = false;
            self->m_hasHover = false;
            self->Repaint();
            return 0;
        default:
            break;
        }
        break;
    case WM_MOUSEMOVE: {
        self->UpdateHoverAt(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        TRACKMOUSEEVENT tme{};
        tme.cbSize    = sizeof(tme);
        tme.dwFlags   = TME_LEAVE;
        tme.hwndTrack = hwnd;
        TrackMouseEvent(&tme);
        return 0;
    }
    case WM_MOUSELEAVE:
        self->m_hasHover           = false;
        self->m_hoveredSeries      = -1;
        self->m_hoveredPoint       = -1;
        self->m_hoveredLegendIndex = -1;
        self->Repaint();
        return 0;
    case WM_SETTINGCHANGE:
        if (wp == SPI_SETCLIENTAREAANIMATION) {
            self->RefreshReducedMotion();
        }
        return 0;
    case WM_NCDESTROY:
        self->m_hwnd = nullptr;
        RemovePropW(hwnd, kChartSelfProp);
        return DefWindowProcW(hwnd, msg, wp, lp);
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace rui
