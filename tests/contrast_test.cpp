// WCAG 2.1 contrast floor verification for all theme token pairs and
// contrast-sensitive composited control roles. D01 T01 §2.

#include <catch2/catch_test_macros.hpp>

#include <resolute/animation.h>
#include <resolute/controls/statusbar.h>
#include <resolute/controls/toolbar.h>
#include <resolute/dpi.h>
#include <resolute/render.h>
#include <resolute/theme.h>

#include "ui_host.h"

#include <d2d1.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <functional>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

// Independent WCAG 2.1 relative luminance and contrast ratio (never hand-typed).
double SrgbToLinear(BYTE channel) {
    const double c = static_cast<double>(channel) / 255.0;
    return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}

double RelativeLuminance(COLORREF rgb) {
    return 0.2126 * SrgbToLinear(GetRValue(rgb)) +
           0.7152 * SrgbToLinear(GetGValue(rgb)) +
           0.0722 * SrgbToLinear(GetBValue(rgb));
}

double WcagContrast(COLORREF fg, COLORREF bg) {
    double l1 = RelativeLuminance(fg);
    double l2 = RelativeLuminance(bg);
    if (l1 < l2) std::swap(l1, l2);
    return (l1 + 0.05) / (l2 + 0.05);
}

struct Image {
    UINT                  w = 0;
    UINT                  h = 0;
    std::vector<uint32_t> px;
};

IWICImagingFactory* ContrastWic() {
    static HRESULT hr = E_FAIL;
    static ComPtr<IWICImagingFactory> factory = [] {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        ComPtr<IWICImagingFactory> f;
        hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
        return f;
    }();
    INFO("WIC CoCreateInstance HRESULT=" << hr);
    REQUIRE(SUCCEEDED(hr));
    REQUIRE(factory != nullptr);
    return factory.Get();
}

struct RestoreThemeState {
    rui::ColorPalette dark = rui::DarkPalette;
    rui::ColorPalette light = rui::LightPalette;
    bool isDark = rui::Theme::IsDark();
    ~RestoreThemeState() {
        rui::DarkPalette = dark;
        rui::LightPalette = light;
        rui::Theme::SetDark(isDark);
    }
};

Image RenderControlOffscreen(UINT w, UINT h, const std::function<bool(ID2D1RenderTarget*)>& paint) {
    Image img{w, h, {}};
    ComPtr<IWICBitmap> bmp;
    REQUIRE(SUCCEEDED(ContrastWic()->CreateBitmap(w, h, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bmp)));
    auto props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
    ComPtr<ID2D1RenderTarget> rt;
    REQUIRE(SUCCEEDED(rui::RenderContext::D2D()->CreateWicBitmapRenderTarget(bmp.Get(), props, &rt)));
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    REQUIRE(paint(rt.Get()));
    img.px.assign(static_cast<size_t>(w) * h, 0);
    WICRect rc{0, 0, static_cast<INT>(w), static_cast<INT>(h)};
    REQUIRE(SUCCEEDED(bmp->CopyPixels(&rc, w * 4, w * h * 4, reinterpret_cast<BYTE*>(img.px.data()))));
    return img;
}

COLORREF PixelAt(const Image& img, UINT x, UINT y) {
    REQUIRE(x < img.w);
    REQUIRE(y < img.h);
    const uint32_t bgra = img.px[static_cast<size_t>(y) * img.w + x];
    return RGB(static_cast<BYTE>((bgra >> 16) & 0xFFu),
               static_cast<BYTE>((bgra >> 8) & 0xFFu),
               static_cast<BYTE>(bgra & 0xFFu));
}

struct TokenPair {
    const char* name;
    COLORREF    fg;
    COLORREF    bg;
    double      floor;
};

