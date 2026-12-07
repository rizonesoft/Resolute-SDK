// Chart control tests: model, lifecycle, dense-column spike/trough reduction,
// pointer hover & keyboard navigation, native UI Automation, 100k-point frame
// budget, high contrast + dash patterns, reduced motion, locale/midnight/DST
// axis formatting, and offscreen golden rendering. D01 T01 §5.

#include <catch2/catch_test_macros.hpp>

#include <resolute/animation.h>
#include <resolute/controls/chart.h>
#include <resolute/dpi.h>
#include <resolute/render.h>
#include <resolute/theme.h>

#include "ui_host.h"

#include <d2d1.h>
#include <oleauto.h>
#include <uiautomation.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

constexpr int kChannelTolerance = 8;

struct ChartImage {
    UINT                  w = 0;
    UINT                  h = 0;
    std::vector<uint32_t> px;  // BGRA top-down
};

IWICImagingFactory* ChartWic() {
    static ComPtr<IWICImagingFactory> factory = [] {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        ComPtr<IWICImagingFactory> f;
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
        return f;
    }();
    return factory.Get();
}

bool SaveChartPng(const std::filesystem::path& path, const ChartImage& img) {
    std::filesystem::create_directories(path.parent_path());
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> enc;
    ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(ChartWic()->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) ||
        FAILED(ChartWic()->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) ||
        FAILED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
        FAILED(enc->CreateNewFrame(&frame, nullptr)) || FAILED(frame->Initialize(nullptr)) ||
        FAILED(frame->SetSize(img.w, img.h))) {
        return false;
    }
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(frame->SetPixelFormat(&fmt)) || fmt != GUID_WICPixelFormat32bppBGRA) {
        return false;
    }
    const UINT stride = img.w * 4;
    if (FAILED(frame->WritePixels(img.h, stride, stride * img.h,
                                  reinterpret_cast<BYTE*>(const_cast<uint32_t*>(img.px.data()))))) {
        return false;
    }
    return SUCCEEDED(frame->Commit()) && SUCCEEDED(enc->Commit());
}

bool LoadChartPng(const std::filesystem::path& path, ChartImage& img) {
    ComPtr<IWICBitmapDecoder> dec;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> conv;
    if (FAILED(ChartWic()->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                     WICDecodeMetadataCacheOnDemand, &dec)) ||
        FAILED(dec->GetFrame(0, &frame)) || FAILED(ChartWic()->CreateFormatConverter(&conv)) ||
        FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone,
                                nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return false;
    }
    conv->GetSize(&img.w, &img.h);
    img.px.assign(static_cast<size_t>(img.w) * img.h, 0);
    return SUCCEEDED(conv->CopyPixels(nullptr, img.w * 4, img.w * img.h * 4,
                                      reinterpret_cast<BYTE*>(img.px.data())));
}

ChartImage RenderChartOffscreen(rui::Chart& chart, UINT w, UINT h) {
    ChartImage img{w, h, {}};
    ComPtr<IWICBitmap> bmp;
    REQUIRE(SUCCEEDED(ChartWic()->CreateBitmap(w, h, GUID_WICPixelFormat32bppPBGRA,
                                               WICBitmapCacheOnLoad, &bmp)));
    auto props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
    ComPtr<ID2D1RenderTarget> rt;
    REQUIRE(SUCCEEDED(rui::RenderContext::D2D()->CreateWicBitmapRenderTarget(bmp.Get(), props, &rt)));
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    REQUIRE(chart.RenderTo(rt.Get()));
    img.px.assign(static_cast<size_t>(w) * h, 0);
    REQUIRE(SUCCEEDED(bmp->CopyPixels(nullptr, w * 4, w * h * 4, reinterpret_cast<BYTE*>(img.px.data()))));
    return img;
}

int DiffPixelCount(const ChartImage& a, const ChartImage& b, int tol = kChannelTolerance) {
    if (a.w != b.w || a.h != b.h) return -1;
    int diffs = 0;
    for (size_t i = 0; i < a.px.size(); ++i) {
        const uint32_t pa = a.px[i];
        const uint32_t pb = b.px[i];
        const int db = std::abs(static_cast<int>(pa & 0xFFu) - static_cast<int>(pb & 0xFFu));
        const int dg = std::abs(static_cast<int>((pa >> 8u) & 0xFFu) - static_cast<int>((pb >> 8u) & 0xFFu));
        const int dr = std::abs(static_cast<int>((pa >> 16u) & 0xFFu) - static_cast<int>((pb >> 16u) & 0xFFu));
        if (db > tol || dg > tol || dr > tol) {
            ++diffs;
        }
    }
    return diffs;
}

COLORREF PixelAt(const ChartImage& img, int x, int y) {
    x = (std::max)(0, (std::min)(x, static_cast<int>(img.w) - 1));
    y = (std::max)(0, (std::min)(y, static_cast<int>(img.h) - 1));
    const uint32_t p = img.px[static_cast<size_t>(y) * img.w + static_cast<size_t>(x)];
    return RGB((p >> 16u) & 0xFFu, (p >> 8u) & 0xFFu, p & 0xFFu);
}

int ColorDistance(COLORREF a, COLORREF b) {
    return (std::max)({
        std::abs(static_cast<int>(GetRValue(a)) - static_cast<int>(GetRValue(b))),
        std::abs(static_cast<int>(GetGValue(a)) - static_cast<int>(GetGValue(b))),
        std::abs(static_cast<int>(GetBValue(a)) - static_cast<int>(GetBValue(b))),
    });
}

bool RectsIntersect(const D2D1_RECT_F& a, const D2D1_RECT_F& b) {
    return a.left < b.right && a.right > b.left && a.top < b.bottom && a.bottom > b.top;
}

bool ShouldUpdateGoldens() {
    const char* env = std::getenv("RESOLUTE_UPDATE_GOLDENS");
    return env && env[0] == '1';
}

// 2026-06-15 12:00:00 UTC in milliseconds.
constexpr int64_t kBaseTimeMs = 1781524800000LL;

struct ScopedChartTheme {
    rui::Theme::Mode savedMode = rui::Theme::GetMode();
    bool             savedDark = rui::Theme::IsDark();

    ScopedChartTheme() {
        rui::Theme::Init();
        rui::Theme::ApplySystemAccent(std::nullopt);
    }
    ~ScopedChartTheme() {
        rui::Theme::SetSystemQueryHooks(nullptr, nullptr);
        rui::Chart::SetReducedMotionQueryHook(nullptr);
        rui::Theme::ApplySystemAccent(std::nullopt);
        while (rui::Theme::GetMode() != savedMode) {
            rui::Theme::Toggle();
        }
        rui::Theme::SetDark(savedDark);
    }
};

struct FakeChartHc {
    bool     active        = false;
    COLORREF window        = RGB(0x04, 0x08, 0x0C);
    COLORREF windowText    = RGB(0xF8, 0xF4, 0xE0);
    COLORREF highlight     = RGB(0x10, 0xB0, 0xE0);
    COLORREF highlightText = RGB(0x00, 0x00, 0x00);
    COLORREF btnText       = RGB(0xE8, 0xD8, 0xA0);
    COLORREF btnFace       = RGB(0x18, 0x20, 0x28);
    COLORREF grayText      = RGB(0x88, 0x98, 0xA8);
    COLORREF hotlight      = RGB(0x40, 0xF0, 0x80);
};

FakeChartHc g_chartHc;

bool ChartHcQuery() { return g_chartHc.active; }

COLORREF ChartSysColorQuery(int idx) {
    switch (idx) {
    case COLOR_WINDOW:        return g_chartHc.window;
    case COLOR_WINDOWTEXT:    return g_chartHc.windowText;
    case COLOR_HIGHLIGHT:     return g_chartHc.highlight;
    case COLOR_HIGHLIGHTTEXT: return g_chartHc.highlightText;
    case COLOR_BTNTEXT:       return g_chartHc.btnText;
    case COLOR_BTNFACE:       return g_chartHc.btnFace;
    case COLOR_GRAYTEXT:      return g_chartHc.grayText;
    case COLOR_HOTLIGHT:      return g_chartHc.hotlight;
    default:                  return g_chartHc.window;
    }
}

bool g_reducedMotion = false;
bool ReducedMotionQuery() { return g_reducedMotion; }

