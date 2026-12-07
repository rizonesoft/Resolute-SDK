#pragma once
// ── ResoluteUI Chart Control ─────────────────────────────────────
// Direct2D time-series chart control with themed lines/filled areas,
// locale-aware time/value axes, hover & keyboard inspection over
// original unreduced samples, UI Automation provider tree, reduced
// motion, high-contrast system colours + non-colour dash patterns,
// and O(log N + visible) per-pixel-column rendering.

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "../animation.h"
#include "../dpi.h"
#include "../export.h"
#include "../render.h"
#include "../theme.h"
#include "../typography.h"

using Microsoft::WRL::ComPtr;

namespace rui {

struct ChartPoint {
    int64_t timestampMs = 0;  // Unix epoch milliseconds UTC
    double  value       = 0.0;
};

enum class ChartSeriesStyle : uint8_t {
    Line       = 0,
    FilledArea = 1,
};

enum class ChartSeriesRole : uint8_t {
    Accent  = 0,
    Info    = 1,
    Success = 2,
    Warning = 3,
    Error   = 4,
};

struct ChartSeries {
    std::wstring            name;
    std::wstring            unit;
    std::vector<ChartPoint> points;
    ChartSeriesStyle        style = ChartSeriesStyle::FilledArea;
    ChartSeriesRole         role  = ChartSeriesRole::Accent;
};

struct ChartReadout {
    int64_t      timestampMs = 0;
    double       value       = 0.0;
    std::wstring seriesName;
    std::wstring unit;
    std::wstring formattedTime;
    std::wstring formattedValue;
    int          seriesIndex = -1;
    int          pointIndex  = -1;
    bool         valid       = false;
};

struct ChartTimeConfig {
    std::wstring localeName;  // empty = LOCALE_NAME_USER_DEFAULT
    // Optional deterministic timezone override (when nullopt, uses system local timezone).
    std::optional<TIME_ZONE_INFORMATION> timeZone;
    // When true and timeZone is nullopt, format in UTC (bias = 0, no DST).
    bool useUtc = false;
};

struct ChartAxisLabel {
    std::wstring text;
    D2D1_RECT_F  bounds{};
    bool         isDateRollover = false;
};

struct ChartLegendSlot {
    std::wstring fullText;
    D2D1_RECT_F  bounds{};
    bool         truncated = false;
};

struct ChartPlotMetrics {
    D2D1_RECT_F plotRect{};
    int64_t     minTimestampMs = 0;
    int64_t     maxTimestampMs = 0;
    double      minValue       = 0.0;
    double      maxValue       = 1.0;
    bool        valid          = false;
};

class ChartUiaProvider;

class RESUI_API Chart {
public:
    static constexpr int BASE_MIN_WIDTH  = 220;
    static constexpr int BASE_MIN_HEIGHT = 120;

    Chart() = default;
    ~Chart();
    Chart(const Chart&) = delete;
    Chart& operator=(const Chart&) = delete;
    Chart(Chart&&) = delete;
    Chart& operator=(Chart&&) = delete;

    void Create(HWND parent, HINSTANCE hInst, int id);
    HWND Handle() const { return m_hwnd; }
    void Resize(int x, int y, int w, int h);
    void Repaint();
    bool RenderTo(ID2D1RenderTarget* target);
    void UpdateDpi(int dpi);

    // ── Model API ───────────────────────────────────────────────
    int  AddSeries(const ChartSeries& series);
    void ClearSeries();
    int  SeriesCount() const { return static_cast<int>(m_series.size()); }
    const ChartSeries* GetSeries(int index) const;

    // Replaces or appends samples (rejects NaN/Inf; keeps timestamps non-decreasing).
    bool SetSeriesPoints(int index, const std::vector<ChartPoint>& points);
    bool AppendPoint(int index, int64_t timestampMs, double value);

    void    SetTimeWindowMs(int64_t windowMs);
    int64_t TimeWindowMs() const { return m_timeWindowMs; }
    void    SetVisibleTimeRange(int64_t startMs, int64_t endMs);
    void    ClearVisibleTimeRange();

    void SetValueRange(double minVal, double maxVal);
    void ClearAutoValueRange();

    void                SetUnit(const std::wstring& unit);
    const std::wstring& Unit() const { return m_unit; }

    void                SetTitle(const std::wstring& title);
    const std::wstring& Title() const { return m_title; }

    void                   SetTimeConfig(const ChartTimeConfig& cfg);
    const ChartTimeConfig& TimeConfig() const { return m_timeConfig; }

    // ── Inspection / Readout ────────────────────────────────────
    ChartReadout ActiveReadout() const;
    ChartReadout FocusedReadout() const;
    ChartReadout HoveredReadout() const;
    bool         HasKeyboardFocus() const { return m_hasFocus; }

    // Diagnostics from the most recent layout/paint pass.
    size_t                             LastDrawnPointCount() const { return m_lastDrawnPoints; }
    int                                LastPlotWidthPx() const { return m_lastPlotWidthPx; }
    const ChartPlotMetrics&            LastPlotMetrics() const { return m_lastMetrics; }
    const std::vector<ChartAxisLabel>& LastXAxisLabels() const { return m_lastXLabels; }
    const std::vector<ChartAxisLabel>& LastYAxisLabels() const { return m_lastYLabels; }
    int                                LastLegendItemCount() const { return m_lastLegendItemCount; }
    const std::vector<ChartLegendSlot>& LastLegendSlots() const { return m_lastLegendSlots; }
    std::wstring                       ActiveLegendTooltip() const;