void CheckPalettePairs(const char* themeName, const rui::ColorPalette& p) {
    const TokenPair pairs[] = {
        // 4.5:1 text pairs
        {"text on background",           p.text,          p.background,   4.5},
        {"text on surface",              p.text,          p.surface,      4.5},
        {"text on surfaceHover",         p.text,          p.surfaceHover, 4.5},
        {"text on toolbar",              p.text,          p.toolbar,      4.5},
        {"text on accentSubtle",         p.text,          p.accentSubtle, 4.5},
        {"text on surfaceBase",          p.text,          p.surfaceBase,  4.5},
        {"text on surfaceLow",           p.text,          p.surfaceLow,   4.5},
        {"text on surfaceMid",           p.text,          p.surfaceMid,   4.5},
        {"text on surfaceHigh",          p.text,          p.surfaceHigh,  4.5},
        {"textSecondary on background",  p.textSecondary, p.background,   4.5},
        {"textSecondary on surface",     p.textSecondary, p.surface,      4.5},
        {"textSecondary on surfaceHover",p.textSecondary, p.surfaceHover, 4.5},
        {"textSecondary on toolbar",     p.textSecondary, p.toolbar,      4.5},
        {"textSecondary on surfaceBase", p.textSecondary, p.surfaceBase,  4.5},
        {"textSecondary on surfaceLow",  p.textSecondary, p.surfaceLow,   4.5},
        {"textSecondary on surfaceMid",  p.textSecondary, p.surfaceMid,   4.5},
        {"textSecondary on surfaceHigh", p.textSecondary, p.surfaceHigh,  4.5},
        {"statusBarText on statusBar",   p.statusBarText, p.statusBar,    4.5},
        {"statusBarText on surfaceHover",p.statusBarText, p.surfaceHover, 4.5},
        // 3.0:1 border and interactive pairs
        {"border on background",         p.border,        p.background,   3.0},
        {"border on surface",            p.border,        p.surface,      3.0},
        {"border on surfaceHover",       p.border,        p.surfaceHover, 3.0},
        {"border on toolbar",            p.border,        p.toolbar,      3.0},
        {"border on statusBar",          p.border,        p.statusBar,    3.0},
        {"accent on background",         p.accent,        p.background,   3.0},
        {"accent on surface",            p.accent,        p.surface,      3.0},
    };

    for (const auto& pair : pairs) {
        const double ratio = WcagContrast(pair.fg, pair.bg);
        std::printf("[contrast] %s | %-30s | %.2f:1 (floor %.1f:1)\n",
                    themeName, pair.name, ratio, pair.floor);
        INFO("theme=" << themeName << " pair='" << pair.name
                      << "' ratio=" << ratio << ":1 floor=" << pair.floor << ":1");
        CHECK(ratio >= pair.floor);
    }
    std::fflush(stdout);
}

}  // namespace

TEST_CASE("WCAG contrast floor holds for every text and border token pair in both palettes",
          "[ui][theme][contrast]") {
    CheckPalettePairs("Dark", rui::DarkPalette);
    CheckPalettePairs("Light", rui::LightPalette);
}

TEST_CASE("StatusBar notification text meets 4.5:1 floor on tinted pill in both themes",
          "[ui][theme][contrast]") {
    RestoreThemeState restore;
    uitest::HiddenHost host(L"ResoluteContrastStatusHost");
    REQUIRE(host.ready);

    for (bool dark : {false, true}) {
        rui::Theme::SetDark(dark);
        const auto& pal = rui::Theme::Colors();
        const COLORREF notifyColors[] = {pal.accent, pal.statusBar};

        for (COLORREF notifyColor : notifyColors) {
            rui::StatusBar sb;
            sb.Create(host.hwnd, GetModuleHandleW(nullptr), 301);
            REQUIRE(sb.Handle() != nullptr);
            sb.UpdateDpi(96);
            const int w = 480;
            const int h = rui::Dpi::Scale(rui::StatusBar::BASE_HEIGHT, 96);
            sb.Resize(0, 0, w, h);
            // Populate, command-enable, and hover the right segment behind the notification toast
            // (toastX = w * 0.60 = 288) so the segment highlight is visibly active before notification.
            sb.SetRightText(L"Background segment text");
            sb.SetSegmentCommand(rui::Segment::Right, 9001);
            SendMessageW(sb.Handle(), WM_MOUSEMOVE, 0, MAKELPARAM(w - 40, h / 2));
            rui::AnimationManager::Instance().Flush();

            const Image preNotif = RenderControlOffscreen(
                static_cast<UINT>(w), static_cast<UINT>(h),
                [&](ID2D1RenderTarget* rt) { return sb.RenderTo(rt); });
            const COLORREF hoveredSegPx = PixelAt(preNotif, static_cast<UINT>(w - 8), static_cast<UINT>(h / 2));
            REQUIRE(hoveredSegPx != pal.statusBar);

            sb.ShowNotification(L"88888", notifyColor, 5000);
            rui::AnimationManager::Instance().Flush();

            const Image img = RenderControlOffscreen(
                static_cast<UINT>(w), static_cast<UINT>(h),
                [&](ID2D1RenderTarget* rt) { return sb.RenderTo(rt); });

            // Sample actual rendered pill interior inside the 8px left padding (toastX = 288 -> x = 291, y = h / 2).
            const UINT toastX = static_cast<UINT>(w * 0.60);
            const COLORREF renderedPillGround = PixelAt(img, toastX + 3, static_cast<UINT>(h / 2));

            // Scan glyph pixels inside the pill text area (x in [toastX + 8, toastX + 46]) against renderedPillGround.
            double maxTextContrast = 0.0;
            for (UINT y = 4; y < static_cast<UINT>(h - 4); ++y) {
                for (UINT x = toastX + 8; x < toastX + 46 && x < img.w; ++x) {
                    const double cr = WcagContrast(PixelAt(img, x, y), renderedPillGround);
                    if (cr > maxTextContrast) maxTextContrast = cr;
                }
            }
            const char* label = (notifyColor == pal.statusBar) ? "ground-matching" : "default-accent";
            std::printf("[contrast] %s | StatusBar notification (%s) | %.2f:1 (floor 4.5:1)\n",
                        dark ? "Dark" : "Light", label, maxTextContrast);
            INFO("theme=" << (dark ? "Dark" : "Light") << " notify=" << label
                          << " maxTextContrast=" << maxTextContrast);
            CHECK(maxTextContrast >= 4.5);

            DestroyWindow(sb.Handle());
        }
    }
    std::fflush(stdout);
}