// Minimal COM UIA property-changed event handler for testing notifications.
class ValueChangedSpy final : public IUIAutomationPropertyChangedEventHandler {
public:
    std::atomic<int> callCount{0};
    std::wstring     lastValue;

    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_refCount; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG r = --m_refCount;
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_INVALIDARG;
        *ppv = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IUIAutomationPropertyChangedEventHandler)) {
            *ppv = static_cast<IUIAutomationPropertyChangedEventHandler*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE HandlePropertyChangedEvent(
        IUIAutomationElement* /*sender*/, PROPERTYID propertyId, VARIANT newValue) override {
        if (propertyId == UIA_ValueValuePropertyId) {
            ++callCount;
            if (newValue.vt == VT_BSTR && newValue.bstrVal) {
                lastValue = newValue.bstrVal;
            }
        }
        return S_OK;
    }

private:
    std::atomic<ULONG> m_refCount{1};
};

void PopulateGoldenChart(rui::Chart& chart, bool dark, int dpi) {
    rui::Theme::SetDark(dark);
    chart.SetTitle(L"Memory Usage");
    chart.SetUnit(L"MB");
    rui::ChartTimeConfig cfg;
    cfg.localeName = L"en-US";
    cfg.useUtc     = true;
    chart.SetTimeConfig(cfg);
    chart.SetTimeWindowMs(300000);
    chart.SetVisibleTimeRange(kBaseTimeMs, kBaseTimeMs + 300000);
    chart.SetValueRange(0.0, 100.0);

    rui::ChartSeries working;
    working.name  = L"Working Set";
    working.unit  = L"MB";
    working.style = rui::ChartSeriesStyle::FilledArea;
    working.role  = rui::ChartSeriesRole::Accent;
    working.points = {
        {kBaseTimeMs + 0,      22.0},
        {kBaseTimeMs + 60000,  48.0},
        {kBaseTimeMs + 120000, 35.0},
        {kBaseTimeMs + 180000, 74.0},
        {kBaseTimeMs + 240000, 62.0},
        {kBaseTimeMs + 300000, 84.0},
    };

    rui::ChartSeries commit;
    commit.name  = L"Commit Size";
    commit.unit  = L"MB";
    commit.style = rui::ChartSeriesStyle::Line;
    commit.role  = rui::ChartSeriesRole::Info;
    commit.points = {
        {kBaseTimeMs + 0,      38.0},
        {kBaseTimeMs + 60000,  42.0},
        {kBaseTimeMs + 120000, 56.0},
        {kBaseTimeMs + 180000, 52.0},
        {kBaseTimeMs + 240000, 78.0},
        {kBaseTimeMs + 300000, 70.0},
    };

    chart.AddSeries(working);
    chart.AddSeries(commit);
    chart.UpdateDpi(dpi);
}

} // namespace

// ── 1. Model, NaN/Inf rejection, ordering, and live lifecycle ───

TEST_CASE("Chart model round-trip, NaN/Inf rejection, ordering, and lifecycle", "[ui][chart]") {
    ScopedChartTheme themeGuard;
    g_reducedMotion = true;
    rui::Chart::SetReducedMotionQueryHook(&ReducedMotionQuery);

    uitest::HiddenHost host(L"ResoluteChartTestHost");
    REQUIRE(host.ready);
    rui::Chart chart;
    chart.Create(host.hwnd, GetModuleHandleW(nullptr), 4001);
    chart.UpdateDpi(96);
    chart.Resize(0, 0, 480, 240);

    // RenderTo reports failure on null and unbound DC render targets.
    REQUIRE_FALSE(chart.RenderTo(nullptr));
    const D2D1_RENDER_TARGET_PROPERTIES dcProps = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    ComPtr<ID2D1DCRenderTarget> unboundDc;
    REQUIRE(SUCCEEDED(rui::RenderContext::D2D()->CreateDCRenderTarget(&dcProps, &unboundDc)));
    REQUIRE_FALSE(chart.RenderTo(unboundDc.Get()));

    // Empty chart renders safely with "No data" and invalid readout.
    auto emptyImg = RenderChartOffscreen(chart, 480, 240);
    REQUIRE(emptyImg.w == 480);
    REQUIRE_FALSE(chart.ActiveReadout().valid);
    REQUIRE(chart.UiaRootValue() == L"No data");

    // Two-series round-trip with out-of-order and NaN/Inf filtering.
    chart.SetUnit(L"MB");
    chart.SetTimeWindowMs(120000);
    REQUIRE(chart.TimeWindowMs() == 120000);

    rui::ChartSeries s0;
    s0.name  = L"Working Set";
    s0.unit  = L"MB";
    s0.style = rui::ChartSeriesStyle::FilledArea;
    s0.role  = rui::ChartSeriesRole::Accent;
    s0.points = {
        {kBaseTimeMs + 60000, 45.0},
        {kBaseTimeMs + 0,     20.0},
        {kBaseTimeMs + 30000, std::numeric_limits<double>::quiet_NaN()},
        {kBaseTimeMs + 45000, std::numeric_limits<double>::infinity()},
    };
    const int idx0 = chart.AddSeries(s0);
    REQUIRE(idx0 == 0);

    rui::ChartSeries s1;
    s1.name  = L"Commit Size";
    s1.unit  = L"MB";
    s1.style = rui::ChartSeriesStyle::Line;
    s1.role  = rui::ChartSeriesRole::Info;
    s1.points = {{kBaseTimeMs + 0, 50.0}};  // single point
    const int idx1 = chart.AddSeries(s1);
    REQUIRE(idx1 == 1);

    REQUIRE(chart.SeriesCount() == 2);
    const auto* got0 = chart.GetSeries(0);
    const auto* got1 = chart.GetSeries(1);
    REQUIRE(got0 != nullptr);
    REQUIRE(got1 != nullptr);
    REQUIRE(got0->name == L"Working Set");
    REQUIRE(got0->unit == L"MB");
    REQUIRE(got0->points.size() == 2);
    REQUIRE(got0->points[0].timestampMs == kBaseTimeMs);
    REQUIRE(got0->points[1].timestampMs == kBaseTimeMs + 60000);
    REQUIRE(got1->name == L"Commit Size");
    REQUIRE(got1->points.size() == 1);

    // AppendPoint rejects NaN / Inf and keeps non-decreasing order.
    REQUIRE_FALSE(chart.AppendPoint(0, kBaseTimeMs + 10000, std::numeric_limits<double>::quiet_NaN()));
    REQUIRE_FALSE(chart.AppendPoint(0, kBaseTimeMs + 10000, -std::numeric_limits<double>::infinity()));
    REQUIRE(chart.AppendPoint(0, kBaseTimeMs + 30000, 32.0));
    REQUIRE(chart.GetSeries(0)->points.size() == 3);
    REQUIRE(chart.GetSeries(0)->points[1].timestampMs == kBaseTimeMs + 30000);
    REQUIRE(chart.GetSeries(0)->points[1].value == 32.0);

    // Self-aliasing SetSeriesPoints(0, GetSeries(0)->points) must preserve all points.
    const size_t beforeSelfAlias = chart.GetSeries(0)->points.size();
    REQUIRE(chart.SetSeriesPoints(0, chart.GetSeries(0)->points));
    REQUIRE(chart.GetSeries(0)->points.size() == beforeSelfAlias);

    // Distinct sub-decimal values 1 second apart must produce distinct readouts and UIA values.
    rui::Chart precChart;
    precChart.Create(host.hwnd, GetModuleHandleW(nullptr), 4011);
    precChart.UpdateDpi(96);
    precChart.Resize(0, 0, 480, 240);
    rui::ChartTimeConfig precCfg;
    precCfg.localeName = L"en-US";
    precCfg.useUtc     = true;
    precChart.SetTimeConfig(precCfg);
    rui::ChartSeries precSeries;
    precSeries.name = L"Working Set";
    precSeries.unit = L"MB";
    precSeries.points = {
        {kBaseTimeMs + 1000, 42.01},
        {kBaseTimeMs + 2000, 42.04},
    };
    precChart.AddSeries(precSeries);
    SendMessageW(precChart.Handle(), WM_SETFOCUS, 0, 0);
    SendMessageW(precChart.Handle(), WM_KEYDOWN, VK_HOME, 0);
    const auto rPrec0 = precChart.FocusedReadout();
    const auto uiaPrec0 = precChart.UiaRootValue();
    SendMessageW(precChart.Handle(), WM_KEYDOWN, VK_RIGHT, 0);
    const auto rPrec1 = precChart.FocusedReadout();
    const auto uiaPrec1 = precChart.UiaRootValue();
    REQUIRE(rPrec0.formattedValue == L"42.01 MB");
    REQUIRE(rPrec1.formattedValue == L"42.04 MB");
    REQUIRE(rPrec0.formattedTime != rPrec1.formattedTime);
    REQUIRE(uiaPrec0 != uiaPrec1);

    // Single-point and constant-value zero-span scaling must produce valid finite metrics.
    rui::Chart constChart;
    constChart.Create(host.hwnd, GetModuleHandleW(nullptr), 4002);
    constChart.UpdateDpi(96);
    constChart.Resize(0, 0, 360, 180);
    rui::ChartSeries flat;
    flat.name = L"Flat";
    flat.unit = L"MB";
    flat.points = {{kBaseTimeMs, 42.0}, {kBaseTimeMs + 60000, 42.0}};
    constChart.AddSeries(flat);
    RenderChartOffscreen(constChart, 360, 180);
    REQUIRE(constChart.LastPlotMetrics().valid);
    REQUIRE(constChart.LastPlotMetrics().maxValue > constChart.LastPlotMetrics().minValue);

    // Window expiry clamps focused selection into the visible window.
    SendMessageW(chart.Handle(), WM_SETFOCUS, 0, 0);
    SendMessageW(chart.Handle(), WM_KEYDOWN, VK_HOME, 0);
    REQUIRE(chart.FocusedReadout().valid);
    REQUIRE(chart.FocusedReadout().timestampMs == kBaseTimeMs);

    // Append a point 3 minutes later so kBaseTimeMs falls outside the 2-minute window.
    REQUIRE(chart.AppendPoint(0, kBaseTimeMs + 180000, 88.0));
    const auto clamped = chart.FocusedReadout();
    REQUIRE(clamped.valid);
    REQUIRE(clamped.timestampMs >= kBaseTimeMs + 60000);
}