    // ── Reduced Motion ──────────────────────────────────────────
    using ReducedMotionQueryFn = bool(*)();
    static void SetReducedMotionQueryHook(ReducedMotionQueryFn hook);
    static bool IsReducedMotion();
    void        RefreshReducedMotion();
    bool        IsPointAnimating() const { return m_pointAnimId != 0; }

    // UIA provider accessors (internal to SDK provider implementation).
    std::wstring UiaRootValue() const;
    std::wstring UiaSeriesName(int seriesIndex) const;
    std::wstring UiaSeriesValue(int seriesIndex) const;
    D2D1_RECT_F  UiaSeriesBoundsScreen(int seriesIndex) const;
    int          FocusedSeriesIndex() const { return m_focusedSeries; }
    bool         FocusSeries(int seriesIndex);
    bool         QueryUiaFocusedElement(std::wstring& outName, std::vector<int>& outRuntimeId, bool& outHasFocus);
    bool         IsAlive() const { return m_hwnd != nullptr; }

private:
    struct ReducedColumn {
        float  x      = 0.0f;
        float  repY   = 0.0f;
        float  minY   = 0.0f;
        float  maxY   = 0.0f;
        bool   hasWick = false;
    };

    // 8-byte aligned members first to eliminate struct padding.
    HWND m_hwnd   = nullptr;
    HWND m_parent = nullptr;

    ComPtr<ID2D1HwndRenderTarget> m_hwndRt;
    ComPtr<ID2D1RenderTarget>     m_rt;
    ID2D1RenderTarget*            m_brushTarget = nullptr;
    ComPtr<ID2D1SolidColorBrush>  m_solidBrush;
    ComPtr<ID2D1StrokeStyle>      m_strokeStyles[4];
    ComPtr<IDWriteTextFormat>     m_captionFmt;
    ComPtr<IDWriteTextFormat>     m_monoCaptionFmt;
    ComPtr<IDWriteTextFormat>     m_bodyFmt;
    ChartUiaProvider*             m_uiaProvider = nullptr;

    std::wstring                m_title = L"Chart";
    std::wstring                m_unit;
    std::vector<ChartSeries>    m_series;
    ChartTimeConfig             m_timeConfig;
    ChartPlotMetrics            m_lastMetrics;
    std::vector<ChartAxisLabel>  m_lastXLabels;
    std::vector<ChartAxisLabel>  m_lastYLabels;
    std::vector<ChartLegendSlot> m_lastLegendSlots;

    int64_t m_timeWindowMs  = 300000;  // 5 minutes default
    int64_t m_customStartMs = 0;
    int64_t m_customEndMs   = 0;
    double  m_customMinVal  = 0.0;
    double  m_customMaxVal  = 100.0;
    size_t  m_lastDrawnPoints = 0;

    // 4-byte aligned members
    POINT    m_hoverPos{0, 0};
    HRESULT  m_paintHr           = S_OK;
    int      m_dpi               = 96;
    int      m_formatDpi         = 0;
    int      m_focusedSeries     = -1;
    int      m_focusedPoint      = -1;
    int      m_hoveredSeries       = -1;
    int      m_hoveredPoint        = -1;
    int      m_hoveredLegendIndex  = -1;
    int      m_animSeriesIndex   = -1;
    int      m_lastPlotWidthPx   = 0;
    int      m_lastLegendItemCount = 0;
    float    m_pointAnimProgress = 1.0f;
    uint32_t m_pointAnimId       = 0;

    // 1-byte aligned flags
    bool m_hasCustomTime  = false;
    bool m_hasCustomValue = false;
    bool m_hasFocus       = false;
    bool m_hasHover       = false;

    static ReducedMotionQueryFn s_reducedMotionHook;

    void CreateRenderTarget();
    void ReleaseDeviceResources();
    void EnsureResources(ID2D1RenderTarget* rt);
    void OnPaint();

    void ComputeVisibleRange(int64_t& outStartMs, int64_t& outEndMs) const;
    void ComputeValueRange(int64_t startMs, int64_t endMs, double& outMinVal, double& outMaxVal) const;
    void VisibleIndexBounds(int seriesIdx, int64_t startMs, int64_t endMs, int& outFirst, int& outLast) const;
    void ClampSelectionsToWindow();

    COLORREF SeriesColor(const ChartSeries& s, const ColorPalette& c) const;
    std::wstring EffectiveUnit(int seriesIdx) const;
    std::wstring FormatTimestamp(int64_t timestampMs, bool includeDate, bool includeOffset,
                                 bool includeSeconds = false) const;
    std::wstring FormatValue(double val, const std::wstring& unit, bool highPrecision = false) const;
    bool         WindowHasRepeatedLocalHour(int64_t startMs, int64_t endMs) const;
    ChartReadout BuildReadout(int seriesIdx, int pointIdx) const;

    void UpdateHoverAt(int x, int y);
    void MoveKeyboardPoint(int delta);
    void MoveKeyboardSeries(int delta);
    void JumpKeyboardEndpoint(bool toEnd);
    void NotifyUiaValueChanged(int seriesIdx);

    static LRESULT CALLBACK ChartProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
};

} // namespace rui
