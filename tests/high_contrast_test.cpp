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
    bool savedDark = rui::Theme::IsDark();
    ScopedHighContrastHooks() {
        g_fakeSys = FakeSysColors{};
        rui::Theme::SetSystemQueryHooks(&FakeHighContrastQuery, &FakeSysColorQuery);
    }
    ~ScopedHighContrastHooks() {
        rui::Theme::SetRepaintCallback(nullptr);
        rui::Theme::SetSystemQueryHooks(nullptr, nullptr);
        rui::Theme::ApplySystemAccent(std::nullopt);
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

    // Selected foreground pairs COLOR_HIGHLIGHTTEXT on COLOR_HIGHLIGHT.
    CHECK(rui::Theme::SelectedTextColor() == g_fakeSys.highlightText);

    // Asymmetric RGB byte-order check on all four 0xRRGGBB icon helpers.
    CHECK(rui::Theme::IconColor()          == ExpectedRgb24(g_fakeSys.windowText));
    CHECK(rui::Theme::SecondaryIconColor() == ExpectedRgb24(g_fakeSys.grayText));
    CHECK(rui::Theme::AccentIconColor()    == ExpectedRgb24(g_fakeSys.highlight));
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

    // Start in normal Dark mode and begin a 300 ms crossfade.
    rui::Theme::SetDark(true);
    while (rui::Theme::GetMode() != rui::Theme::Mode::Dark) {
        rui::Theme::Toggle();
    }
    rui::Theme::AnimateToggle(300.0f);
    REQUIRE(rui::Theme::GetMode() == rui::Theme::Mode::Light);
    REQUIRE(rui::Theme::IsTransitioning());

    // Entering high contrast mid-crossfade cancels the transition immediately.
    g_fakeSys.active = true;
    rui::Theme::RefreshHighContrast();
    CHECK_FALSE(rui::Theme::IsTransitioning());
    CHECK(rui::Theme::Colors().background == g_fakeSys.window);
    CHECK(rui::Theme::Colors().text == g_fakeSys.windowText);

    // Invoking AnimateToggle under high contrast advances mode once without blending.
    int repaintsBefore = g_repaintCount;
    rui::Theme::AnimateToggle(300.0f);
    CHECK(rui::Theme::GetMode() == rui::Theme::Mode::System);
    CHECK_FALSE(rui::Theme::IsTransitioning());
    CHECK(g_repaintCount > repaintsBefore);
    CHECK(rui::Theme::Colors().background == g_fakeSys.window);

    // Another toggle moves System -> Dark, still without blending.
    rui::Theme::AnimateToggle(300.0f);
    CHECK(rui::Theme::GetMode() == rui::Theme::Mode::Dark);
    CHECK_FALSE(rui::Theme::IsTransitioning());

    // Exiting high contrast leaves no stale crossfade and restores Dark warm ramp.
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

TEST_CASE("Painted Sidebar and Toolbar repaint live across high-contrast on, switch, and off including cached icons",
          "[ui][theme][highcontrast]") {
    ScopedHighContrastHooks guard;
    REQUIRE(rui::RenderContext::Init());

    uitest::HiddenHost host(L"ResoluteHighContrastTestHost", DefWindowProcW, false, 800, 500);
    REQUIRE(host.hwnd != nullptr);

    rui::Sidebar sidebar;
    sidebar.Create(host.hwnd, GetModuleHandleW(nullptr), 2001);
    sidebar.Resize(0, 0, 200, 320);
    REQUIRE(sidebar.Selected() == 0);

    rui::Toolbar toolbar;
    toolbar.Create(host.hwnd, GetModuleHandleW(nullptr), 2002);
    toolbar.Resize(0, 0, 500, 40);

    // Settle initial Sidebar enter animation so items render at full opacity.
    rui::AnimationManager::Instance().Flush();

    // 1. Initial normal Dark render populates icon caches.
    g_fakeSys.active = false;
    rui::Theme::SetDark(true);
    rui::Theme::ApplySystemAccent(std::nullopt);
    rui::Theme::RefreshHighContrast();
    Bitmap sbNormal = RenderControl(200, 320, [&](ID2D1RenderTarget* rt) { return sidebar.RenderTo(rt); });
    Bitmap tbNormal = RenderControl(500, 40,  [&](ID2D1RenderTarget* rt) { return toolbar.RenderTo(rt); });
    CHECK(ColorNear(PixelColor(sbNormal, 195, 5), rui::DarkPalette.surface));
    CHECK(ColorNear(PixelColor(tbNormal, 250, 20), rui::DarkPalette.toolbar));

    // 2. High Contrast Theme A ON: selected Sidebar row uses HIGHLIGHT fill + HIGHLIGHTTEXT foreground,
    //    Toolbar repaints background and cached icons in Theme A colours.
    g_fakeSys.active        = true;
    g_fakeSys.window        = RGB(0x00, 0x00, 0x00);
    g_fakeSys.btnFace       = RGB(0x10, 0x10, 0x20);
    g_fakeSys.windowText    = RGB(0xFF, 0xFF, 0x00);
    g_fakeSys.highlight     = RGB(0x00, 0x80, 0xFF);
    g_fakeSys.highlightText = RGB(0xFF, 0xFF, 0xFF);
    g_fakeSys.btnText       = RGB(0x00, 0xFF, 0x80);
    rui::Theme::RefreshHighContrast();

    Bitmap sbHcA = RenderControl(200, 320, [&](ID2D1RenderTarget* rt) { return sidebar.RenderTo(rt); });
    Bitmap tbHcA = RenderControl(500, 40,  [&](ID2D1RenderTarget* rt) { return toolbar.RenderTo(rt); });
    CHECK(ColorNear(PixelColor(sbHcA, 195, 5), g_fakeSys.btnFace));
    CHECK(CountPixelsNear(sbHcA, 10, 30, 190, 90, g_fakeSys.highlight) > 500);
    CHECK(CountPixelsNear(sbHcA, 10, 30, 190, 90, g_fakeSys.highlightText) > 20);
    CHECK(ColorNear(PixelColor(tbHcA, 250, 20), g_fakeSys.btnFace));
    CHECK(CountPixelsNear(tbHcA, 0, 0, 500, 40, g_fakeSys.windowText) > 20);

    // 3. Switch directly from High Contrast Theme A -> Theme B while HC stays ON:
    //    cached icons and backgrounds must update immediately without click or resize.
    g_fakeSys.btnFace       = RGB(0xF8, 0xF8, 0xF0);
    g_fakeSys.windowText    = RGB(0x20, 0x00, 0x40);
    g_fakeSys.highlight     = RGB(0x60, 0x00, 0x80);
    g_fakeSys.highlightText = RGB(0xFF, 0xF0, 0x00);
    rui::Theme::RefreshHighContrast();

    Bitmap sbHcB = RenderControl(200, 320, [&](ID2D1RenderTarget* rt) { return sidebar.RenderTo(rt); });
    Bitmap tbHcB = RenderControl(500, 40,  [&](ID2D1RenderTarget* rt) { return toolbar.RenderTo(rt); });
    CHECK(ColorNear(PixelColor(sbHcB, 195, 5), g_fakeSys.btnFace));
    CHECK(CountPixelsNear(sbHcB, 10, 30, 190, 90, g_fakeSys.highlight) > 500);
    CHECK(CountPixelsNear(sbHcB, 10, 30, 190, 90, g_fakeSys.highlightText) > 20);
    CHECK(ColorNear(PixelColor(tbHcB, 250, 20), g_fakeSys.btnFace));
    CHECK(CountPixelsNear(tbHcB, 0, 0, 500, 40, g_fakeSys.windowText) > 20);

    // 4. Turn High Contrast OFF: both controls return to the warm Dark palette.
    g_fakeSys.active = false;
    rui::Theme::RefreshHighContrast();

    Bitmap sbRestored = RenderControl(200, 320, [&](ID2D1RenderTarget* rt) { return sidebar.RenderTo(rt); });
    Bitmap tbRestored = RenderControl(500, 40,  [&](ID2D1RenderTarget* rt) { return toolbar.RenderTo(rt); });
    CHECK(ColorNear(PixelColor(sbRestored, 195, 5), rui::DarkPalette.surface));
    CHECK(ColorNear(PixelColor(tbRestored, 250, 20), rui::DarkPalette.toolbar));
}
