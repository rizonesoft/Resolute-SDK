// High-contrast system-colour palette override tests. D01 T01 §9.

#include <catch2/catch_test_macros.hpp>

#include <resolute/animation.h>
#include <resolute/controls/sidebar.h>
#include <resolute/controls/toolbar.h>
#include <resolute/render.h>
#include <resolute/theme.h>

#include "ui_host.h"

#include <d2d1.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

struct FakeSysColors {
    bool     active        = false;
    COLORREF window        = RGB(0x05, 0x09, 0x0E);
    COLORREF windowText    = RGB(0xF1, 0xE7, 0xD2);
    COLORREF highlight     = RGB(0x12, 0x34, 0x56);
    COLORREF highlightText = RGB(0xFE, 0xDC, 0xBA);
    COLORREF btnText       = RGB(0x9A, 0xBC, 0xDE);
    COLORREF btnFace       = RGB(0x21, 0x29, 0x33);
    COLORREF grayText      = RGB(0x68, 0x79, 0x8A);
    COLORREF hotlight      = RGB(0x33, 0xCC, 0x99);
};

FakeSysColors g_fakeSys;

bool FakeHighContrastQuery() {
    return g_fakeSys.active;
}

COLORREF FakeSysColorQuery(int index) {
    switch (index) {
    case COLOR_WINDOW:        return g_fakeSys.window;
    case COLOR_WINDOWTEXT:    return g_fakeSys.windowText;
    case COLOR_HIGHLIGHT:     return g_fakeSys.highlight;
    case COLOR_HIGHLIGHTTEXT: return g_fakeSys.highlightText;
    case COLOR_BTNTEXT:       return g_fakeSys.btnText;
    case COLOR_BTNFACE:       return g_fakeSys.btnFace;
    case COLOR_GRAYTEXT:      return g_fakeSys.grayText;
    case COLOR_HOTLIGHT:      return g_fakeSys.hotlight;
    default:                  return g_fakeSys.window;
    }
}

struct ScopedHighContrastHooks {
    rui::Theme::Mode savedMode = rui::Theme::GetMode();
    bool             savedDark = rui::Theme::IsDark();

    ScopedHighContrastHooks() {
        g_fakeSys = FakeSysColors{};
        rui::Theme::SetSystemQueryHooks(&FakeHighContrastQuery, &FakeSysColorQuery);
    }
    ~ScopedHighContrastHooks() {
        rui::Theme::SetRepaintCallback(nullptr);
        rui::Theme::SetSystemQueryHooks(nullptr, nullptr);
        rui::Theme::ApplySystemAccent(std::nullopt);
        while (rui::Theme::GetMode() != savedMode) {
            rui::Theme::Toggle();
        }
        rui::Theme::SetDark(savedDark);
    }
};

uint32_t ExpectedRgb24(COLORREF cr) {
    return (static_cast<uint32_t>(GetRValue(cr)) << 16) |
           (static_cast<uint32_t>(GetGValue(cr)) << 8) |
           static_cast<uint32_t>(GetBValue(cr));
}

struct Bitmap {
    UINT w = 0;
    UINT h = 0;
    std::vector<uint32_t> px;  // BGRA
};

IWICImagingFactory* WicFactory() {
    static ComPtr<IWICImagingFactory> factory = [] {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        ComPtr<IWICImagingFactory> f;
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
        return f;
    }();
    return factory.Get();
}

Bitmap RenderControl(UINT w, UINT h, const std::function<bool(ID2D1RenderTarget*)>& paint) {
    Bitmap out{w, h, {}};
    ComPtr<IWICBitmap> bmp;
    REQUIRE(SUCCEEDED(WicFactory()->CreateBitmap(w, h, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bmp)));
    auto props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
    ComPtr<ID2D1RenderTarget> rt;
    REQUIRE(SUCCEEDED(rui::RenderContext::D2D()->CreateWicBitmapRenderTarget(bmp.Get(), props, &rt)));
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    REQUIRE(paint(rt.Get()));
    out.px.assign(static_cast<size_t>(w) * h, 0);
    WICRect rc{0, 0, static_cast<INT>(w), static_cast<INT>(h)};
    REQUIRE(SUCCEEDED(bmp->CopyPixels(&rc, w * 4, w * h * 4, reinterpret_cast<BYTE*>(out.px.data()))));
    return out;
}

COLORREF PixelColor(const Bitmap& b, UINT x, UINT y) {
    uint32_t bgra = b.px[static_cast<size_t>(y) * b.w + x];
    BYTE bl = static_cast<BYTE>(bgra & 0xFF);
    BYTE gr = static_cast<BYTE>((bgra >> 8) & 0xFF);
    BYTE rd = static_cast<BYTE>((bgra >> 16) & 0xFF);
    return RGB(rd, gr, bl);
}

