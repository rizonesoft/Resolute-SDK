#include <resolute/theme.h>
#include <resolute/animation.h>
#include <resolute/render.h>
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <mutex>

namespace rui {

// ── HSL helpers ─────────────────────────────────────────────
struct HSL { float h, s, l; };

static HSL RGBtoHSL(COLORREF c) {
    float r = GetRValue(c) / 255.0f;
    float g = GetGValue(c) / 255.0f;
    float b = GetBValue(c) / 255.0f;
    float mx = (std::max)({r, g, b});
    float mn = (std::min)({r, g, b});
    float d = mx - mn;
    HSL hsl{};
    hsl.l = (mx + mn) * 0.5f;
    if (d < 0.001f) { hsl.h = hsl.s = 0.0f; return hsl; }
    hsl.s = hsl.l > 0.5f ? d / (2.0f - mx - mn) : d / (mx + mn);
    if (mx == r) hsl.h = (g - b) / d + (g < b ? 6.0f : 0.0f);
    else if (mx == g) hsl.h = (b - r) / d + 2.0f;
    else hsl.h = (r - g) / d + 4.0f;
    hsl.h /= 6.0f;
    return hsl;
}

static float HueToRGB(float p, float q, float t) {
    if (t < 0.0f) t += 1.0f;
    if (t > 1.0f) t -= 1.0f;
    if (t < 1.0f/6.0f) return p + (q - p) * 6.0f * t;
    if (t < 0.5f) return q;
    if (t < 2.0f/3.0f) return p + (q - p) * (2.0f/3.0f - t) * 6.0f;
    return p;
}

static COLORREF HSLtoRGB(HSL hsl) {
    if (hsl.s < 0.001f) {
        BYTE v = static_cast<BYTE>(hsl.l * 255.0f);
        return RGB(v, v, v);
    }
    float q = hsl.l < 0.5f ? hsl.l * (1.0f + hsl.s)
                            : hsl.l + hsl.s - hsl.l * hsl.s;
    float p = 2.0f * hsl.l - q;
    BYTE r = static_cast<BYTE>(HueToRGB(p, q, hsl.h + 1.0f/3.0f) * 255.0f);
    BYTE g = static_cast<BYTE>(HueToRGB(p, q, hsl.h) * 255.0f);
    BYTE b = static_cast<BYTE>(HueToRGB(p, q, hsl.h - 1.0f/3.0f) * 255.0f);
    return RGB(r, g, b);
}

static COLORREF AdjustLightness(COLORREF c, float delta) {
    auto hsl = RGBtoHSL(c);
    hsl.l = (std::max)(0.0f, (std::min)(1.0f, hsl.l + delta));
    return HSLtoRGB(hsl);
}

static COLORREF BlendColor(COLORREF fg, COLORREF bg, float alpha) {
    BYTE r = static_cast<BYTE>(GetRValue(fg) * alpha + GetRValue(bg) * (1.0f - alpha));
    BYTE g = static_cast<BYTE>(GetGValue(fg) * alpha + GetGValue(bg) * (1.0f - alpha));
    BYTE b = static_cast<BYTE>(GetBValue(fg) * alpha + GetBValue(bg) * (1.0f - alpha));
    return RGB(r, g, b);
}

// ── Default Palettes ────────────────────────────────────────
// Warm neutral ramp and Amber fallback per DESIGN.md section 3.
ColorPalette DarkPalette {
    RGB(23,  25,  30),   // background    (#17191E)
    RGB(31,  34,  40),   // surface       (#1F2228)
    RGB(42,  46,  54),   // surfaceHover  (#2A2E36)
    RGB(255, 176, 32),   // surfaceActive (#FFB020)
    RGB(35,  38,  45),   // toolbar       (#23262D)
    RGB(236, 234, 229),  // text          (#ECEAE5)
    RGB(176, 179, 186),  // textSecondary (#B0B3BA)
    RGB(128, 133, 143),  // border        (#80858F)
    RGB(255, 176, 32),   // accent        (#FFB020 fallback)
    RGB(27,  29,  34),   // statusBar     (#1B1D22)
    RGB(176, 179, 186),  // statusBarText (#B0B3BA)

    RGB(255, 194, 83),   // accentHover   (#FFC253)
    RGB(225, 145, 0),    // accentPressed (#E19100)
    RGB(58,  48,  24),   // accentSubtle  (#3A3018 fallback)

    RGB(76,  175, 80),   // success
    RGB(255, 183, 77),   // warning
    RGB(239, 83,  80),   // error
    RGB(66,  165, 245),  // info

    RGB(18,  20,  24),   // surfaceBase   (#121418)
    RGB(23,  25,  30),   // surfaceLow    (#17191E)
    RGB(31,  34,  40),   // surfaceMid    (#1F2228)
    RGB(42,  46,  54),   // surfaceHigh   (#2A2E36)

    RGB(0,   0,   0),    // scrim
};

ColorPalette LightPalette {
    RGB(246, 245, 242),  // background    (#F6F5F2)
    RGB(236, 234, 229),  // surface       (#ECEAE5)
    RGB(226, 223, 216),  // surfaceHover  (#E2DFD8)
    RGB(138, 90,  0),    // surfaceActive (#8A5A00)
    RGB(252, 251, 249),  // toolbar       (#FCFBF9)
    RGB(23,  25,  30),   // text          (#17191E)
    RGB(86,  82,  74),   // textSecondary (#56524A)
    RGB(130, 126, 118),  // border        (#827E76)
    RGB(138, 90,  0),    // accent        (#8A5A00 fallback)
    RGB(232, 230, 224),  // statusBar     (#E8E6E0)
    RGB(86,  82,  74),   // statusBarText (#56524A)

    RGB(189, 123, 0),    // accentHover   (#BD7B00)
    RGB(76,  50,  0),    // accentPressed (#4C3200)
    RGB(246, 231, 198),  // accentSubtle  (#F6E7C6 fallback)

    RGB(56,  142, 60),   // success
    RGB(245, 124, 0),    // warning
    RGB(211, 47,  47),   // error
    RGB(25,  118, 210),  // info

    RGB(252, 251, 249),  // surfaceBase   (#FCFBF9)
    RGB(246, 245, 242),  // surfaceLow    (#F6F5F2)
    RGB(236, 234, 229),  // surfaceMid    (#ECEAE5)
    RGB(226, 223, 216),  // surfaceHigh   (#E2DFD8)

    RGB(0,   0,   0),    // scrim
};

// Immutable snapshots of the compiled default palettes for fallback restore.
static const ColorPalette kDefaultDarkPalette  = DarkPalette;
static const ColorPalette kDefaultLightPalette = LightPalette;
// ── Static State ────────────────────────────────────────────
bool Theme::s_dark = true;
Theme::Mode Theme::s_mode = Theme::Mode::System;
ColorPalette Theme::s_fromPalette{};
ColorPalette Theme::s_toPalette{};
ColorPalette Theme::s_blendedPalette{};
ColorPalette Theme::s_highContrastPalette{};
COLORREF     Theme::s_hcHighlightText = 0;
COLORREF     Theme::s_hcBtnText       = 0;
bool         Theme::s_highContrastActive = false;
float        Theme::s_transitionT = -1.0f;
uint32_t     Theme::s_transitionAnimId = 0;
uint64_t     Theme::s_paletteGeneration = 1;
Theme::RepaintFn Theme::s_repaintFn = nullptr;
Theme::HighContrastQueryFn Theme::s_hcQueryFn = nullptr;
Theme::SysColorQueryFn     Theme::s_sysColorQueryFn = nullptr;
static std::once_flag s_hcInitOnce;

static bool DefaultHighContrastQuery() {
    HIGHCONTRASTW hc{};
    hc.cbSize = sizeof(hc);
    if (!SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0)) {
        return false;
    }
    return (hc.dwFlags & HCF_HIGHCONTRASTON) != 0;
}