TEST_CASE("Toolbar settled hover border and focus ring meet 3:1 floor in both themes",
          "[ui][theme][contrast]") {
    RestoreThemeState restore;
    const rui::ColorPalette savedDark = rui::DarkPalette;
    const rui::ColorPalette savedLight = rui::LightPalette;

    uitest::HiddenHost host(L"ResoluteContrastToolbarHost");
    REQUIRE(host.ready);

    for (bool dark : {false, true}) {
        const COLORREF toolbarBg = dark ? savedDark.toolbar : savedLight.toolbar;
        const std::optional<COLORREF> accents[] = {std::nullopt, std::optional<COLORREF>(toolbarBg)};

        for (const auto& accentOpt : accents) {
            rui::Theme::SetDark(dark);
            rui::Theme::ApplySystemAccent(accentOpt);

            rui::Toolbar tb;
            tb.Create(host.hwnd, GetModuleHandleW(nullptr), 302);
            REQUIRE(tb.Handle() != nullptr);
            tb.UpdateDpi(96);
            const int w = 520;
            const int h = tb.ScaledHeight();
            tb.Resize(0, 0, w, h);

            // Hover the first left button (View dropdown, x in [8, 94], y in [4, h - 4])
            // and keyboard-focus the Refresh button (next non-separator button).
            SendMessageW(tb.Handle(), WM_MOUSEMOVE, 0, MAKELPARAM(40, h / 2));
            SendMessageW(tb.Handle(), WM_SETFOCUS, 0, 0);
            SendMessageW(tb.Handle(), WM_KEYDOWN, VK_RIGHT, 0);
            rui::AnimationManager::Instance().Flush();

            const Image img = RenderControlOffscreen(
                static_cast<UINT>(w), static_cast<UINT>(h),
                [&](ID2D1RenderTarget* rt) { return tb.RenderTo(rt); });

            // Sample actual rendered hover fill inside button 0 (away from icon/text) and toolbar exterior.
            const COLORREF renderedHoverFill = PixelAt(img, 50, 7);
            const COLORREF renderedToolbarBg = PixelAt(img, 260, static_cast<UINT>(h / 2));

            // Measure hover border along top edge of button 0 against BOTH exterior toolbarBg and interior hover fill.
            double maxHoverBorderVsToolbar = 0.0;
            double maxHoverBorderVsFill = 0.0;
            for (UINT y = 2; y <= 6 && y < img.h; ++y) {
                for (UINT x = 20; x <= 80 && x < img.w; ++x) {
                    const COLORREF px = PixelAt(img, x, y);
                    const double crOut = WcagContrast(px, renderedToolbarBg);
                    const double crIn = WcagContrast(px, renderedHoverFill);
                    if (crOut > maxHoverBorderVsToolbar) maxHoverBorderVsToolbar = crOut;
                    if (crIn > maxHoverBorderVsFill) maxHoverBorderVsFill = crIn;
                }
            }

            // Measure keyboard focus ring along top edge of Refresh button (x in [115, 145], y in [2, 8]).
            double maxFocusRingCr = 0.0;
            for (UINT y = 2; y <= 8 && y < img.h; ++y) {
                for (UINT x = 115; x <= 145 && x < img.w; ++x) {
                    const double cr = WcagContrast(PixelAt(img, x, y), renderedToolbarBg);
                    if (cr > maxFocusRingCr) maxFocusRingCr = cr;
                }
            }

            const char* accentLabel = accentOpt.has_value() ? "near-ground-accent" : "amber-fallback";
            std::printf("[contrast] %s | Toolbar hover border (%s) | out=%.2f:1 in=%.2f:1 (floor 3.0:1)\n",
                        dark ? "Dark" : "Light", accentLabel, maxHoverBorderVsToolbar, maxHoverBorderVsFill);
            std::printf("[contrast] %s | Toolbar focus ring   (%s) | %.2f:1 (floor 3.0:1)\n",
                        dark ? "Dark" : "Light", accentLabel, maxFocusRingCr);
            INFO("theme=" << (dark ? "Dark" : "Light") << " accent=" << accentLabel
                          << " hoverOut=" << maxHoverBorderVsToolbar
                          << " hoverIn=" << maxHoverBorderVsFill
                          << " focusRing=" << maxFocusRingCr);
            CHECK(maxHoverBorderVsToolbar >= 3.0);
            CHECK(maxHoverBorderVsFill >= 3.0);
            CHECK(maxFocusRingCr >= 3.0);

            DestroyWindow(tb.Handle());
        }
    }
    std::fflush(stdout);
}