// ── 2. Dense-column spike & trough preservation ─────────────────

TEST_CASE("Chart dense-column reduction preserves peaks and troughs while inspecting original samples", "[ui][chart]") {
    ScopedChartTheme themeGuard;
    rui::Theme::SetDark(false);
    g_reducedMotion = true;
    rui::Chart::SetReducedMotionQueryHook(&ReducedMotionQuery);

    uitest::HiddenHost host(L"ResoluteChartTestHost");
    REQUIRE(host.ready);
    rui::Chart chart;
    chart.Create(host.hwnd, GetModuleHandleW(nullptr), 4003);
    chart.UpdateDpi(96);
    chart.Resize(0, 0, 640, 240);
    chart.SetUnit(L"MB");
    chart.SetVisibleTimeRange(kBaseTimeMs, kBaseTimeMs + 200000);
    chart.SetValueRange(0.0, 100.0);

    rui::ChartSeries dense;
    dense.name  = L"CPU";
    dense.unit  = L"%";
    dense.style = rui::ChartSeriesStyle::Line;
    dense.role  = rui::ChartSeriesRole::Accent;
    dense.points.reserve(2000);
    constexpr int kSpikeIdx  = 1000;
    constexpr int kTroughIdx = 1001;
    for (int i = 0; i < 2000; ++i) {
        double v = 50.0;
        if (i == kSpikeIdx)  v = 95.0;
        if (i == kTroughIdx) v = 5.0;
        dense.points.push_back({kBaseTimeMs + static_cast<int64_t>(i) * 100LL, v});
    }
    chart.AddSeries(dense);

    const auto img = RenderChartOffscreen(chart, 640, 240);
    REQUIRE(chart.LastPlotWidthPx() > 100);
    REQUIRE(chart.LastDrawnPointCount() <= static_cast<size_t>(chart.LastPlotWidthPx()));

    const auto& m = chart.LastPlotMetrics();
    REQUIRE(m.valid);
    const float plotW = m.plotRect.right - m.plotRect.left;
    const float plotH = m.plotRect.bottom - m.plotRect.top;
    const int midX    = static_cast<int>(std::round(m.plotRect.left + 0.5f * plotW));
    const int spikeY  = static_cast<int>(std::round(m.plotRect.bottom - 0.95f * plotH));
    const int troughY = static_cast<int>(std::round(m.plotRect.bottom - 0.05f * plotH));
    const COLORREF bg = rui::Theme::Colors().surface;

    // Both peak and trough pixels inside the same column must be painted (non-background).
    bool sawSpike  = false;
    bool sawTrough = false;
    for (int dx = -2; dx <= 2; ++dx) {
        for (int dy = -2; dy <= 2; ++dy) {
            if (ColorDistance(PixelAt(img, midX + dx, spikeY + dy), bg) > 20)  sawSpike = true;
            if (ColorDistance(PixelAt(img, midX + dx, troughY + dy), bg) > 20) sawTrough = true;
        }
    }
    REQUIRE(sawSpike);
    REQUIRE(sawTrough);

    // Keyboard navigation inspects original unreduced samples (exact spike & trough values).
    SendMessageW(chart.Handle(), WM_SETFOCUS, 0, 0);
    SendMessageW(chart.Handle(), WM_KEYDOWN, VK_HOME, 0);
    for (int i = 0; i < kSpikeIdx; ++i) {
        SendMessageW(chart.Handle(), WM_KEYDOWN, VK_RIGHT, 0);
    }
    const auto spikeRead = chart.FocusedReadout();
    REQUIRE(spikeRead.valid);
    REQUIRE(spikeRead.pointIndex == kSpikeIdx);
    REQUIRE(spikeRead.timestampMs == kBaseTimeMs + static_cast<int64_t>(kSpikeIdx) * 100LL);
    REQUIRE(spikeRead.value == 95.0);

    SendMessageW(chart.Handle(), WM_KEYDOWN, VK_RIGHT, 0);
    const auto troughRead = chart.FocusedReadout();
    REQUIRE(troughRead.valid);
    REQUIRE(troughRead.pointIndex == kTroughIdx);
    REQUIRE(troughRead.timestampMs == kBaseTimeMs + static_cast<int64_t>(kTroughIdx) * 100LL);
    REQUIRE(troughRead.value == 5.0);
}

// ── 3. Pointer hover (crossing tie-break) & keyboard navigation ─