static COLORREF QuerySysColor(int index, Theme::SysColorQueryFn hook) {
    return hook ? hook(index) : ::GetSysColor(index);
}

void Theme::RebuildHighContrastPalette() {
    const COLORREF window        = QuerySysColor(COLOR_WINDOW,        s_sysColorQueryFn);
    const COLORREF windowText    = QuerySysColor(COLOR_WINDOWTEXT,    s_sysColorQueryFn);
    const COLORREF highlight     = QuerySysColor(COLOR_HIGHLIGHT,     s_sysColorQueryFn);
    const COLORREF highlightText = QuerySysColor(COLOR_HIGHLIGHTTEXT, s_sysColorQueryFn);
    const COLORREF btnText       = QuerySysColor(COLOR_BTNTEXT,       s_sysColorQueryFn);
    const COLORREF btnFace       = QuerySysColor(COLOR_BTNFACE,       s_sysColorQueryFn);
    const COLORREF grayText      = QuerySysColor(COLOR_GRAYTEXT,      s_sysColorQueryFn);
    const COLORREF hotlight      = QuerySysColor(COLOR_HOTLIGHT,      s_sysColorQueryFn);

    s_hcHighlightText = highlightText;
    s_hcBtnText       = btnText;
    s_highContrastPalette = ColorPalette{
        window,      // background
        btnFace,     // surface
        btnFace,     // surfaceHover (pairs with btnText)
        highlight,   // surfaceActive
        btnFace,     // toolbar (pairs with btnText)
        windowText,  // text
        grayText,    // textSecondary
        btnText,     // border
        highlight,   // accent
        btnFace,     // statusBar
        btnText,     // statusBarText

        hotlight,    // accentHover
        highlight,   // accentPressed
        highlight,   // accentSubtle (selected fill, pairs with COLOR_HIGHLIGHTTEXT)

        windowText,  // success
        hotlight,    // warning
        highlight,   // error
        hotlight,    // info

        window,      // surfaceBase
        window,      // surfaceLow
        btnFace,     // surfaceMid
        btnFace,     // surfaceHigh

        window,      // scrim
    };
}

