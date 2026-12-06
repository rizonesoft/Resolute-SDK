#pragma once
// ── ResoluteUI Theme System ──────────────────────────────────────

#include <windows.h>
#include <dwmapi.h>
#include <cstdint>
#include <optional>
#include "export.h"

namespace rui {

struct ColorPalette {
    // ── Core
    COLORREF background;
    COLORREF surface;
    COLORREF surfaceHover;
    COLORREF surfaceActive;
    COLORREF toolbar;
    COLORREF text;
    COLORREF textSecondary;
    COLORREF border;
    COLORREF accent;
    COLORREF statusBar;
    COLORREF statusBarText;

    // ── Accent Variants
    COLORREF accentHover;
    COLORREF accentPressed;
    COLORREF accentSubtle;

    // ── Semantic Colors
    COLORREF success;
    COLORREF warning;
    COLORREF error;
    COLORREF info;

    // ── Surface Elevation
    COLORREF surfaceBase;     // level 0 — deepest
    COLORREF surfaceLow;      // level 1
    COLORREF surfaceMid;      // level 2
    COLORREF surfaceHigh;     // level 3 — most elevated

    // ── Overlay
    COLORREF scrim;
};

// Number of COLORREF fields in ColorPalette (for bulk lerping)
inline constexpr int kPaletteFieldCount =
    sizeof(ColorPalette) / sizeof(COLORREF);

RESUI_API extern ColorPalette DarkPalette;
RESUI_API extern ColorPalette LightPalette;

class RESUI_API Theme {
public:
    enum class Mode { Dark, Light, System };

    static bool IsDarkMode();
    static const ColorPalette& Colors();
    static bool IsDark();
    static Mode GetMode();
    static void Init();
    static void Toggle();           // instant: cycles Dark → Light → System
    static void AnimateToggle(float durationMs = 300.0f);  // smooth crossfade
    static void SetDark(bool dark);
    static void ApplyToWindow(HWND hwnd);
    static uint32_t IconColor();
    static uint32_t SecondaryIconColor();
    static uint32_t AccentIconColor();

    /// Foreground text color for controls painted over surface/toolbar (COLOR_BTNTEXT in high
    /// contrast so text pairs with COLOR_BTNFACE; Colors().text in normal mode).
    static COLORREF ControlTextColor();

    /// Foreground icon color (0xRRGGBB) for controls painted over surface/toolbar
    /// (COLOR_BTNTEXT in high contrast; IconColor() in normal mode).
    static uint32_t ControlIconColor();

    /// Foreground text color for selected/active items (COLOR_HIGHLIGHTTEXT in high contrast,
    /// Colors().text in normal mode).
    static COLORREF SelectedTextColor();

    /// Foreground icon color (0xRRGGBB) for selected/active items (COLOR_HIGHLIGHTTEXT in high
    /// contrast, IconColor() in normal mode).
    static uint32_t SelectedIconColor();

    /// Monotonically increasing counter incremented on every palette, theme, accent, or
    /// high-contrast refresh so controls invalidate cached coloured icon bitmaps automatically.
    static uint64_t PaletteGeneration();

    /// Read system accent color from DWM registry and derive variants.
    static void ReadSystemAccent();

    /// Apply a DWM system accent color, or Amber fallback when nullopt.
    static void ApplySystemAccent(std::optional<COLORREF> systemAccent);

    /// Alpha-composite fg over bg (alpha in [0, 1]).
    static COLORREF BlendOver(COLORREF fg, COLORREF bg, float alpha);

    /// WCAG 2.1 contrast ratio between two opaque RGB colors (1.0 to 21.0).
    static float ContrastRatio(COLORREF fg, COLORREF bg);

    /// Adjust fg lightness (preserving hue) until ContrastRatio(result, bg) >= minRatio.
    /// If minRatio is unreachable against bg (for example, 21:1 on mid-grey),
    /// falls back to pure white or pure black, whichever achieves higher contrast.
    static COLORREF EnsureContrast(COLORREF fg, COLORREF bg, float minRatio);

    /// Check if Windows High Contrast mode is active (cached on Init/RefreshHighContrast;
    /// read-only during paint; UI-thread mutators only).
    static bool IsHighContrast();

    /// Query hooks beneath IsHighContrast() and GetSysColor() for deterministic testing
    /// through the production code path. Pass nullptr to restore live Windows queries.
    using HighContrastQueryFn = bool(*)();
    using SysColorQueryFn     = COLORREF(*)(int nIndex);
    static void SetSystemQueryHooks(HighContrastQueryFn hcQuery, SysColorQueryFn sysColorQuery);

    /// Refresh cached high-contrast state and system-colour palette, cancel any in-flight
    /// theme crossfade when high contrast is active, clear cached SVGs, bump PaletteGeneration,
    /// and invoke the registered repaint callback. Consumers should call this on
    /// IsSystemSettingChangeMessage(...) notifications.
    static void RefreshHighContrast();

    /// Returns true for Windows messages that signal a high-contrast, system-colour, or
    /// theme change (WM_SYSCOLORCHANGE, WM_THEMECHANGED, and WM_SETTINGCHANGE for
    /// SPI_SETHIGHCONTRAST or ImmersiveColorSet).
    static bool IsSystemSettingChangeMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    /// Scrim overlay opacity (0.5 dark, 0.3 light).
    static float ScrimOpacity();

    /// Is a theme transition currently running?
    static bool IsTransitioning();

    /// Apply system backdrop material (Mica Alt). Win11 22H2+ only.
    static void ApplyBackdrop(HWND hwnd);

    /// Set the repaint callback invoked on each transition frame.
    using RepaintFn = void(*)();
    static void SetRepaintCallback(RepaintFn fn);

private:
    static Mode s_mode;
    static bool s_dark;

    // Transition state
    static ColorPalette s_fromPalette;
    static ColorPalette s_toPalette;
    static ColorPalette s_blendedPalette;
    static ColorPalette s_highContrastPalette;
    static COLORREF     s_hcHighlightText;
    static COLORREF     s_hcBtnText;
    static bool         s_highContrastActive;
    static float        s_transitionT;
    static uint32_t     s_transitionAnimId;
    static uint64_t     s_paletteGeneration;
    static RepaintFn    s_repaintFn;
    static HighContrastQueryFn s_hcQueryFn;
    static SysColorQueryFn     s_sysColorQueryFn;

    static void BlendPalettes(float t);
    static void RebuildHighContrastPalette();
};

} // namespace rui