TEST_CASE("Chart pointer hover with crossing tie-break and keyboard navigation", "[ui][chart]") {
    ScopedChartTheme themeGuard;
    rui::Theme::SetDark(true);
    g_reducedMotion = true;
    rui::Chart::SetReducedMotionQueryHook(&ReducedMotionQuery);

    uitest::HiddenHost host(L"ResoluteChartTestHost");
    REQUIRE(host.ready);
    rui::Chart chart;
    chart.Create(host.hwnd, GetModuleHandleW(nullptr), 4004);
    chart.UpdateDpi(96);
    chart.Resize(0, 0, 500, 240);
    chart.SetVisibleTimeRange(kBaseTimeMs, kBaseTimeMs + 40000);
    chart.SetValueRange(0.0, 100.0);

    rui::ChartSeries a;
    a.name  = L"Series A";
    a.unit  = L"MB";
    a.style = rui::ChartSeriesStyle::Line;
    a.role  = rui::ChartSeriesRole::Accent;
    a.points = {
        {kBaseTimeMs + 0,     10.0},
        {kBaseTimeMs + 10000, 30.0},
        {kBaseTimeMs + 20000, 50.0},
        {kBaseTimeMs + 30000, 70.0},
        {kBaseTimeMs + 40000, 90.0},
    };
    rui::ChartSeries b;
    b.name  = L"Series B";
    b.unit  = L"MB";
    b.style = rui::ChartSeriesStyle::Line;
    b.role  = rui::ChartSeriesRole::Info;
    b.points = {
        {kBaseTimeMs + 0,     90.0},
        {kBaseTimeMs + 10000, 70.0},
        {kBaseTimeMs + 20000, 50.0},
        {kBaseTimeMs + 30000, 30.0},
        {kBaseTimeMs + 40000, 10.0},
    };
    chart.AddSeries(a);
    chart.AddSeries(b);

    const auto imgUnfocused = RenderChartOffscreen(chart, 500, 240);
    const auto& m = chart.LastPlotMetrics();
    REQUIRE(m.valid);

    // Hover at x of point 1 (t = +10s): near y=30 picks Series A, near y=70 picks Series B.
    const float plotW = m.plotRect.right - m.plotRect.left;
    const float plotH = m.plotRect.bottom - m.plotRect.top;
    const int px1 = static_cast<int>(std::round(m.plotRect.left + 0.25f * plotW));
    const int pyA = static_cast<int>(std::round(m.plotRect.bottom - 0.30f * plotH));
    const int pyB = static_cast<int>(std::round(m.plotRect.bottom - 0.70f * plotH));

    SendMessageW(chart.Handle(), WM_MOUSEMOVE, 0, MAKELPARAM(px1, pyA));
    auto hA = chart.HoveredReadout();
    REQUIRE(hA.valid);
    REQUIRE(hA.seriesIndex == 0);
    REQUIRE(hA.seriesName == L"Series A");
    REQUIRE(hA.pointIndex == 1);
    REQUIRE(hA.value == 30.0);
    REQUIRE(hA.unit == L"MB");

    SendMessageW(chart.Handle(), WM_MOUSEMOVE, 0, MAKELPARAM(px1, pyB));
    auto hB = chart.HoveredReadout();
    REQUIRE(hB.valid);
    REQUIRE(hB.seriesIndex == 1);
    REQUIRE(hB.seriesName == L"Series B");
    REQUIRE(hB.pointIndex == 1);
    REQUIRE(hB.value == 70.0);

    SendMessageW(chart.Handle(), WM_MOUSELEAVE, 0, 0);
    REQUIRE_FALSE(chart.HoveredReadout().valid);

    // Equal-timestamp samples: hover resolves nearest-Y among samples sharing the exact timestamp.
    rui::Chart eqChart;
    eqChart.Create(host.hwnd, GetModuleHandleW(nullptr), 4012);
    eqChart.UpdateDpi(96);
    eqChart.Resize(0, 0, 480, 240);
    eqChart.SetVisibleTimeRange(kBaseTimeMs, kBaseTimeMs + 20000);
    eqChart.SetValueRange(0.0, 100.0);
    rui::ChartSeries eqS;
    eqS.name = L"Burst";
    eqS.unit = L"MB";
    eqS.points = {
        {kBaseTimeMs + 10000, 20.0},
        {kBaseTimeMs + 10000, 80.0},
    };
    eqChart.AddSeries(eqS);
    RenderChartOffscreen(eqChart, 480, 240);
    const auto& eqM = eqChart.LastPlotMetrics();
    const int eqX  = static_cast<int>(std::round(eqM.plotRect.left + 0.5f * (eqM.plotRect.right - eqM.plotRect.left)));
    const int eqY1 = static_cast<int>(std::round(eqM.plotRect.bottom - 0.20f * (eqM.plotRect.bottom - eqM.plotRect.top)));
    const int eqY2 = static_cast<int>(std::round(eqM.plotRect.bottom - 0.80f * (eqM.plotRect.bottom - eqM.plotRect.top)));
    SendMessageW(eqChart.Handle(), WM_MOUSEMOVE, 0, MAKELPARAM(eqX, eqY1));
    REQUIRE(eqChart.HoveredReadout().valid);
    REQUIRE(eqChart.HoveredReadout().value == 20.0);
    SendMessageW(eqChart.Handle(), WM_MOUSEMOVE, 0, MAKELPARAM(eqX, eqY2));
    REQUIRE(eqChart.HoveredReadout().valid);
    REQUIRE(eqChart.HoveredReadout().value == 80.0);

    // Keyboard navigation: focus ring renders, Left/Right traverse & clamp, Up/Down switch series, Home/End jump.
    SendMessageW(chart.Handle(), WM_SETFOCUS, 0, 0);
    REQUIRE(chart.HasKeyboardFocus());
    const auto imgFocused = RenderChartOffscreen(chart, 500, 240);
    REQUIRE(DiffPixelCount(imgUnfocused, imgFocused) > 100);

    SendMessageW(chart.Handle(), WM_KEYDOWN, VK_HOME, 0);
    const double expectedA[5] = {10.0, 30.0, 50.0, 70.0, 90.0};
    for (int i = 0; i < 5; ++i) {
        auto r = chart.FocusedReadout();
        REQUIRE(r.valid);
        REQUIRE(r.seriesIndex == 0);
        REQUIRE(r.seriesName == L"Series A");
        REQUIRE(r.pointIndex == i);
        REQUIRE(r.timestampMs == kBaseTimeMs + static_cast<int64_t>(i) * 10000LL);
        REQUIRE(r.value == expectedA[i]);
        REQUIRE(r.unit == L"MB");
        SendMessageW(chart.Handle(), WM_KEYDOWN, VK_RIGHT, 0);
    }
    // Endpoint clamp at right edge.
    REQUIRE(chart.FocusedReadout().pointIndex == 4);

    // Switch to Series B with VK_DOWN, jump to start with VK_HOME, traverse all 5 points.
    SendMessageW(chart.Handle(), WM_KEYDOWN, VK_DOWN, 0);
    REQUIRE(chart.FocusedReadout().seriesIndex == 1);
    SendMessageW(chart.Handle(), WM_KEYDOWN, VK_HOME, 0);
    SendMessageW(chart.Handle(), WM_KEYDOWN, VK_LEFT, 0);  // endpoint clamp at left edge
    REQUIRE(chart.FocusedReadout().pointIndex == 0);

    const double expectedB[5] = {90.0, 70.0, 50.0, 30.0, 10.0};
    for (int i = 0; i < 5; ++i) {
        auto r = chart.FocusedReadout();
        REQUIRE(r.valid);
        REQUIRE(r.seriesIndex == 1);
        REQUIRE(r.seriesName == L"Series B");
        REQUIRE(r.pointIndex == i);
        REQUIRE(r.value == expectedB[i]);
        SendMessageW(chart.Handle(), WM_KEYDOWN, VK_RIGHT, 0);
    }

    SendMessageW(chart.Handle(), WM_KEYDOWN, VK_UP, 0);
    REQUIRE(chart.FocusedReadout().seriesIndex == 0);

    SendMessageW(chart.Handle(), WM_KILLFOCUS, 0, 0);
    REQUIRE_FALSE(chart.HasKeyboardFocus());
    REQUIRE_FALSE(chart.FocusedReadout().valid);
}

// ── 4. Real IUIAutomation client tree walk & read-only value ────