static void EnsureHighContrastInitialized() {
    std::call_once(s_hcInitOnce, []() {
        Theme::RefreshHighContrast();
    });
}

// ── Core ────────────────────────────────────────────────────
bool Theme::IsDarkMode() {
    DWORD value = 1;
    DWORD size  = sizeof(value);
    RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme",
        RRF_RT_DWORD, nullptr, &value, &size
    );
    return value == 0;
}

const ColorPalette& Theme::Colors() {
    EnsureHighContrastInitialized();
    if (s_highContrastActive) {
        return s_highContrastPalette;
    }
    if (s_transitionT >= 0.0f && s_transitionT <= 1.0f)
        return s_blendedPalette;
    return s_dark ? DarkPalette : LightPalette;
}

bool Theme::IsDark() { return s_dark; }
Theme::Mode Theme::GetMode() { return s_mode; }

// ── Undocumented uxtheme dark mode APIs ─────────────────────
// Same approach used by Windows Explorer, Notepad, etc.
// Must call SetPreferredAppMode BEFORE any windows are created.
using FnSetPreferredAppMode = int (WINAPI*)(int);   // ordinal 135
using FnFlushMenuThemes     = void (WINAPI*)();     // ordinal 136
using FnAllowDarkModeForWindow = bool (WINAPI*)(HWND, bool); // ordinal 133

static FnSetPreferredAppMode   s_pSetAppMode  = nullptr;
static FnFlushMenuThemes       s_pFlushMenus  = nullptr;
static FnAllowDarkModeForWindow s_pAllowDark  = nullptr;

static void LoadDarkModeAPIs() {
    static bool loaded = false;
    if (loaded) return;
    loaded = true;
    HMODULE hUx = LoadLibraryW(L"uxtheme.dll");
    if (!hUx) return;
    s_pSetAppMode = reinterpret_cast<FnSetPreferredAppMode>(
        GetProcAddress(hUx, MAKEINTRESOURCEA(135)));
    s_pFlushMenus = reinterpret_cast<FnFlushMenuThemes>(
        GetProcAddress(hUx, MAKEINTRESOURCEA(136)));
    s_pAllowDark = reinterpret_cast<FnAllowDarkModeForWindow>(
        GetProcAddress(hUx, MAKEINTRESOURCEA(133)));
}

void Theme::Init() {
    s_mode = Mode::System;
    s_dark = IsDarkMode();
    ReadSystemAccent();
    RefreshHighContrast();

    // Must be called before any window is created
    LoadDarkModeAPIs();
    // 0=Default, 1=AllowDark, 2=ForceDark, 3=ForceLight
    if (s_pSetAppMode) s_pSetAppMode(s_dark ? 2 : 0);
}