bool ColorNear(COLORREF a, COLORREF b, int tol = 4) {
    return std::abs(static_cast<int>(GetRValue(a)) - static_cast<int>(GetRValue(b))) <= tol &&
           std::abs(static_cast<int>(GetGValue(a)) - static_cast<int>(GetGValue(b))) <= tol &&
           std::abs(static_cast<int>(GetBValue(a)) - static_cast<int>(GetBValue(b))) <= tol;
}

int CountPixelsNear(const Bitmap& b, UINT x0, UINT y0, UINT x1, UINT y1, COLORREF target, int tol = 6) {
    int count = 0;
    for (UINT y = y0; y < y1 && y < b.h; ++y) {
        for (UINT x = x0; x < x1 && x < b.w; ++x) {
            if (ColorNear(PixelColor(b, x, y), target, tol)) {
                ++count;
            }
        }
    }
    return count;
}

int g_repaintCount = 0;
void TestRepaintCallback() {
    ++g_repaintCount;
}

HWND g_notifyHost = nullptr;
rui::Sidebar* g_notifySidebar = nullptr;
rui::Toolbar* g_notifyToolbar = nullptr;
int  g_notifyRepaints = 0;
bool g_lastToolbarRepaintOk = false;
void HostRepaintCallback() {
    ++g_notifyRepaints;
    if (g_notifySidebar) {
        g_notifySidebar->Repaint();
    }
    if (g_notifyToolbar) {
        g_notifyToolbar->Repaint();
        g_lastToolbarRepaintOk = true;
    }
    if (g_notifyHost) {
        RedrawWindow(g_notifyHost, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    }
}

LRESULT CALLBACK HighContrastHostProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (rui::Theme::IsSystemSettingChangeMessage(msg, wParam, lParam)) {
        rui::Theme::RefreshHighContrast();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

TEST_CASE("High contrast resolves all 23 palette tokens and asymmetric-RGB icon helpers from GetSysColor",
          "[ui][theme][highcontrast]") {
    ScopedHighContrastHooks guard;
    rui::Theme::SetDark(true);
    rui::Theme::ApplySystemAccent(std::nullopt);

    const COLORREF normalDarkBg = rui::Theme::Colors().background;
    const COLORREF normalDarkAccent = rui::Theme::Colors().accent;

    g_fakeSys.active = true;
    rui::Theme::RefreshHighContrast();

    REQUIRE(rui::Theme::IsHighContrast());
    const auto& c = rui::Theme::Colors();

    // All 23 ColorPalette fields must resolve from the injected Windows system roles.
    CHECK(c.background    == g_fakeSys.window);
    CHECK(c.surface       == g_fakeSys.btnFace);
    CHECK(c.surfaceHover  == g_fakeSys.btnFace);
    CHECK(c.surfaceActive == g_fakeSys.highlight);
    CHECK(c.toolbar       == g_fakeSys.btnFace);
    CHECK(c.text          == g_fakeSys.windowText);
    CHECK(c.textSecondary == g_fakeSys.grayText);
    CHECK(c.border        == g_fakeSys.btnText);
    CHECK(c.accent        == g_fakeSys.highlight);
    CHECK(c.statusBar     == g_fakeSys.btnFace);
    CHECK(c.statusBarText == g_fakeSys.btnText);

    CHECK(c.accentHover   == g_fakeSys.hotlight);
    CHECK(c.accentPressed == g_fakeSys.highlight);
    CHECK(c.accentSubtle  == g_fakeSys.highlight);

    CHECK(c.success       == g_fakeSys.windowText);
    CHECK(c.warning       == g_fakeSys.hotlight);
    CHECK(c.error         == g_fakeSys.highlight);
    CHECK(c.info          == g_fakeSys.hotlight);

    CHECK(c.surfaceBase   == g_fakeSys.window);
    CHECK(c.surfaceLow    == g_fakeSys.window);
    CHECK(c.surfaceMid    == g_fakeSys.btnFace);
    CHECK(c.surfaceHigh   == g_fakeSys.btnFace);
    CHECK(c.scrim         == g_fakeSys.window);

    // Control foreground pairs COLOR_BTNTEXT on COLOR_BTNFACE; selected pairs HIGHLIGHTTEXT on HIGHLIGHT.
    CHECK(rui::Theme::ControlTextColor()  == g_fakeSys.btnText);
    CHECK(rui::Theme::SelectedTextColor() == g_fakeSys.highlightText);

    // Asymmetric RGB byte-order check on all five 0xRRGGBB icon helpers.
    CHECK(rui::Theme::IconColor()          == ExpectedRgb24(g_fakeSys.windowText));
    CHECK(rui::Theme::SecondaryIconColor() == ExpectedRgb24(g_fakeSys.grayText));
    CHECK(rui::Theme::AccentIconColor()    == ExpectedRgb24(g_fakeSys.highlight));
    CHECK(rui::Theme::ControlIconColor()   == ExpectedRgb24(g_fakeSys.btnText));
    CHECK(rui::Theme::SelectedIconColor()  == ExpectedRgb24(g_fakeSys.highlightText));

    // Toggling off restores the warm ramp and active system accent.
    const COLORREF customAccent = RGB(0x20, 0x80, 0xE0);
    rui::Theme::ApplySystemAccent(customAccent);
    g_fakeSys.active = false;
    rui::Theme::RefreshHighContrast();

    REQUIRE_FALSE(rui::Theme::IsHighContrast());
    CHECK(rui::Theme::Colors().background == normalDarkBg);
    CHECK(rui::Theme::Colors().accent != normalDarkAccent);
    CHECK(rui::Theme::Colors().accent != g_fakeSys.highlight);
}

TEST_CASE("AnimateToggle advances mode without crossfading in high contrast and cancels mid-crossfade on entry",
          "[ui][theme][highcontrast]") {
    ScopedHighContrastHooks guard;
    g_repaintCount = 0;
    rui::Theme::SetRepaintCallback(&TestRepaintCallback);

    // 1. Direct mid-crossfade cancellation proof: enter HC mid-crossfade, then exit HC
    //    immediately WITHOUT calling AnimateToggle again. The old animation must stay cancelled.
    rui::Theme::SetDark(true);
    while (rui::Theme::GetMode() != rui::Theme::Mode::Dark) {
        rui::Theme::Toggle();
    }
    rui::Theme::AnimateToggle(300.0f);
    REQUIRE(rui::Theme::GetMode() == rui::Theme::Mode::Light);
    REQUIRE(rui::Theme::IsTransitioning());

    g_fakeSys.active = true;
    rui::Theme::RefreshHighContrast();
    CHECK_FALSE(rui::Theme::IsTransitioning());
    CHECK(rui::Theme::Colors().background == g_fakeSys.window);

    g_fakeSys.active = false;
    rui::Theme::RefreshHighContrast();
    const int repaintsAfterExit = g_repaintCount;
    rui::AnimationManager::Instance().Flush();
    CHECK(rui::Theme::GetMode() == rui::Theme::Mode::Light);
    CHECK_FALSE(rui::Theme::IsTransitioning());
    CHECK(rui::Theme::Colors().background == rui::LightPalette.background);
    CHECK(g_repaintCount == repaintsAfterExit);

    // 2. Invoking AnimateToggle while high contrast is active advances mode once without blending.
    g_fakeSys.active = true;
    rui::Theme::RefreshHighContrast();
    const int repaintsBefore = g_repaintCount;
    rui::Theme::AnimateToggle(300.0f);
    CHECK(rui::Theme::GetMode() == rui::Theme::Mode::System);
    CHECK_FALSE(rui::Theme::IsTransitioning());
    CHECK(g_repaintCount > repaintsBefore);
    CHECK(rui::Theme::Colors().background == g_fakeSys.window);

    rui::Theme::AnimateToggle(300.0f);
    CHECK(rui::Theme::GetMode() == rui::Theme::Mode::Dark);
    CHECK_FALSE(rui::Theme::IsTransitioning());

    // Exiting high contrast restores exact Dark warm ramp with no active transition.
    g_fakeSys.active = false;
    rui::Theme::RefreshHighContrast();
    CHECK_FALSE(rui::Theme::IsTransitioning());
    CHECK(rui::Theme::GetMode() == rui::Theme::Mode::Dark);
    CHECK(rui::Theme::Colors().background == rui::DarkPalette.background);
}

TEST_CASE("IsSystemSettingChangeMessage recognizes high-contrast and colour notifications",
          "[ui][theme][highcontrast]") {
    CHECK(rui::Theme::IsSystemSettingChangeMessage(WM_SYSCOLORCHANGE, 0, 0));
    CHECK(rui::Theme::IsSystemSettingChangeMessage(WM_THEMECHANGED, 0, 0));
    CHECK(rui::Theme::IsSystemSettingChangeMessage(WM_SETTINGCHANGE, SPI_SETHIGHCONTRAST, 0));
    CHECK(rui::Theme::IsSystemSettingChangeMessage(
        WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(L"ImmersiveColorSet")));
    CHECK_FALSE(rui::Theme::IsSystemSettingChangeMessage(
        WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(L"Environment")));
    CHECK_FALSE(rui::Theme::IsSystemSettingChangeMessage(WM_SIZE, 0, 0));
}

TEST_CASE("Painted Sidebar and Toolbar repaint live across high-contrast on, switch, and off including icon-only regions",
          "[ui][theme][highcontrast]") {
    ScopedHighContrastHooks guard;
    REQUIRE(rui::RenderContext::Init());

    uitest::HiddenHost host(L"ResoluteHighContrastTestHost", &HighContrastHostProc, false, 800, 500);
    REQUIRE(host.hwnd != nullptr);
    g_notifyHost = host.hwnd;
    g_notifyRepaints = 0;
    rui::Theme::SetRepaintCallback(&HostRepaintCallback);

    rui::Sidebar sidebar;
    sidebar.Create(host.hwnd, GetModuleHandleW(nullptr), 2001);
    sidebar.UpdateDpi(96);
    sidebar.Resize(0, 0, 200, 320);
    REQUIRE(sidebar.Selected() == 0);

    rui::Toolbar toolbar;
    toolbar.Create(host.hwnd, GetModuleHandleW(nullptr), 2002);
    toolbar.UpdateDpi(96);
    toolbar.Resize(0, 0, 500, 40);
    g_notifySidebar = &sidebar;
    g_notifyToolbar = &toolbar;
    g_lastToolbarRepaintOk = false;

    // Settle initial Sidebar enter animation so items render at full opacity.
    rui::AnimationManager::Instance().Flush();

    // 1. Initial normal Dark render.
    g_fakeSys.active = false;
    rui::Theme::SetDark(true);
    rui::Theme::ApplySystemAccent(std::nullopt);
    rui::Theme::RefreshHighContrast();
    Bitmap sbNormal = RenderControl(200, 320, [&](ID2D1RenderTarget* rt) { return sidebar.RenderTo(rt); });
    Bitmap tbNormal = RenderControl(500, 40,  [&](ID2D1RenderTarget* rt) { return toolbar.RenderTo(rt); });
    CHECK(ColorNear(PixelColor(sbNormal, 195, 5), rui::DarkPalette.surface));
    CHECK(ColorNear(PixelColor(tbNormal, 250, 20), rui::DarkPalette.toolbar));

    // 2. High Contrast Theme A ON via real WM_SYSCOLORCHANGE notification:
    //    Dark btnFace + light btnText while windowText is deliberately DARK (proving Toolbar
    //    pairs COLOR_BTNTEXT over COLOR_BTNFACE, not COLOR_WINDOWTEXT!).
    g_fakeSys.active        = true;
    g_fakeSys.window        = RGB(0xF8, 0xF8, 0xF8);
    g_fakeSys.windowText    = RGB(0x10, 0x10, 0x10);
    g_fakeSys.btnFace       = RGB(0x14, 0x18, 0x22);
    g_fakeSys.btnText       = RGB(0x00, 0xFF, 0x80);
    g_fakeSys.highlight     = RGB(0x00, 0x70, 0xE0);
    g_fakeSys.highlightText = RGB(0xFF, 0xFF, 0xFF);
    const uint64_t genBeforeA = rui::Theme::PaletteGeneration();
    const int notifyBeforeA = g_notifyRepaints;
    g_lastToolbarRepaintOk = false;
    SendMessageW(host.hwnd, WM_SYSCOLORCHANGE, 0, 0);
    CHECK(g_notifyRepaints == notifyBeforeA + 1);
    CHECK(g_lastToolbarRepaintOk);
    CHECK(rui::Theme::PaletteGeneration() > genBeforeA);

    // Capture Sidebar before hover, then drive keyboard focus on Toolbar and hover on Sidebar row 1.
    Bitmap sbHcABeforeHover = RenderControl(200, 320, [&](ID2D1RenderTarget* rt) { return sidebar.RenderTo(rt); });
    SendMessageW(toolbar.Handle(), WM_SETFOCUS, 0, 0);
    SendMessageW(toolbar.Handle(), WM_KEYDOWN, VK_RIGHT, 0);
    SendMessageW(sidebar.Handle(), WM_MOUSEMOVE, 0, MAKELPARAM(80, 100));
    rui::AnimationManager::Instance().Flush();

    Bitmap sbHcA = RenderControl(200, 320, [&](ID2D1RenderTarget* rt) { return sidebar.RenderTo(rt); });
    Bitmap tbHcA = RenderControl(500, 40,  [&](ID2D1RenderTarget* rt) { return toolbar.RenderTo(rt); });
    CHECK(ColorNear(PixelColor(sbHcA, 195, 5), g_fakeSys.btnFace));
    CHECK(CountPixelsNear(sbHcA, 10, 30, 190, 90, g_fakeSys.highlight) > 500);
    CHECK(CountPixelsNear(sbHcA, 10, 30, 190, 90, g_fakeSys.highlightText) > 20);
    // Hovered Sidebar row (y in [75..125]) renders a visible high-contrast COLOR_BTNTEXT border.
    int hoverRowDiffs = 0;
    for (UINT y = 75; y < 125; ++y) {
        for (UINT x = 5; x < 195; ++x) {
            if (sbHcA.px[static_cast<size_t>(y) * sbHcA.w + x] !=
                sbHcABeforeHover.px[static_cast<size_t>(y) * sbHcABeforeHover.w + x]) {
                ++hoverRowDiffs;
            }
        }
    }
    CHECK(hoverRowDiffs > 100);
    CHECK(CountPixelsNear(sbHcA, 5, 75, 195, 125, g_fakeSys.btnText, 12) > 100);
    CHECK(ColorNear(PixelColor(tbHcA, 250, 20), g_fakeSys.btnFace));
    // Right-aligned icon-only region (x in [380..495], zero labels): icons use COLOR_BTNTEXT on COLOR_BTNFACE.
    CHECK(CountPixelsNear(tbHcA, 380, 0, 495, 40, g_fakeSys.btnText, 12) > 20);
    // Focus ring on keyboard-focused Toolbar button is visible (COLOR_HIGHLIGHT).
    CHECK(CountPixelsNear(tbHcA, 0, 0, 200, 40, g_fakeSys.highlight, 18) > 10);

    // 3. Switch directly from High Contrast Theme A -> Theme B via WM_SETTINGCHANGE (SPI_SETHIGHCONTRAST):
    g_fakeSys.btnFace       = RGB(0xF6, 0xF4, 0xEC);
    g_fakeSys.btnText       = RGB(0x28, 0x00, 0x60);
    g_fakeSys.highlight     = RGB(0x60, 0x00, 0x80);
    g_fakeSys.highlightText = RGB(0xFF, 0xF0, 0x00);
    const int notifyBeforeB = g_notifyRepaints;
    g_lastToolbarRepaintOk = false;
    SendMessageW(host.hwnd, WM_SETTINGCHANGE, SPI_SETHIGHCONTRAST, 0);
    CHECK(g_notifyRepaints == notifyBeforeB + 1);
    CHECK(g_lastToolbarRepaintOk);

    Bitmap sbHcB = RenderControl(200, 320, [&](ID2D1RenderTarget* rt) { return sidebar.RenderTo(rt); });
    Bitmap tbHcB = RenderControl(500, 40,  [&](ID2D1RenderTarget* rt) { return toolbar.RenderTo(rt); });
    CHECK(ColorNear(PixelColor(sbHcB, 195, 5), g_fakeSys.btnFace));
    CHECK(CountPixelsNear(sbHcB, 10, 30, 190, 90, g_fakeSys.highlight) > 500);
    CHECK(CountPixelsNear(sbHcB, 10, 30, 190, 90, g_fakeSys.highlightText) > 20);
    CHECK(ColorNear(PixelColor(tbHcB, 250, 20), g_fakeSys.btnFace));
    CHECK(CountPixelsNear(tbHcB, 380, 0, 495, 40, g_fakeSys.btnText, 12) > 20);

    // 4. Turn High Contrast OFF via WM_THEMECHANGED: both controls restore to the warm Dark palette.
    g_fakeSys.active = false;
    const int notifyBeforeOff = g_notifyRepaints;
    g_lastToolbarRepaintOk = false;
    SendMessageW(host.hwnd, WM_THEMECHANGED, 0, 0);
    CHECK(g_notifyRepaints == notifyBeforeOff + 1);
    CHECK(g_lastToolbarRepaintOk);

    Bitmap sbRestored = RenderControl(200, 320, [&](ID2D1RenderTarget* rt) { return sidebar.RenderTo(rt); });
    Bitmap tbRestored = RenderControl(500, 40,  [&](ID2D1RenderTarget* rt) { return toolbar.RenderTo(rt); });
    CHECK(ColorNear(PixelColor(sbRestored, 195, 5), rui::DarkPalette.surface));
    CHECK(ColorNear(PixelColor(tbRestored, 250, 20), rui::DarkPalette.toolbar));

    g_notifyHost = nullptr;
    g_notifySidebar = nullptr;
    g_notifyToolbar = nullptr;
}