TEST_CASE("Chart UI Automation exposes series, read-only values, empty state, and change events", "[ui][chart]") {
    ScopedChartTheme themeGuard;
    g_reducedMotion = true;
    rui::Chart::SetReducedMotionQueryHook(&ReducedMotionQuery);

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ComPtr<IUIAutomation> uia;
    REQUIRE(SUCCEEDED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia))));

    uitest::HiddenHost host(L"ResoluteChartTestHost");
    REQUIRE(host.ready);
    rui::Chart chart;
    chart.Create(host.hwnd, GetModuleHandleW(nullptr), 4005);
    chart.SetTitle(L"Memory Chart");
    chart.UpdateDpi(96);
    chart.Resize(0, 0, 480, 240);

    ComPtr<IUIAutomationElement> root;
    REQUIRE(SUCCEEDED(uia->ElementFromHandle(chart.Handle(), &root)));
    REQUIRE(root != nullptr);

    // Empty state: read-only Value pattern reports "No data" and refuses SetValue.
    ComPtr<IUIAutomationValuePattern> rootVal;
    REQUIRE(SUCCEEDED(root->GetCurrentPatternAs(UIA_ValuePatternId, IID_PPV_ARGS(&rootVal))));
    REQUIRE(rootVal != nullptr);
    BOOL isReadOnly = FALSE;
    REQUIRE(SUCCEEDED(rootVal->get_CurrentIsReadOnly(&isReadOnly)));
    REQUIRE(isReadOnly == TRUE);
    BSTR emptyValStr = nullptr;
    REQUIRE(SUCCEEDED(rootVal->get_CurrentValue(&emptyValStr)));
    REQUIRE(emptyValStr != nullptr);
    REQUIRE(std::wstring(emptyValStr) == L"No data");
    SysFreeString(emptyValStr);

    BSTR badWrite = SysAllocString(L"injected");
    REQUIRE(FAILED(rootVal->SetValue(badWrite)));
    SysFreeString(badWrite);

    // Populate two series and walk UIA children.
    rui::ChartSeries s0;
    s0.name = L"Working Set";
    s0.unit = L"MB";
    s0.points = {{kBaseTimeMs, 25.0}, {kBaseTimeMs + 60000, 65.0}};
    rui::ChartSeries s1;
    s1.name = L"Commit Size";
    s1.unit = L"MB";
    s1.points = {{kBaseTimeMs, 40.0}, {kBaseTimeMs + 60000, 80.0}};
    chart.AddSeries(s0);
    chart.AddSeries(s1);

    ComPtr<IUIAutomationTreeWalker> walker;
    REQUIRE(SUCCEEDED(uia->get_ControlViewWalker(&walker)));
    ComPtr<IUIAutomationElement> child;
    REQUIRE(SUCCEEDED(walker->GetFirstChildElement(root.Get(), &child)));
    std::vector<std::wstring> childNames;
    ComPtr<IUIAutomationElement> secondChild;
    while (child) {
        BSTR name = nullptr;
        REQUIRE(SUCCEEDED(child->get_CurrentName(&name)));
        REQUIRE(name != nullptr);
        childNames.emplace_back(name);
        SysFreeString(name);
        if (childNames.size() == 2) {
            secondChild = child;
        }

        ComPtr<IUIAutomationValuePattern> childVal;
        REQUIRE(SUCCEEDED(child->GetCurrentPatternAs(UIA_ValuePatternId, IID_PPV_ARGS(&childVal))));
        REQUIRE(childVal != nullptr);
        BOOL childRo = FALSE;
        REQUIRE(SUCCEEDED(childVal->get_CurrentIsReadOnly(&childRo)));
        REQUIRE(childRo == TRUE);
        BSTR roWrite = SysAllocString(L"bad");
        REQUIRE(FAILED(childVal->SetValue(roWrite)));
        SysFreeString(roWrite);

        ComPtr<IUIAutomationElement> next;
        REQUIRE(SUCCEEDED(walker->GetNextSiblingElement(child.Get(), &next)));
        child = next;
    }
    REQUIRE(childNames.size() == 2);
    REQUIRE(childNames[0] == L"Working Set (MB)");
    REQUIRE(childNames[1] == L"Commit Size (MB)");

    // Attach property-changed handler and drive keyboard focus across points and series.
    ComPtr<ValueChangedSpy> spy;
    spy.Attach(new ValueChangedSpy());
    PROPERTYID propIds[1] = { UIA_ValueValuePropertyId };
    REQUIRE(SUCCEEDED(uia->AddPropertyChangedEventHandlerNativeArray(
        root.Get(), TreeScope_Subtree, nullptr, spy.Get(), propIds, 1)));

    SendMessageW(chart.Handle(), WM_SETFOCUS, 0, 0);
    SendMessageW(chart.Handle(), WM_KEYDOWN, VK_HOME, 0);
    BSTR v0 = nullptr;
    REQUIRE(SUCCEEDED(rootVal->get_CurrentValue(&v0)));
    const std::wstring val0 = v0 ? std::wstring(v0) : std::wstring();
    SysFreeString(v0);
    REQUIRE(val0.find(L"Working Set") != std::wstring::npos);
    REQUIRE(val0.find(L"25 MB") != std::wstring::npos);

    SendMessageW(chart.Handle(), WM_KEYDOWN, VK_RIGHT, 0);
    BSTR v1 = nullptr;
    REQUIRE(SUCCEEDED(rootVal->get_CurrentValue(&v1)));
    const std::wstring val1 = v1 ? std::wstring(v1) : std::wstring();
    SysFreeString(v1);
    REQUIRE(val1.find(L"65 MB") != std::wstring::npos);

    SendMessageW(chart.Handle(), WM_KEYDOWN, VK_DOWN, 0);
    BSTR v2 = nullptr;
    REQUIRE(SUCCEEDED(rootVal->get_CurrentValue(&v2)));
    const std::wstring val2 = v2 ? std::wstring(v2) : std::wstring();
    SysFreeString(v2);
    REQUIRE(val2.find(L"Commit Size") != std::wstring::npos);
    REQUIRE(val2.find(L"80 MB") != std::wstring::npos);

    // Pump messages briefly for out-of-band UIA property-changed callbacks.
    for (int i = 0; i < 20 && spy->callCount.load() == 0; ++i) {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(5);
    }
    uia->RemoveAllEventHandlers();
    REQUIRE(spy->callCount.load() > 0);

    // Focusing series 1 selects series 1 and updates the UIA root value without stealing foreground
    // on the hidden test host under headless CI.
    REQUIRE(secondChild != nullptr);
    SendMessageW(chart.Handle(), WM_KEYDOWN, VK_UP, 0);
    REQUIRE(chart.FocusedSeriesIndex() == 0);
    chart.FocusSeries(1);
    REQUIRE(chart.FocusedSeriesIndex() == 1);
    BSTR afterFocusVal = nullptr;
    REQUIRE(SUCCEEDED(rootVal->get_CurrentValue(&afterFocusVal)));
    const std::wstring focusValStr = afterFocusVal ? std::wstring(afterFocusVal) : std::wstring();
    SysFreeString(afterFocusVal);
    REQUIRE(focusValStr.find(L"Commit Size") != std::wstring::npos);

    // Teardown with a client-held child reference must cleanly disconnect without leaking or crashing,
    // and calling SetFocus on a disconnected child must return UIA_E_ELEMENTNOTAVAILABLE.
    {
        ComPtr<IUIAutomationElement> heldChild;
        {
            rui::Chart tempChart;
            tempChart.Create(host.hwnd, GetModuleHandleW(nullptr), 4013);
            tempChart.AddSeries(s0);
            ComPtr<IUIAutomationElement> tempRoot;
            REQUIRE(SUCCEEDED(uia->ElementFromHandle(tempChart.Handle(), &tempRoot)));
            REQUIRE(SUCCEEDED(walker->GetFirstChildElement(tempRoot.Get(), &heldChild)));
            REQUIRE(heldChild != nullptr);
            // tempChart goes out of scope while heldChild is still alive.
        }
        const HRESULT postTeardownHr = heldChild->SetFocus();
        REQUIRE(FAILED(postTeardownHr));
    }

    // Disabled/hidden host must NOT acquire keyboard focus or emit UIA_AutomationFocusChangedEventId.
    {
        struct FocusEventSpy final : public IUIAutomationFocusChangedEventHandler {
            std::atomic<ULONG> refs{1};
            std::atomic<int>   calls{0};
            ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
            ULONG STDMETHODCALLTYPE Release() override {
                ULONG r = --refs;
                if (r == 0) delete this;
                return r;
            }
            HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
                if (!ppv) return E_INVALIDARG;
                if (riid == __uuidof(IUnknown) || riid == __uuidof(IUIAutomationFocusChangedEventHandler)) {
                    *ppv = static_cast<IUIAutomationFocusChangedEventHandler*>(this);
                    AddRef();
                    return S_OK;
                }
                *ppv = nullptr;
                return E_NOINTERFACE;
            }
            HRESULT STDMETHODCALLTYPE HandleFocusChangedEvent(IUIAutomationElement* sender) override {
                if (sender) {
                    int pid = 0;
                    if (SUCCEEDED(sender->get_CurrentProcessId(&pid)) &&
                        pid == static_cast<int>(GetCurrentProcessId())) {
                        ++calls;
                    }
                }
                return S_OK;
            }
        };

        rui::Chart disabledChart;
        disabledChart.Create(host.hwnd, GetModuleHandleW(nullptr), 4014);
        EnableWindow(disabledChart.Handle(), FALSE);
        disabledChart.AddSeries(s0);
        disabledChart.AddSeries(s1);
        REQUIRE_FALSE(disabledChart.HasKeyboardFocus());

        ComPtr<FocusEventSpy> focusSpy;
        focusSpy.Attach(new FocusEventSpy());
        REQUIRE(SUCCEEDED(uia->AddFocusChangedEventHandler(nullptr, focusSpy.Get())));
        const bool acquired = disabledChart.FocusSeries(1);
        for (int i = 0; i < 10; ++i) {
            MSG msg{};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            Sleep(5);
        }
        uia->RemoveFocusChangedEventHandler(focusSpy.Get());

        REQUIRE_FALSE(acquired);
        REQUIRE(disabledChart.FocusedSeriesIndex() == 1);
        REQUIRE_FALSE(disabledChart.HasKeyboardFocus());
        REQUIRE(focusSpy->calls.load() == 0);
    }
}

// ── 5. 100,000-point full-pipeline frame budget ─────────────────