void Theme::Toggle() {
    switch (s_mode) {
    case Mode::Dark:   s_mode = Mode::Light;  s_dark = false;         break;
    case Mode::Light:  s_mode = Mode::System; s_dark = IsDarkMode();  break;
    case Mode::System: s_mode = Mode::Dark;   s_dark = true;          break;
    }
    ++s_paletteGeneration;
}

void Theme::SetDark(bool dark) {
    s_dark = dark;
    ++s_paletteGeneration;
}

void Theme::ApplyToWindow(HWND hwnd) {
    BOOL dark = s_dark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));

    // Update dark mode preference and flush menu themes on toggle
    if (s_pSetAppMode) s_pSetAppMode(s_dark ? 2 : 0);
    if (s_pAllowDark) s_pAllowDark(hwnd, s_dark);
    if (s_pFlushMenus) s_pFlushMenus();
}

uint32_t Theme::IconColor() {
    auto& c = Colors();
    return (GetRValue(c.text) << 16) | (GetGValue(c.text) << 8) | GetBValue(c.text);
}

uint32_t Theme::SecondaryIconColor() {
    auto& c = Colors();
    return (GetRValue(c.textSecondary) << 16) | (GetGValue(c.textSecondary) << 8) | GetBValue(c.textSecondary);
}

uint32_t Theme::AccentIconColor() {
    auto& c = Colors();
    return (GetRValue(c.accent) << 16) | (GetGValue(c.accent) << 8) | GetBValue(c.accent);
}

COLORREF Theme::ControlTextColor() {
    EnsureHighContrastInitialized();
    if (s_highContrastActive) {
        return s_hcBtnText;
    }
    return Colors().text;
}

uint32_t Theme::ControlIconColor() {
    const COLORREF cr = ControlTextColor();
    return (GetRValue(cr) << 16) | (GetGValue(cr) << 8) | GetBValue(cr);
}

COLORREF Theme::SelectedTextColor() {
    EnsureHighContrastInitialized();
    if (s_highContrastActive) {
        return s_hcHighlightText;
    }
    return Colors().text;
}

uint32_t Theme::SelectedIconColor() {
    const COLORREF cr = SelectedTextColor();
    return (GetRValue(cr) << 16) | (GetGValue(cr) << 8) | GetBValue(cr);
}

uint64_t Theme::PaletteGeneration() {
    return s_paletteGeneration;
}

