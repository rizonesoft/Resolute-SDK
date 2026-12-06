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
    static ComPtr<IWICImagingFactory> factory = [] {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        ComPtr<IWICImagingFactory> f;
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
        return f;
    }();
    return factory.Get();
}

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
    const bool savedIsDark = rui::Theme::IsDark();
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
            sb.ShowNotification(L"88888", notifyColor, 5000);
            rui::AnimationManager::Instance().Flush();

            const Image img = RenderControlOffscreen(
                static_cast<UINT>(w), static_cast<UINT>(h),
                [&](ID2D1RenderTarget* rt) { return sb.RenderTo(rt); });

            const COLORREF pillGround = rui::Theme::BlendOver(notifyColor, pal.statusBar, 0.15f);
            double maxTextContrast = 0.0;
            // Notification pill sits in the right half of the status bar.
            for (UINT y = 4; y < static_cast<UINT>(h - 4); ++y) {
                for (UINT x = 180; x < static_cast<UINT>(w - 4); ++x) {
                    const double cr = WcagContrast(PixelAt(img, x, y), pillGround);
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
    rui::Theme::SetDark(savedIsDark);
}

TEST_CASE("Toolbar settled hover border and focus ring meet 3:1 floor in both themes",
          "[ui][theme][contrast]") {
    const rui::ColorPalette savedDark = rui::DarkPalette;
    const rui::ColorPalette savedLight = rui::LightPalette;
    const bool savedIsDark = rui::Theme::IsDark();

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

            // Measure hover border along top edge of button 0 (x in [20, 80], y in [2, 8]).
            double maxHoverBorderCr = 0.0;
            for (UINT y = 2; y <= 8 && y < img.h; ++y) {
                for (UINT x = 20; x <= 80 && x < img.w; ++x) {
                    const double cr = WcagContrast(PixelAt(img, x, y), toolbarBg);
                    if (cr > maxHoverBorderCr) maxHoverBorderCr = cr;
                }
            }

            // Measure keyboard focus ring along top edge of Refresh button (x in [115, 145], y in [2, 8]).
            double maxFocusRingCr = 0.0;
            for (UINT y = 2; y <= 8 && y < img.h; ++y) {
                for (UINT x = 115; x <= 145 && x < img.w; ++x) {
                    const double cr = WcagContrast(PixelAt(img, x, y), toolbarBg);
                    if (cr > maxFocusRingCr) maxFocusRingCr = cr;
                }
            }

            const char* accentLabel = accentOpt.has_value() ? "near-ground-accent" : "amber-fallback";
            std::printf("[contrast] %s | Toolbar hover border (%s) | %.2f:1 (floor 3.0:1)\n",
                        dark ? "Dark" : "Light", accentLabel, maxHoverBorderCr);
            std::printf("[contrast] %s | Toolbar focus ring   (%s) | %.2f:1 (floor 3.0:1)\n",
                        dark ? "Dark" : "Light", accentLabel, maxFocusRingCr);
            INFO("theme=" << (dark ? "Dark" : "Light") << " accent=" << accentLabel
                          << " hoverBorder=" << maxHoverBorderCr << " focusRing=" << maxFocusRingCr);
            CHECK(maxHoverBorderCr >= 3.0);
            CHECK(maxFocusRingCr >= 3.0);

            DestroyWindow(tb.Handle());
        }
    }
    std::fflush(stdout);

    rui::DarkPalette = savedDark;
    rui::LightPalette = savedLight;
    rui::Theme::SetDark(savedIsDark);
}