TEST_CASE("Chart 100,000-point series renders within frame budget and <= 1 point per pixel column", "[ui][chart]") {
    ScopedChartTheme themeGuard;
    rui::Theme::SetDark(true);
    g_reducedMotion = true;
    rui::Chart::SetReducedMotionQueryHook(&ReducedMotionQuery);

    uitest::HiddenHost host(L"ResoluteChartTestHost");
    REQUIRE(host.ready);
    rui::Chart chart;
    chart.Create(host.hwnd, GetModuleHandleW(nullptr), 4006);
    chart.UpdateDpi(96);
    chart.Resize(0, 0, 640, 240);
    chart.SetUnit(L"MB");
    chart.SetTimeWindowMs(100000000LL);

    rui::ChartSeries huge;
    huge.name  = L"Memory";
    huge.unit  = L"MB";
    huge.style = rui::ChartSeriesStyle::FilledArea;
    huge.role  = rui::ChartSeriesRole::Accent;
    huge.points.reserve(100000);
    for (int i = 0; i < 100000; ++i) {
        const double v = 50.0 + 35.0 * std::sin(static_cast<double>(i) * 0.01);
        huge.points.push_back({kBaseTimeMs + static_cast<int64_t>(i) * 1000LL, v});
    }
    chart.AddSeries(huge);

    // Create persistent offscreen WIC render target so we time the full draw pipeline
    // (window selection + per-column reduction + D2D draw), not WIC target allocation.
    ComPtr<IWICBitmap> bmp;
    REQUIRE(SUCCEEDED(ChartWic()->CreateBitmap(640, 240, GUID_WICPixelFormat32bppPBGRA,
                                               WICBitmapCacheOnLoad, &bmp)));
    auto props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
    ComPtr<ID2D1RenderTarget> rt;
    REQUIRE(SUCCEEDED(rui::RenderContext::D2D()->CreateWicBitmapRenderTarget(bmp.Get(), props, &rt)));
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    // Warm-up frame (creates pooled brush, stroke styles, text formats).
    REQUIRE(chart.RenderTo(rt.Get()));
    REQUIRE(chart.LastPlotWidthPx() > 0);
    REQUIRE(chart.LastDrawnPointCount() <= static_cast<size_t>(chart.LastPlotWidthPx()));

    constexpr int kIters = 5;
    std::vector<double> samplesMs;
    samplesMs.reserve(kIters);
    for (int it = 0; it < kIters; ++it) {
        const auto t0 = std::chrono::steady_clock::now();
        REQUIRE(chart.RenderTo(rt.Get()));
        const auto t1 = std::chrono::steady_clock::now();
        samplesMs.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
    }
    std::sort(samplesMs.begin(), samplesMs.end());
    const double medianMs = samplesMs[kIters / 2];

#ifdef NDEBUG
    constexpr double kBudgetMs = 16.6;
#else
    constexpr double kBudgetMs = 50.0;
#endif
    INFO("100k-point median full-pipeline render time: " << medianMs << " ms (budget " << kBudgetMs << " ms)");
    REQUIRE(medianMs <= kBudgetMs);
    REQUIRE(chart.LastDrawnPointCount() <= static_cast<size_t>(chart.LastPlotWidthPx()));

    // Hovering across 100k points reuses cached frame metrics (O(S * log N), no full rescan).
    const auto h0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 100; ++i) {
        SendMessageW(chart.Handle(), WM_MOUSEMOVE, 0, MAKELPARAM(100 + i * 4, 120));
    }
    const double hoverMs = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - h0).count();
    INFO("100x WM_MOUSEMOVE on 100k-point chart: " << hoverMs << " ms");
    REQUIRE(hoverMs < 20.0);
}

// ── 6. High contrast system colours + distinct dash patterns ────

TEST_CASE("Chart honours high contrast system colours and distinct non-colour dash patterns", "[ui][chart]") {
    ScopedChartTheme themeGuard;
    rui::Theme::SetDark(false);
    g_reducedMotion = true;
    rui::Chart::SetReducedMotionQueryHook(&ReducedMotionQuery);

    g_chartHc = FakeChartHc{};
    rui::Theme::SetSystemQueryHooks(&ChartHcQuery, &ChartSysColorQuery);

    uitest::HiddenHost host(L"ResoluteChartTestHost");
    REQUIRE(host.ready);
    rui::Chart chart;
    chart.Create(host.hwnd, GetModuleHandleW(nullptr), 4007);
    chart.UpdateDpi(96);
    chart.Resize(0, 0, 480, 240);
    chart.SetVisibleTimeRange(kBaseTimeMs, kBaseTimeMs + 100000);
    chart.SetValueRange(0.0, 100.0);

    // Two flat horizontal series at y=65 (Solid) and y=35 (Dash), off the 25%/75% gridlines.
    rui::ChartSeries s0;
    s0.name  = L"Solid Series";
    s0.unit  = L"MB";
    s0.style = rui::ChartSeriesStyle::Line;
    s0.role  = rui::ChartSeriesRole::Accent;
    s0.points = {{kBaseTimeMs, 65.0}, {kBaseTimeMs + 100000, 65.0}};

    rui::ChartSeries s1;
    s1.name  = L"Dashed Series";
    s1.unit  = L"MB";
    s1.style = rui::ChartSeriesStyle::Line;
    s1.role  = rui::ChartSeriesRole::Info;
    s1.points = {{kBaseTimeMs, 35.0}, {kBaseTimeMs + 100000, 35.0}};

    chart.AddSeries(s0);
    chart.AddSeries(s1);

    // Normal mode
    g_chartHc.active = false;
    rui::Theme::RefreshHighContrast();
    const auto imgNormal = RenderChartOffscreen(chart, 480, 240);

    // High Contrast Theme A
    g_chartHc.active    = true;
    g_chartHc.btnFace   = RGB(0x10, 0x14, 0x18);
    g_chartHc.highlight = RGB(0xFF, 0xE0, 0x00);
    g_chartHc.hotlight  = RGB(0x00, 0xFF, 0xCC);
    rui::Theme::RefreshHighContrast();
    const auto imgHcA = RenderChartOffscreen(chart, 480, 240);
    REQUIRE(DiffPixelCount(imgNormal, imgHcA) > 1000);

    const auto& m = chart.LastPlotMetrics();
    const float plotH = m.plotRect.bottom - m.plotRect.top;
    const int ySolid  = static_cast<int>(std::round(m.plotRect.bottom - 0.65f * plotH));
    const int yDash   = static_cast<int>(std::round(m.plotRect.bottom - 0.35f * plotH));
    const int xStart  = static_cast<int>(m.plotRect.left) + 20;
    const int xEnd    = static_cast<int>(m.plotRect.right) - 20;

    // Verify Theme A background uses system COLOR_BTNFACE (c.surface).
    REQUIRE(ColorDistance(PixelAt(imgHcA, 4, 4), g_chartHc.btnFace) <= 2);

    // Verify series 0 (solid) has continuous coverage while series 1 (dashed) has both ink and gaps.
    auto bestNearY = [&](int x, int y, COLORREF target) {
        return (std::min)(ColorDistance(PixelAt(imgHcA, x, y), target),
                          ColorDistance(PixelAt(imgHcA, x, y - 1), target));
    };
    int solidInk = 0, solidGap = 0;
    int dashInk  = 0, dashGap  = 0;
    for (int x = xStart; x < xEnd; ++x) {
        if (bestNearY(x, ySolid, g_chartHc.highlight) < 40) ++solidInk;
        else if (ColorDistance(PixelAt(imgHcA, x, ySolid), g_chartHc.btnFace) < 15) ++solidGap;

        if (bestNearY(x, yDash, g_chartHc.hotlight) < 40) ++dashInk;
        else if (ColorDistance(PixelAt(imgHcA, x, yDash), g_chartHc.btnFace) < 15 &&
                 ColorDistance(PixelAt(imgHcA, x, yDash - 1), g_chartHc.btnFace) < 15) ++dashGap;
    }
    REQUIRE(solidInk > 100);
    REQUIRE(solidGap == 0);
    REQUIRE(dashInk > 40);
    REQUIRE(dashGap > 20);

    // High Contrast Theme B (live contrast-theme switch)
    g_chartHc.btnFace   = RGB(0x28, 0x08, 0x20);
    g_chartHc.highlight = RGB(0x80, 0xFF, 0x40);
    rui::Theme::RefreshHighContrast();
    const auto imgHcB = RenderChartOffscreen(chart, 480, 240);
    REQUIRE(ColorDistance(PixelAt(imgHcB, 4, 4), g_chartHc.btnFace) <= 2);
    REQUIRE(DiffPixelCount(imgHcA, imgHcB) > 1000);

    // High Contrast OFF restores normal Light palette.
    g_chartHc.active = false;
    rui::Theme::RefreshHighContrast();
    const auto imgRestored = RenderChartOffscreen(chart, 480, 240);
    REQUIRE(DiffPixelCount(imgNormal, imgRestored) == 0);
}

// ── 7. Reduced motion live transitions ──────────────────────────

TEST_CASE("Chart honours reduced motion live transitions", "[ui][chart]") {
    ScopedChartTheme themeGuard;
    g_reducedMotion = false;
    rui::Chart::SetReducedMotionQueryHook(&ReducedMotionQuery);

    uitest::HiddenHost host(L"ResoluteChartTestHost");
    REQUIRE(host.ready);
    rui::Chart chart;
    chart.Create(host.hwnd, GetModuleHandleW(nullptr), 4008);
    chart.UpdateDpi(96);
    chart.Resize(0, 0, 480, 240);

    rui::ChartSeries s;
    s.name = L"Load";
    s.unit = L"%";
    s.points = {{kBaseTimeMs, 10.0}};
    chart.AddSeries(s);

    // With reduced motion OFF, AppendPoint starts an entry animation.
    REQUIRE(chart.AppendPoint(0, kBaseTimeMs + 10000, 40.0));
    REQUIRE(chart.IsPointAnimating());

    // Enabling reduced motion via WM_SETTINGCHANGE settles the active animation immediately.
    g_reducedMotion = true;
    SendMessageW(chart.Handle(), WM_SETTINGCHANGE, SPI_SETCLIENTAREAANIMATION, 0);
    REQUIRE_FALSE(chart.IsPointAnimating());

    // Subsequent AppendPoint while reduced motion is ON is immediate (no animation).
    REQUIRE(chart.AppendPoint(0, kBaseTimeMs + 20000, 60.0));
    REQUIRE_FALSE(chart.IsPointAnimating());

    // Disabling reduced motion restores animated entry on subsequent updates.
    g_reducedMotion = false;
    SendMessageW(chart.Handle(), WM_SETTINGCHANGE, SPI_SETCLIENTAREAANIMATION, 0);
    REQUIRE(chart.AppendPoint(0, kBaseTimeMs + 30000, 80.0));
    REQUIRE(chart.IsPointAnimating());

    rui::AnimationManager::Instance().Flush();
    REQUIRE_FALSE(chart.IsPointAnimating());
}