// ── Contrast Helpers ────────────────────────────────────────
static float SrgbChannelToLinear(BYTE channel) {
    float c = static_cast<float>(channel) / 255.0f;
    return c <= 0.03928f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

static float RelativeLuminance(COLORREF c) {
    return 0.2126f * SrgbChannelToLinear(GetRValue(c)) +
           0.7152f * SrgbChannelToLinear(GetGValue(c)) +
           0.0722f * SrgbChannelToLinear(GetBValue(c));
}

COLORREF Theme::BlendOver(COLORREF fg, COLORREF bg, float alpha) {
    float clamped = (std::max)(0.0f, (std::min)(1.0f, alpha));
    return BlendColor(fg, bg, clamped);
}

float Theme::ContrastRatio(COLORREF fg, COLORREF bg) {
    float l1 = RelativeLuminance(fg);
    float l2 = RelativeLuminance(bg);
    if (l1 < l2) std::swap(l1, l2);
    return (l1 + 0.05f) / (l2 + 0.05f);
}

COLORREF Theme::EnsureContrast(COLORREF fg, COLORREF bg, float minRatio) {
    if (ContrastRatio(fg, bg) >= minRatio) {
        return fg;
    }

    auto searchDirection = [&](bool lighten) -> std::optional<COLORREF> {
        HSL base = RGBtoHSL(fg);
        HSL extreme = base;
        extreme.l = lighten ? 1.0f : 0.0f;
        COLORREF extremeRgb = HSLtoRGB(extreme);
        if (ContrastRatio(extremeRgb, bg) < minRatio) {
            return std::nullopt;
        }
        float lo = lighten ? base.l : 0.0f;
        float hi = lighten ? 1.0f : base.l;
        COLORREF best = extremeRgb;
        for (int i = 0; i < 16; ++i) {
            float mid = (lo + hi) * 0.5f;
            HSL cand = base;
            cand.l = mid;
            COLORREF rgb = HSLtoRGB(cand);
            if (ContrastRatio(rgb, bg) >= minRatio) {
                best = rgb;
                if (lighten) {
                    hi = mid;
                } else {
                    lo = mid;
                }
            } else {
                if (lighten) {
                    lo = mid;
                } else {
                    hi = mid;
                }
            }
        }
        return best;
    };

    bool preferLighten = RelativeLuminance(bg) < 0.5f;
    if (auto found = searchDirection(preferLighten)) {
        return *found;
    }
    if (auto found = searchDirection(!preferLighten)) {
        return *found;
    }
    COLORREF white = RGB(255, 255, 255);
    COLORREF black = RGB(0, 0, 0);
    return ContrastRatio(white, bg) >= ContrastRatio(black, bg) ? white : black;
}

// ── System Accent ───────────────────────────────────────────
void Theme::ApplySystemAccent(std::optional<COLORREF> systemAccent) {
    if (systemAccent.has_value()) {
        COLORREF accent        = *systemAccent;
        COLORREF accentHover   = AdjustLightness(accent, 0.10f);
        COLORREF accentPressed = AdjustLightness(accent, -0.12f);

        DarkPalette.accent        = accent;
        DarkPalette.surfaceActive = accent;
        DarkPalette.accentHover   = accentHover;
        DarkPalette.accentPressed = accentPressed;
        DarkPalette.accentSubtle  = BlendColor(accent, DarkPalette.background, 0.12f);

        LightPalette.accent        = accent;
        LightPalette.surfaceActive = accent;
        LightPalette.accentHover   = accentHover;
        LightPalette.accentPressed = accentPressed;
        LightPalette.accentSubtle  = BlendColor(accent, LightPalette.background, 0.10f);
    } else {
        DarkPalette.accent        = kDefaultDarkPalette.accent;
        DarkPalette.surfaceActive = kDefaultDarkPalette.surfaceActive;
        DarkPalette.accentHover   = AdjustLightness(kDefaultDarkPalette.accent, 0.10f);
        DarkPalette.accentPressed = AdjustLightness(kDefaultDarkPalette.accent, -0.12f);
        DarkPalette.accentSubtle  = kDefaultDarkPalette.accentSubtle;

        LightPalette.accent        = kDefaultLightPalette.accent;
        LightPalette.surfaceActive = kDefaultLightPalette.surfaceActive;
        LightPalette.accentHover   = AdjustLightness(kDefaultLightPalette.accent, 0.10f);
        LightPalette.accentPressed = AdjustLightness(kDefaultLightPalette.accent, -0.12f);
        LightPalette.accentSubtle  = kDefaultLightPalette.accentSubtle;
    }
    ++s_paletteGeneration;
}

void Theme::ReadSystemAccent() {
    DWORD abgr = 0;
    DWORD size = sizeof(abgr);
    LSTATUS status = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\DWM",
        L"AccentColor",
        RRF_RT_DWORD, nullptr, &abgr, &size
    );

    if (status == ERROR_SUCCESS) {
        ApplySystemAccent(static_cast<COLORREF>(abgr & 0x00FFFFFF));
    } else {
        ApplySystemAccent(std::nullopt);
    }
}

// ── High Contrast ───────────────────────────────────────────
bool Theme::IsHighContrast() {
    EnsureHighContrastInitialized();
    return s_highContrastActive;
}

void Theme::SetSystemQueryHooks(HighContrastQueryFn hcQuery, SysColorQueryFn sysColorQuery) {
    EnsureHighContrastInitialized();
    s_hcQueryFn = hcQuery;
    s_sysColorQueryFn = sysColorQuery;
    RefreshHighContrast();
}

void Theme::RefreshHighContrast() {
    s_highContrastActive = s_hcQueryFn ? s_hcQueryFn() : DefaultHighContrastQuery();
    if (s_highContrastActive) {
        if (s_transitionAnimId) {
            AnimationManager::Instance().Cancel(s_transitionAnimId);
            s_transitionAnimId = 0;
        }
        s_transitionT = -1.0f;
        RebuildHighContrastPalette();
    }
    RenderContext::ClearSvgCache();
    ++s_paletteGeneration;
    if (s_repaintFn) {
        s_repaintFn();
    }
}