// ── 8. Locale, midnight rollover, DST repeated-hour, min-width ──

TEST_CASE("Chart axis labels handle locale, midnight rollover, DST repeated hour, and minimum width", "[ui][chart]") {
    ScopedChartTheme themeGuard;
    g_reducedMotion = true;
    rui::Chart::SetReducedMotionQueryHook(&ReducedMotionQuery);

    uitest::HiddenHost host(L"ResoluteChartTestHost");
    REQUIRE(host.ready);
    rui::Chart chart;
    chart.Create(host.hwnd, GetModuleHandleW(nullptr), 4009);
    chart.SetUnit(L"MB");

    // Midnight rollover in UTC: 2026-06-15 23:00:00 UTC to 2026-06-16 01:00:00 UTC.
    constexpr int64_t kBeforeMidnight = 1781564400000LL;  // 2026-06-15 23:00:00 UTC
    constexpr int64_t kAfterMidnight  = 1781571600000LL;  // 2026-06-16 01:00:00 UTC
    chart.SetVisibleTimeRange(kBeforeMidnight, kAfterMidnight);

    rui::ChartSeries s;
    s.name = L"Usage";
    s.unit = L"MB";
    s.points = {
        {kBeforeMidnight,          30.0},
        {kBeforeMidnight + 3600000, 55.0},
        {kAfterMidnight,           40.0},
    };
    chart.AddSeries(s);

    // en-US vs de-DE locale formatting across midnight rollover.
    rui::ChartTimeConfig cfgUs;
    cfgUs.localeName = L"en-US";
    cfgUs.useUtc     = true;
    chart.SetTimeConfig(cfgUs);
    chart.UpdateDpi(96);
    chart.Resize(0, 0, 480, 240);
    RenderChartOffscreen(chart, 480, 240);
    const auto usLabels = chart.LastXAxisLabels();
    REQUIRE(usLabels.size() >= 2);
    const bool usHasRollover = std::any_of(usLabels.begin(), usLabels.end(),
                                           [](const auto& l) { return l.isDateRollover; });
    REQUIRE(usHasRollover);

    rui::ChartTimeConfig cfgDe;
    cfgDe.localeName = L"de-DE";
    cfgDe.useUtc     = true;
    chart.SetTimeConfig(cfgDe);
    RenderChartOffscreen(chart, 480, 240);
    const auto deLabels = chart.LastXAxisLabels();
    REQUIRE(deLabels.size() >= 2);
    const bool deHasRollover = std::any_of(deLabels.begin(), deLabels.end(),
                                           [](const auto& l) { return l.isDateRollover; });
    REQUIRE(deHasRollover);
    // Locale formatting differs (e.g., AM/PM vs 24h or date separator).
    bool anyLocaleDiff = false;
    for (size_t i = 0; i < (std::min)(usLabels.size(), deLabels.size()); ++i) {
        if (usLabels[i].text != deLabels[i].text) {
            anyLocaleDiff = true;
            break;
        }
    }
    REQUIRE(anyLocaleDiff);

    // DST repeated-hour disambiguation (US Eastern fall-back: 2026-11-01 05:30 UTC [01:30 EDT, UTC-4]
    // vs 2026-11-01 06:30 UTC [01:30 EST, UTC-5]).
    TIME_ZONE_INFORMATION est{};
    est.Bias         = 300;   // UTC-5
    est.StandardBias = 0;
    est.DaylightBias = -60;   // UTC-4
    est.DaylightDate = {0, 3, 0, 2, 2, 0, 0, 0};   // 2nd Sunday of March 02:00
    est.StandardDate = {0, 11, 0, 1, 2, 0, 0, 0};  // 1st Sunday of November 02:00

    constexpr int64_t kDstBeforeFallback = 1793511000000LL;  // 2026-11-01 05:30:00 UTC (01:30-04)
    constexpr int64_t kDstAfterFallback  = 1793514600000LL;  // 2026-11-01 06:30:00 UTC (01:30-05)

    rui::Chart dstChart;
    dstChart.Create(host.hwnd, GetModuleHandleW(nullptr), 4010);
    dstChart.UpdateDpi(96);
    dstChart.Resize(0, 0, 480, 240);
    rui::ChartTimeConfig cfgDst;
    cfgDst.localeName = L"en-US";
    cfgDst.timeZone   = est;
    dstChart.SetTimeConfig(cfgDst);
    dstChart.SetVisibleTimeRange(kDstBeforeFallback, kDstAfterFallback);
    rui::ChartSeries dstSeries;
    dstSeries.name = L"DST";
    dstSeries.unit = L"MB";
    dstSeries.points = {{kDstBeforeFallback, 20.0}, {kDstAfterFallback, 80.0}};
    dstChart.AddSeries(dstSeries);

    SendMessageW(dstChart.Handle(), WM_SETFOCUS, 0, 0);
    SendMessageW(dstChart.Handle(), WM_KEYDOWN, VK_HOME, 0);
    const std::wstring t0Text = dstChart.FocusedReadout().formattedTime;
    SendMessageW(dstChart.Handle(), WM_KEYDOWN, VK_END, 0);
    const std::wstring t1Text = dstChart.FocusedReadout().formattedTime;
    REQUIRE_FALSE(t0Text.empty());
    REQUIRE_FALSE(t1Text.empty());
    REQUIRE(t0Text != t1Text);

    // Minimum width (BASE_MIN_WIDTH = 220 DIPs) at 96 and 144 DPI: zero overlapping or clipped labels.
    for (int dpi : {96, 144}) {
        const UINT wPx = static_cast<UINT>(rui::Dpi::Scale(rui::Chart::BASE_MIN_WIDTH, dpi));
        const UINT hPx = static_cast<UINT>(rui::Dpi::Scale(rui::Chart::BASE_MIN_HEIGHT, dpi));
        chart.SetTimeConfig(cfgUs);
        chart.UpdateDpi(dpi);
        chart.Resize(0, 0, static_cast<int>(wPx), static_cast<int>(hPx));
        RenderChartOffscreen(chart, wPx, hPx);

        const auto& xLabs = chart.LastXAxisLabels();
        const auto& yLabs = chart.LastYAxisLabels();
        REQUIRE_FALSE(xLabs.empty());
        REQUIRE_FALSE(yLabs.empty());

        for (size_t i = 0; i < xLabs.size(); ++i) {
            REQUIRE(xLabs[i].bounds.left >= 0.0f);
            REQUIRE(xLabs[i].bounds.right <= static_cast<float>(wPx) + 0.5f);
            REQUIRE(xLabs[i].bounds.top >= 0.0f);
            REQUIRE(xLabs[i].bounds.bottom <= static_cast<float>(hPx) + 0.5f);
            for (size_t j = i + 1; j < xLabs.size(); ++j) {
                REQUIRE_FALSE(RectsIntersect(xLabs[i].bounds, xLabs[j].bounds));
            }
        }
        for (size_t i = 0; i < yLabs.size(); ++i) {
            REQUIRE(yLabs[i].bounds.left >= 0.0f);
            REQUIRE(yLabs[i].bounds.right <= static_cast<float>(wPx) + 0.5f);
            REQUIRE(yLabs[i].bounds.top >= 0.0f);
            REQUIRE(yLabs[i].bounds.bottom <= static_cast<float>(hPx) + 0.5f);
            for (size_t j = i + 1; j < yLabs.size(); ++j) {
                REQUIRE_FALSE(RectsIntersect(yLabs[i].bounds, yLabs[j].bounds));
            }
        }
    }

    // Narrow chart at BASE_MIN_WIDTH with two long localized names keeps both series in the legend (ellipsis).
    rui::Chart narrowLegend;
    narrowLegend.Create(host.hwnd, GetModuleHandleW(nullptr), 4014);
    narrowLegend.UpdateDpi(96);
    narrowLegend.Resize(0, 0, rui::Chart::BASE_MIN_WIDTH, rui::Chart::BASE_MIN_HEIGHT);
    rui::ChartSeries longA;
    longA.name = L"Arbeitsspeicher Auslastung (Privat, Vollstaendiger Name)";
    longA.unit = L"MB";
    longA.points = {{kBaseTimeMs, 20.0}, {kBaseTimeMs + 60000, 40.0}};
    rui::ChartSeries longB;
    longB.name = L"Zugesicherter Virtueller Speicher (Vollstaendiger Name)";
    longB.unit = L"MB";
    longB.points = {{kBaseTimeMs, 30.0}, {kBaseTimeMs + 60000, 50.0}};
    narrowLegend.AddSeries(longA);
    narrowLegend.AddSeries(longB);
    const auto narrowBase = RenderChartOffscreen(narrowLegend, rui::Chart::BASE_MIN_WIDTH, rui::Chart::BASE_MIN_HEIGHT);
    REQUIRE(narrowLegend.LastLegendItemCount() == 2);
    const auto& slots = narrowLegend.LastLegendSlots();
    REQUIRE(slots.size() == 2);
    REQUIRE(slots[0].truncated);
    REQUIRE(slots[1].truncated);

    // Hovering either truncated legend slot displays a wrapped full-text tooltip with text ink on
    // BOTH the first line and the continuation line inside the pill.
    const auto& tc = rui::Theme::Colors();
    auto countTooltipBandInk = [&](const ChartImage& tipImg, int yStart, int yEnd) {
        int inkPx = 0;
        const int yClampedEnd = (std::min)(static_cast<int>(tipImg.h) - 10, yEnd);
        for (int y = yStart; y < yClampedEnd; ++y) {
            for (int x = 14; x < static_cast<int>(tipImg.w) - 14; ++x) {
                const COLORREF px = PixelAt(tipImg, x, y);
                if (ColorDistance(px, tc.text) < 90 && ColorDistance(px, tc.surfaceHigh) > 40) {
                    ++inkPx;
                }
            }
        }
        return inkPx;
    };

    const int s0x = static_cast<int>(std::round((slots[0].bounds.left + slots[0].bounds.right) * 0.5f));
    const int s0y = static_cast<int>(std::round((slots[0].bounds.top + slots[0].bounds.bottom) * 0.5f));
    SendMessageW(narrowLegend.Handle(), WM_MOUSEMOVE, 0, MAKELPARAM(s0x, s0y));
    REQUIRE(narrowLegend.ActiveLegendTooltip().find(L"Arbeitsspeicher Auslastung (Privat, Vollstaendiger Name)") != std::wstring::npos);
    const auto narrowTip0 = RenderChartOffscreen(narrowLegend, rui::Chart::BASE_MIN_WIDTH, rui::Chart::BASE_MIN_HEIGHT);
    REQUIRE(DiffPixelCount(narrowBase, narrowTip0) > 50);
    const int y0Top = static_cast<int>(slots[0].bounds.bottom) + 5;
    REQUIRE(countTooltipBandInk(narrowTip0, y0Top, y0Top + 14) > 20);
    REQUIRE(countTooltipBandInk(narrowTip0, y0Top + 15, y0Top + 34) > 10);

    const int s1x = static_cast<int>(std::round((slots[1].bounds.left + slots[1].bounds.right) * 0.5f));
    const int s1y = static_cast<int>(std::round((slots[1].bounds.top + slots[1].bounds.bottom) * 0.5f));
    SendMessageW(narrowLegend.Handle(), WM_MOUSEMOVE, 0, MAKELPARAM(s1x, s1y));
    REQUIRE(narrowLegend.ActiveLegendTooltip().find(L"Zugesicherter Virtueller Speicher (Vollstaendiger Name)") != std::wstring::npos);
    const auto narrowTip1 = RenderChartOffscreen(narrowLegend, rui::Chart::BASE_MIN_WIDTH, rui::Chart::BASE_MIN_HEIGHT);
    REQUIRE(DiffPixelCount(narrowBase, narrowTip1) > 50);
    const int y1Top = static_cast<int>(slots[1].bounds.bottom) + 5;
    REQUIRE(countTooltipBandInk(narrowTip1, y1Top, y1Top + 14) > 20);
    REQUIRE(countTooltipBandInk(narrowTip1, y1Top + 15, y1Top + 34) > 10);

    SendMessageW(narrowLegend.Handle(), WM_MOUSELEAVE, 0, 0);
    REQUIRE(narrowLegend.ActiveLegendTooltip().empty());
}

// ── 9. Offscreen goldens + independent oracles + mutation proof ─

TEST_CASE("Chart rendered goldens match in light and dark at 96 and 144 DPI and catch interior mutations",
          "[render][chart]") {
    ScopedChartTheme themeGuard;
    g_reducedMotion = true;
    rui::Chart::SetReducedMotionQueryHook(&ReducedMotionQuery);

    REQUIRE(uitest::EnsureUi());

    const std::filesystem::path goldenDir(RESOLUTE_GOLDEN_DIR);
    const std::filesystem::path outDir(RESOLUTE_RENDER_OUT);
    const bool update = ShouldUpdateGoldens();

    struct Variant {
        bool        dark;
        int         dpi;
        const char* name;
    };
    const Variant variants[] = {
        {false, 96,  "chart-light-96"},
        {false, 144, "chart-light-144"},
        {true,  96,  "chart-dark-96"},
        {true,  144, "chart-dark-144"},
    };

    for (const auto& v : variants) {
        rui::Chart chart;
        PopulateGoldenChart(chart, v.dark, v.dpi);
        const UINT w = static_cast<UINT>(rui::Dpi::Scale(480, v.dpi));
        const UINT h = static_cast<UINT>(rui::Dpi::Scale(240, v.dpi));
        const auto actual = RenderChartOffscreen(chart, w, h);

        // Independent pixel/coordinate/label oracles before golden comparison.
        const auto& c = rui::Theme::Colors();
        const auto& m = chart.LastPlotMetrics();
        REQUIRE(m.valid);
        REQUIRE(ColorDistance(PixelAt(actual, 4, 4), c.surface) <= 2);
        REQUIRE(chart.LastXAxisLabels().size() >= 2);
        REQUIRE(chart.LastYAxisLabels().size() >= 2);
        const bool hasUnitLabel = std::any_of(
            chart.LastYAxisLabels().begin(), chart.LastYAxisLabels().end(),
            [](const auto& lbl) { return lbl.text.find(L"MB") != std::wstring::npos; });
        REQUIRE(hasUnitLabel);

        // Series 0 point at t=+180s (v=74.0) must draw the exact accent stroke colour (not gridline/fill).
        const COLORREF expectedStroke = rui::Theme::EnsureContrast(c.accent, c.surface, 3.0f);
        const float plotW = m.plotRect.right - m.plotRect.left;
        const float plotH = m.plotRect.bottom - m.plotRect.top;
        const int px3 = static_cast<int>(std::round(m.plotRect.left + 0.60f * plotW));
        const int py3 = static_cast<int>(std::round(m.plotRect.bottom - 0.74f * plotH));
        bool sawSeriesInk = false;
        for (int dx = -2; dx <= 2; ++dx) {
            for (int dy = -2; dy <= 2; ++dy) {
                if (ColorDistance(PixelAt(actual, px3 + dx, py3 + dy), expectedStroke) < 35) {
                    sawSeriesInk = true;
                }
            }
        }
        REQUIRE(sawSeriesInk);

        const auto goldenPath = goldenDir / (std::string(v.name) + ".png");
        if (update) {
            REQUIRE(SaveChartPng(goldenPath, actual));
        } else {
            ChartImage golden;
            REQUIRE(LoadChartPng(goldenPath, golden));
            const int diffs = DiffPixelCount(actual, golden);
            if (diffs != 0) {
                SaveChartPng(outDir / (std::string(v.name) + ".actual.png"), actual);
            }
            INFO("Golden variant: " << v.name << " differing pixels: " << diffs);
            REQUIRE(diffs == 0);
        }
    }

    // Negative interior-sample mutation proof (with updates disabled):
    // Mutating sample 2 of Working Set (35.0 -> 82.0) while keeping min/max/axes identical
    // MUST fail golden comparison, proving goldens catch interior data regressions.
    if (!update) {
        rui::Chart mutated;
        PopulateGoldenChart(mutated, false, 96);
        auto pts = mutated.GetSeries(0)->points;
        pts[2].value = 82.0;  // interior sample only; axes remain [0, 100] and [kBaseTimeMs, +300s]
        REQUIRE(mutated.SetSeriesPoints(0, pts));
        const auto mutatedImg = RenderChartOffscreen(mutated, 480, 240);

        ChartImage golden;
        REQUIRE(LoadChartPng(goldenDir / "chart-light-96.png", golden));
        REQUIRE(DiffPixelCount(mutatedImg, golden) > 50);
    }
}