bool Theme::IsSystemSettingChangeMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_SYSCOLORCHANGE || msg == WM_THEMECHANGED) {
        return true;
    }
    if (msg == WM_SETTINGCHANGE) {
        if (wParam == SPI_SETHIGHCONTRAST) {
            return true;
        }
        if (lParam != 0) {
            const auto* name = reinterpret_cast<const wchar_t*>(lParam);
            if (wcscmp(name, L"ImmersiveColorSet") == 0) {
                return true;
            }
        }
    }
    return false;
}

float Theme::ScrimOpacity() {
    return s_dark ? 0.5f : 0.3f;
}

// ── Animated Theme Transition ───────────────────────────────
void Theme::SetRepaintCallback(RepaintFn fn) {
    s_repaintFn = fn;
}

bool Theme::IsTransitioning() {
    if (IsHighContrast()) {
        return false;
    }
    return s_transitionT >= 0.0f && s_transitionT < 1.0f;
}

void Theme::BlendPalettes(float t) {
    const auto* from = reinterpret_cast<const COLORREF*>(&s_fromPalette);
    const auto* to   = reinterpret_cast<const COLORREF*>(&s_toPalette);
    auto*       out  = reinterpret_cast<COLORREF*>(&s_blendedPalette);

    for (int i = 0; i < kPaletteFieldCount; i++) {
        out[i] = LerpColor(from[i], to[i], t);
    }
}

void Theme::AnimateToggle(float durationMs) {
    // Cancel any existing transition
    if (s_transitionAnimId) {
        AnimationManager::Instance().Cancel(s_transitionAnimId);
        s_transitionAnimId = 0;
    }

    if (IsHighContrast()) {
        // Advance the underlying mode once, clear any transition state, and repaint
        // immediately without crossfading over system colours.
        s_transitionT = -1.0f;
        Toggle();
        RebuildHighContrastPalette();
        RenderContext::ClearSvgCache();
        if (s_repaintFn) s_repaintFn();
        return;
    }

    // Snapshot current colors as the "from" palette
    const auto& current = Colors();
    s_fromPalette = current;

    // Switch to the new mode
    Toggle();

    // New target palette
    s_toPalette = s_dark ? DarkPalette : LightPalette;

    // Initialize blend
    s_transitionT = 0.0f;
    s_blendedPalette = s_fromPalette;

    // Animate
    s_transitionAnimId = AnimationManager::Instance().Animate(
        0.0f, 1.0f, durationMs, ease::OutCubic,
        [](float val, const Animation&) {
            if (IsHighContrast()) {
                s_transitionT = -1.0f;
                if (s_transitionAnimId) {
                    AnimationManager::Instance().Cancel(s_transitionAnimId);
                    s_transitionAnimId = 0;
                }
                if (s_repaintFn) s_repaintFn();
                return;
            }
            s_transitionT = val;
            BlendPalettes(val);
            if (s_repaintFn) s_repaintFn();
        },
        []() {
            // Transition complete — reset state
            s_transitionT = -1.0f;
            s_transitionAnimId = 0;
            if (s_repaintFn) s_repaintFn();
        }
    );
}

// ── Backdrop (Mica Alt) ─────────────────────────────────────
void Theme::ApplyBackdrop(HWND hwnd) {
    // DWMWA_SYSTEMBACKDROP_TYPE = 38 (Win11 22H2+ Build 22621)
    // Values: 0=Auto, 1=None, 2=Mica, 3=Acrylic, 4=Mica Alt (Tabbed)
    constexpr DWORD DWMWA_SYSTEMBACKDROP = 38;
    DWORD backdropType = 4; // Mica Alt
    HRESULT hr = DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP,
        &backdropType, sizeof(backdropType));

    if (SUCCEEDED(hr)) {
        // Extend frame into entire client area for Mica to show through
        MARGINS margins = { -1, -1, -1, -1 };
        DwmExtendFrameIntoClientArea(hwnd, &margins);
    }
}

} // namespace rui
