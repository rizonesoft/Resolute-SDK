// ToolWindow host tests: declarative <20-line sample, fixed section order
// (tool sections before Activity/Settings/About), reorder resistance, live
// primary action + header overflow + Ctrl+K commands, built-in virtualized
// Activity/Settings/About pages, dynamic Sidebar 7+ items/shrink/reduced-motion,
// 600-DIP collapse/expand, hidden-page input isolation + hosted Chart UIA,
// top-level caption/placement/high-contrast/density, and 4-state captures. D01 T01 §6.

#include <catch2/catch_test_macros.hpp>

#include <resolute/animation.h>
#include <resolute/controls/chart.h>
#include <resolute/dpi.h>
#include <resolute/render.h>
#include <resolute/theme.h>
#include <resolute/toolwindow.h>
#include <resolute/typography.h>

#include "ui_host.h"

#include <d2d1.h>
#include <oleauto.h>
#include <uiautomation.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

struct TwImage {
    UINT                  w = 0;
    UINT                  h = 0;
    std::vector<uint32_t> px;  // BGRA
};

IWICImagingFactory* TwWic() {
    static ComPtr<IWICImagingFactory> factory = [] {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        ComPtr<IWICImagingFactory> f;
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
        return f;
    }();
    return factory.Get();
}

bool SaveTwPng(const std::filesystem::path& path, const TwImage& img) {
    std::filesystem::create_directories(path.parent_path());
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> enc;
    ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(TwWic()->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) ||
        FAILED(TwWic()->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) ||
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

bool LoadTwPng(const std::filesystem::path& path, TwImage& img) {
    ComPtr<IWICBitmapDecoder> dec;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> conv;
    if (FAILED(TwWic()->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                  WICDecodeMetadataCacheOnDemand, &dec)) ||
        FAILED(dec->GetFrame(0, &frame)) || FAILED(TwWic()->CreateFormatConverter(&conv)) ||
        FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone,
                                nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return false;
    }
    conv->GetSize(&img.w, &img.h);
    img.px.assign(static_cast<size_t>(img.w) * img.h, 0);
    return SUCCEEDED(conv->CopyPixels(nullptr, img.w * 4, img.w * img.h * 4,
                                      reinterpret_cast<BYTE*>(img.px.data())));
}

TwImage RenderToolWindowOffscreen(rui::ToolWindow& tw, UINT w, UINT h) {
    TwImage img{w, h, {}};
    ComPtr<IWICBitmap> bmp;
    REQUIRE(SUCCEEDED(TwWic()->CreateBitmap(w, h, GUID_WICPixelFormat32bppPBGRA,
                                            WICBitmapCacheOnLoad, &bmp)));
    auto props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
    ComPtr<ID2D1RenderTarget> rt;
    REQUIRE(SUCCEEDED(rui::RenderContext::D2D()->CreateWicBitmapRenderTarget(bmp.Get(), props, &rt)));
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    REQUIRE(tw.RenderTo(rt.Get()));
    img.px.assign(static_cast<size_t>(w) * h, 0);
    REQUIRE(SUCCEEDED(bmp->CopyPixels(nullptr, w * 4, w * h * 4, reinterpret_cast<BYTE*>(img.px.data()))));
    return img;
}

int TwDiffPixels(const TwImage& a, const TwImage& b, int tol = 8) {
    if (a.w != b.w || a.h != b.h) return -1;
    int diffs = 0;
    for (size_t i = 0; i < a.px.size(); ++i) {
        const uint32_t pa = a.px[i];
        const uint32_t pb = b.px[i];
        const int db = std::abs(static_cast<int>(pa & 0xFFu) - static_cast<int>(pb & 0xFFu));
        const int dg = std::abs(static_cast<int>((pa >> 8u) & 0xFFu) - static_cast<int>((pb >> 8u) & 0xFFu));
        const int dr = std::abs(static_cast<int>((pa >> 16u) & 0xFFu) - static_cast<int>((pb >> 16u) & 0xFFu));
        if (db > tol || dg > tol || dr > tol) ++diffs;
    }
    return diffs;
}

bool ShouldUpdateCaptures() {
    const char* env = std::getenv("RESOLUTE_UPDATE_GOLDENS");
    return env && env[0] == '1';
}

struct ScopedTwEnv {
    rui::Theme::Mode savedMode = rui::Theme::GetMode();
    bool             savedDark = rui::Theme::IsDark();

    ScopedTwEnv() {
        rui::Theme::Init();
        rui::Theme::ApplySystemAccent(std::nullopt);
    }
    ~ScopedTwEnv() {
        rui::Theme::SetSystemQueryHooks(nullptr, nullptr);
        rui::Sidebar::SetReducedMotionQueryHook(nullptr);
        rui::Theme::ApplySystemAccent(std::nullopt);
        while (rui::Theme::GetMode() != savedMode) {
            rui::Theme::Toggle();
        }
        rui::Theme::SetDark(savedDark);
    }
};

bool VerifyToolSectionsBeforeBuiltIns(const std::vector<std::wstring>& labels, int toolCount) {
    if (static_cast<int>(labels.size()) != toolCount + 3) return false;
    return labels[static_cast<size_t>(toolCount + 0)] == L"Activity" &&
           labels[static_cast<size_t>(toolCount + 1)] == L"Settings" &&
           labels[static_cast<size_t>(toolCount + 2)] == L"About";
}

bool g_twReducedMotion = false;
bool TwReducedMotionQuery() { return g_twReducedMotion; }

struct FakeTwHc {
    bool     active        = false;
    COLORREF window        = RGB(0x00, 0x00, 0x00);
    COLORREF windowText    = RGB(0xFF, 0xFF, 0xFF);
    COLORREF highlight     = RGB(0x1A, 0xEB, 0xFF);
    COLORREF highlightText = RGB(0x00, 0x00, 0x00);
    COLORREF btnText       = RGB(0xFF, 0xFF, 0x00);
    COLORREF btnFace       = RGB(0x10, 0x10, 0x10);
    COLORREF grayText      = RGB(0x90, 0x90, 0x90);
    COLORREF hotlight      = RGB(0x3F, 0xF2, 0x3F);
};

FakeTwHc g_twHc;
bool TwHcQuery() { return g_twHc.active; }
COLORREF TwSysColorQuery(int idx) {
    switch (idx) {
    case COLOR_WINDOW:        return g_twHc.window;
    case COLOR_WINDOWTEXT:    return g_twHc.windowText;
    case COLOR_HIGHLIGHT:     return g_twHc.highlight;
    case COLOR_HIGHLIGHTTEXT: return g_twHc.highlightText;
    case COLOR_BTNTEXT:       return g_twHc.btnText;
    case COLOR_BTNFACE:       return g_twHc.btnFace;
    case COLOR_GRAYTEXT:      return g_twHc.grayText;
    case COLOR_HOTLIGHT:      return g_twHc.hotlight;
    default:                  return g_twHc.window;
    }
}

} // namespace

// ── 1. Concise <20-line sample, fixed section order, negative check ──

TEST_CASE("ToolWindow builds a two-section sample with Activity, Settings, and About last", "[ui][toolwindow]") {
    ScopedTwEnv env;
    uitest::HiddenHost host(L"ResoluteTwOrderHost");
    REQUIRE(host.ready);

    // Declarative two-section sample (< 20 lines)
    rui::ToolWindowConfig cfg;
    cfg.title = L"MemBoost";
    cfg.iconName = "system";
    cfg.sections = {
        {L"memory",    L"Memory",    "system",   L"412 MB working set", {}, {}, {}, {}, {}},
        {L"processes", L"Processes", "programs", L"24 processes",       {}, {}, {}, {}, {}},
    };
    rui::ToolWindow tw;
    REQUIRE(tw.Create(cfg, GetModuleHandleW(nullptr), host.hwnd));
    tw.UpdateDpi(96);
    tw.Resize(0, 0, 860, 540);

    REQUIRE(tw.ToolSectionCount() == 2);
    REQUIRE(tw.SectionCount() == 5);
    REQUIRE(tw.ActiveSectionIndex() == 0);
    REQUIRE(tw.ActiveSectionName() == L"Memory");
    REQUIRE(tw.StatusText() == L"412 MB working set");

    std::vector<std::wstring> labels;
    for (int i = 0; i < tw.SectionCount(); ++i) {
        labels.push_back(tw.GetSidebar().ItemLabel(i));
    }
    REQUIRE(labels == std::vector<std::wstring>{L"Memory", L"Processes", L"Activity", L"Settings", L"About"});
    REQUIRE(VerifyToolSectionsBeforeBuiltIns(labels, 2));

    // Negative check: placing Activity before a tool section fails the order invariant.
    const std::vector<std::wstring> badOrder = {L"Activity", L"Memory", L"Processes", L"Settings", L"About"};
    REQUIRE_FALSE(VerifyToolSectionsBeforeBuiltIns(badOrder, 2));

    // Reordering is disabled inside ToolWindow so declared layout cannot desynchronize from active page.
    REQUIRE_FALSE(tw.GetSidebar().IsReorderEnabled());
    SendMessageW(tw.GetSidebar().Handle(), WM_RBUTTONUP, 0, MAKELPARAM(40, 60));
    REQUIRE(tw.GetSidebar().ItemLabel(0) == L"Memory");
    REQUIRE(tw.GetSidebar().ItemLabel(2) == L"Activity");
}

// ── 2. Header actions, primary accent last, Tab traversal, live state, overflow, Ctrl+K ──

TEST_CASE("ToolWindow header actions place primary last, respond to Tab/Return, overflow, and update live state",
          "[ui][toolwindow]") {
    ScopedTwEnv env;
    uitest::HiddenHost host(L"ResoluteTwActionsHost");
    REQUIRE(host.ready);

    bool trimmed = false;
    int  refreshCount = 0;
    rui::ToolWindow tw;

    rui::ToolWindowConfig cfg;
    cfg.title = L"MemBoost";
    cfg.sections = {
        {
            L"memory", L"Memory", "system", L"Working set: 412 MB (Active)",
            {
                {101, L"Trim Now", "", true,  true, L"", [&]() {
                    trimmed = true;
                    tw.SetSectionStatusText(0, L"Working set: 248 MB (Trimmed)");
                }},
                {102, L"Refresh",  "", false, true, L"", [&]() { ++refreshCount; }},
                {103, L"Locked",   "", false, false, L"Requires elevated privileges", []() {}},
            },
            {}, {}, {}, {}
        },
        {
            L"processes", L"Processes", "programs", L"24 processes monitored",
            {
                {201, L"Export CSV", "", false, true, L"", []() {}},
                {202, L"Trim Selected", "", true, true, L"", []() {}},
            },
            {}, {}, {}, {}
        },
    };
    REQUIRE(tw.Create(cfg, GetModuleHandleW(nullptr), host.hwnd));
    tw.UpdateDpi(96);
    tw.Resize(0, 0, 900, 560);

    // Primary action ("Trim Now") MUST be placed LAST (rightmost) even though declared first!
    const auto& btns = tw.LastHeaderButtons();
    REQUIRE(btns.size() == 3);
    REQUIRE(btns[0].label == L"Refresh");
    REQUIRE_FALSE(btns[0].isPrimary);
    REQUIRE(btns[1].label == L"Locked");
    REQUIRE_FALSE(btns[1].enabled);
    REQUIRE(btns[2].label == L"Trim Now");
    REQUIRE(btns[2].isPrimary);
    REQUIRE(btns[0].bounds.right < btns[1].bounds.left);
    REQUIRE(btns[1].bounds.right < btns[2].bounds.left);

    // Tab traversal from Sidebar moves real focus to ToolWindow, reaches each header button, and Return invokes it.
    SendMessageW(tw.GetSidebar().Handle(), WM_KEYDOWN, VK_TAB, 0);
    REQUIRE(tw.HasHeaderKeyboardFocus());
    REQUIRE(tw.FocusedHeaderButtonIndex() == 0);
    SendMessageW(tw.Handle(), WM_KEYDOWN, VK_RETURN, 0);
    REQUIRE(refreshCount == 1);

    SendMessageW(tw.Handle(), WM_KEYDOWN, VK_TAB, 0);
    REQUIRE(tw.FocusedHeaderButtonIndex() == 1);
    // Invoking disabled action returns false and leaves state untouched.
    REQUIRE_FALSE(tw.InvokeAction(103));

    SendMessageW(tw.Handle(), WM_KEYDOWN, VK_TAB, 0);
    REQUIRE(tw.FocusedHeaderButtonIndex() == 2);
    SendMessageW(tw.Handle(), WM_KEYDOWN, VK_RETURN, 0);
    REQUIRE(trimmed);
    REQUIRE(tw.StatusText() == L"Working set: 248 MB (Trimmed)");

    // Tab past last button exits header into content; Shift+Tab (reverse) from content re-enters header at last button!
    SendMessageW(tw.Handle(), WM_KEYDOWN, VK_TAB, 0);
    REQUIRE_FALSE(tw.HasHeaderKeyboardFocus());
    SendMessageW(tw.Handle(), WM_RESUI_TAB, 0, 1);
    REQUIRE(tw.HasHeaderKeyboardFocus());
    REQUIRE(tw.FocusedHeaderButtonIndex() == 2);
    SendMessageW(tw.Handle(), WM_RESUI_TAB, 0, 1);
    REQUIRE(tw.FocusedHeaderButtonIndex() == 1);
    SendMessageW(tw.Handle(), WM_RESUI_TAB, 0, 1);
    REQUIRE(tw.FocusedHeaderButtonIndex() == 0);
    SendMessageW(tw.Handle(), WM_RESUI_TAB, 0, 1);
    REQUIRE_FALSE(tw.HasHeaderKeyboardFocus());

    // Mouse press on neutral header area + release on an action button must NOT invoke the action.
    const auto& refreshBtn = tw.LastHeaderButtons()[0];
    const int neutralX = static_cast<int>(tw.HeaderRect().left + 10.0f);
    const int neutralY = static_cast<int>((tw.HeaderRect().top + tw.HeaderRect().bottom) * 0.5f);
    const int btnX = static_cast<int>((refreshBtn.bounds.left + refreshBtn.bounds.right) * 0.5f);
    const int btnY = static_cast<int>((refreshBtn.bounds.top + refreshBtn.bounds.bottom) * 0.5f);
    SendMessageW(tw.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(neutralX, neutralY));
    SendMessageW(tw.Handle(), WM_LBUTTONUP, 0, MAKELPARAM(btnX, btnY));
    REQUIRE(refreshCount == 1);
    // Press on button then capture loss before release must NOT invoke.
    SendMessageW(tw.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(btnX, btnY));
    SendMessageW(tw.Handle(), WM_CAPTURECHANGED, 0, 0);
    SendMessageW(tw.Handle(), WM_LBUTTONUP, 0, MAKELPARAM(btnX, btnY));
    REQUIRE(refreshCount == 1);
    // Press on button then WM_CANCELMODE must clear armed state and release capture without invoking.
    SendMessageW(tw.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(btnX, btnY));
    SendMessageW(tw.Handle(), WM_CANCELMODE, 0, 0);
    REQUIRE(GetCapture() != tw.Handle());
    SendMessageW(tw.Handle(), WM_LBUTTONUP, 0, MAKELPARAM(btnX, btnY));
    REQUIRE(refreshCount == 1);
    // Press AND release on the same enabled button invokes cleanly.
    SendMessageW(tw.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(btnX, btnY));
    SendMessageW(tw.Handle(), WM_LBUTTONUP, 0, MAKELPARAM(btnX, btnY));
    REQUIRE(refreshCount == 2);

    // Switch away to section 1 and back to section 0: header buttons, status, and live state persist.
    REQUIRE(tw.SelectSection(1));
    REQUIRE(tw.ActiveSectionName() == L"Processes");
    REQUIRE(tw.StatusText() == L"24 processes monitored");
    REQUIRE(tw.LastHeaderButtons().size() == 2);
    REQUIRE(tw.LastHeaderButtons().back().label == L"Trim Selected");
    REQUIRE(tw.LastHeaderButtons().back().isPrimary);
    REQUIRE(tw.ActiveCommands().size() == 2);

    REQUIRE(tw.SelectSection(0));
    REQUIRE(tw.StatusText() == L"Working set: 248 MB (Trimmed)");

    // Narrow header forces overflow menu while keeping primary action visible and bounded inside header.
    tw.SetSectionActions(0, {
        {111, L"Action Alpha", "", false, true, L"", []() {}},
        {112, L"Action Beta",  "", false, true, L"", []() {}},
        {113, L"Action Gamma", "", false, true, L"", []() {}},
        {114, L"Action Delta", "", false, true, L"", []() {}},
        {115, L"Very Long Primary Action Label That Must Stay Inside Header", "", true, true, L"", []() {}},
    });
    tw.Resize(0, 0, 460, 560);
    REQUIRE(tw.HasOverflowActions());
    REQUIRE(tw.LastHeaderButtons().back().label == L"Very Long Primary Action Label That Must Stay Inside Header");
    REQUIRE(tw.LastHeaderButtons().back().truncated);
    REQUIRE(tw.LastHeaderButtons().front().isOverflow);
    REQUIRE(tw.LastHeaderButtons().front().bounds.left >= tw.HeaderRect().left);
    REQUIRE(tw.LastHeaderButtons().back().bounds.right <= tw.HeaderRect().right);
    REQUIRE(tw.ActiveCommands().size() == 5);

    // UIA: ToolWindow exposes header buttons with accessible names & Invoke pattern;
    // Sidebar exposes individual item providers with accessible names even when collapsed.
    REQUIRE(tw.GetSidebar().IsCollapsed());
    ComPtr<IUIAutomation> uia;
    if (SUCCEEDED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia))) && uia) {
        ComPtr<IUIAutomationElement> sbElem;
        REQUIRE(SUCCEEDED(uia->ElementFromHandle(tw.GetSidebar().Handle(), &sbElem)));
        REQUIRE(sbElem != nullptr);
        ComPtr<IUIAutomationTreeWalker> walker;
        REQUIRE(SUCCEEDED(uia->get_ControlViewWalker(&walker)));
        ComPtr<IUIAutomationElement> child;
        REQUIRE(SUCCEEDED(walker->GetFirstChildElement(sbElem.Get(), &child)));
        std::vector<std::wstring> sbNames;
        while (child) {
            BSTR nm = nullptr;
            if (SUCCEEDED(child->get_CurrentName(&nm)) && nm) {
                sbNames.emplace_back(nm);
                SysFreeString(nm);
            }
            ComPtr<IUIAutomationElement> next;
            walker->GetNextSiblingElement(child.Get(), &next);
            child = next;
        }
        REQUIRE(sbNames.size() == 5);
        REQUIRE(sbNames[0] == L"Memory");
        REQUIRE(sbNames[4] == L"About");

        // Walk ToolWindow header button providers and verify primary button exposes full name & Invoke pattern.
        int uiaInvoked = 0;
        tw.SetSectionActions(0, {
            {120, L"Refresh", "", false, true, L"", []() {}},
            {121, L"Trim Now", "", true, true, L"", [&]() { ++uiaInvoked; }},
        });
        tw.Resize(0, 0, 900, 560);
        ComPtr<IUIAutomationElement> twElem;
        REQUIRE(SUCCEEDED(uia->ElementFromHandle(tw.Handle(), &twElem)));
        REQUIRE(twElem != nullptr);
        ComPtr<IUIAutomationCondition> btnCond;
        VARIANT vtBtn{};
        vtBtn.vt   = VT_I4;
        vtBtn.lVal = UIA_ButtonControlTypeId;
        REQUIRE(SUCCEEDED(uia->CreatePropertyCondition(UIA_ControlTypePropertyId, vtBtn, &btnCond)));
        ComPtr<IUIAutomationElementArray> btnArr;
        REQUIRE(SUCCEEDED(twElem->FindAll(TreeScope_Children, btnCond.Get(), &btnArr)));
        REQUIRE(btnArr != nullptr);
        int btnCount = 0;
        REQUIRE(SUCCEEDED(btnArr->get_Length(&btnCount)));
        REQUIRE(btnCount >= 2);
        bool invokedTrim = false;
        for (int i = 0; i < btnCount; ++i) {
            ComPtr<IUIAutomationElement> el;
            if (SUCCEEDED(btnArr->GetElement(i, &el)) && el) {
                BSTR nm = nullptr;
                if (SUCCEEDED(el->get_CurrentName(&nm)) && nm) {
                    const std::wstring name(nm);
                    SysFreeString(nm);
                    if (name == L"Trim Now") {
                        ComPtr<IUIAutomationInvokePattern> inv;
                        REQUIRE(SUCCEEDED(el->GetCurrentPatternAs(UIA_InvokePatternId, IID_PPV_ARGS(&inv))));
                        REQUIRE(inv != nullptr);
                        REQUIRE(SUCCEEDED(inv->Invoke()));
                        invokedTrim = true;
                    }
                }
            }
        }
        REQUIRE(invokedTrim);
        REQUIRE(uiaInvoked == 1);

        // Stale UIA header button fragment from section 0 must NOT invoke section 1's action!
        ComPtr<IUIAutomationElement> staleTrim;
        for (int i = 0; i < btnCount; ++i) {
            ComPtr<IUIAutomationElement> el;
            if (SUCCEEDED(btnArr->GetElement(i, &el)) && el) {
                BSTR nm = nullptr;
                if (SUCCEEDED(el->get_CurrentName(&nm)) && nm) {
                    const std::wstring name(nm);
                    SysFreeString(nm);
                    if (name == L"Trim Now") staleTrim = el;
                }
            }
        }
        REQUIRE(staleTrim != nullptr);
        REQUIRE(tw.SelectSection(1));
        ComPtr<IUIAutomationInvokePattern> staleInv;
        if (SUCCEEDED(staleTrim->GetCurrentPatternAs(UIA_InvokePatternId, IID_PPV_ARGS(&staleInv))) && staleInv) {
            REQUIRE(FAILED(staleInv->Invoke()));
        }
        REQUIRE(uiaInvoked == 1);
    }
}

// ── 3. Built-in Activity (virtualized 10k), Settings persistence, About copyable info ──

TEST_CASE("ToolWindow built-in Activity, Settings persistence, and About pages work end to end", "[ui][toolwindow]") {
    ScopedTwEnv env;
    uitest::HiddenHost host(L"ResoluteTwBuiltinsHost");
    REQUIRE(host.ready);

    std::map<std::wstring, std::wstring> store;
    auto makeCfg = [&]() {
        rui::ToolWindowConfig cfg;
        cfg.title       = L"Firemin";
        cfg.version     = L"12.0.0";
        cfg.description = L"Reduce browser memory spikes.";
        cfg.sections    = {
            {L"browser", L"Browser", "programs", L"Firefox monitored", {}, {}, {}, {}, {}},
        };
        cfg.toolOptions = {
            {L"interval", L"Trim Interval", L"500 ms", {L"250 ms", L"500 ms", L"1000 ms"}, {}},
        };
        cfg.saveSetting = [&](const std::wstring& k, const std::wstring& v) { store[k] = v; };
        cfg.loadSetting = [&](const std::wstring& k) -> std::optional<std::wstring> {
            auto it = store.find(k);
            return it != store.end() ? std::optional<std::wstring>(it->second) : std::nullopt;
        };
        return cfg;
    };

    {
        rui::ToolWindow tw;
        REQUIRE(tw.Create(makeCfg(), GetModuleHandleW(nullptr), host.hwnd));
        tw.UpdateDpi(96);
        tw.Resize(0, 0, 860, 540);

        // Activity: starts empty, then newest-first with 2 timestamped entries.
        REQUIRE(tw.SelectSectionById(L"activity"));
        REQUIRE(tw.ActivityCount() == 0);
        REQUIRE(tw.ActivityEmptyView().IsEmpty());

        tw.RecordActivity(L"12:00:01", L"Trim", L"Freed 42 MB");
        tw.RecordActivity(L"12:00:05", L"Trim", L"Freed 18 MB");
        rui::AnimationManager::Instance().Flush();
        REQUIRE(tw.ActivityCount() == 2);
        REQUIRE(tw.ActivityAt(0)->timestamp == L"12:00:05");
        REQUIRE(tw.ActivityAt(1)->timestamp == L"12:00:01");
        REQUIRE_FALSE(tw.ActivityEmptyView().IsEmpty());

        // Responsiveness: 10,000 Activity entries render via virtualized ListView cleanly.
        for (int i = 0; i < 10000; ++i) {
            tw.RecordActivity(L"12:01:00", L"Sweep", L"Row");
        }
        REQUIRE(tw.ActivityCount() == 10002);
        const auto t0 = std::chrono::steady_clock::now();
        RenderToolWindowOffscreen(tw, 860, 540);
        const double ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - t0).count();
        INFO("10k-row Activity offscreen render: " << ms << " ms");
        REQUIRE(ms < 150.0);

        // Settings: operate real child ComboBox and Edit controls and verify persistence.
        REQUIRE(tw.SelectSectionById(L"settings"));
        HWND themeCombo   = tw.SettingsThemeComboHandle();
        HWND densityCombo = tw.SettingsDensityComboHandle();
        HWND optEdit      = tw.SettingsOptionEditHandle(0);
        REQUIRE(themeCombo != nullptr);
        REQUIRE(densityCombo != nullptr);
        REQUIRE(optEdit != nullptr);
        HWND settingsPanel = GetParent(densityCombo);
        REQUIRE(settingsPanel != nullptr);
        SendMessageW(densityCombo, CB_SETCURSEL, 0, 0);  // Compact
        SendMessageW(settingsPanel, WM_COMMAND,
                     MAKEWPARAM(GetDlgCtrlID(densityCombo), CBN_SELCHANGE),
                     reinterpret_cast<LPARAM>(densityCombo));
        REQUIRE(tw.Density() == rui::ToolDensity::Compact);

        // Long (>300 UTF-16 code units) tool option value must persist in full without 255-char truncation.
        const std::wstring longVal(320, L'x');
        SetWindowTextW(optEdit, longVal.c_str());
        SendMessageW(settingsPanel, WM_COMMAND,
                     MAKEWPARAM(GetDlgCtrlID(optEdit), EN_CHANGE),
                     reinterpret_cast<LPARAM>(optEdit));
        REQUIRE(tw.ToolOptionValue(L"interval") == longVal);

        // Restore short value for reopen check, then verify long value too.
        SetWindowTextW(optEdit, L"250 ms");
        SendMessageW(settingsPanel, WM_COMMAND,
                     MAKEWPARAM(GetDlgCtrlID(optEdit), EN_CHANGE),
                     reinterpret_cast<LPARAM>(optEdit));
        REQUIRE(tw.ToolOptionValue(L"interval") == L"250 ms");

        // Short Settings panel scrolls via WM_VSCROLL when rows exceed client height.
        tw.Resize(0, 0, 860, 200);
        SendMessageW(settingsPanel, WM_VSCROLL, MAKEWPARAM(SB_LINEDOWN, 0), 0);
        REQUIRE(tw.SettingsScrollY() > 0);
        tw.Resize(0, 0, 860, 540);

        // About: read-only selectable EDIT control holds build info.
        REQUIRE(tw.SelectSectionById(L"about"));
        REQUIRE(tw.AboutEditHandle() != nullptr);
        wchar_t buf[512]{};
        GetWindowTextW(tw.AboutEditHandle(), buf, 512);
        REQUIRE(std::wstring(buf).find(L"Firemin 12.0.0") != std::wstring::npos);
    }

    // Reopen ToolWindow and verify persisted Settings were restored.
    {
        rui::ToolWindow reopened;
        REQUIRE(reopened.Create(makeCfg(), GetModuleHandleW(nullptr), host.hwnd));
        REQUIRE(reopened.Density() == rui::ToolDensity::Compact);
        REQUIRE(reopened.ToolOptionValue(L"interval") == L"250 ms");
    }
}

// ── 4. Dynamic Sidebar 7+ items, shrink clamp, and reduced-motion indicator ──

TEST_CASE("Sidebar supports 7+ dynamic items, shrinking replacement, and reduced-motion selection indicator",
          "[ui][toolwindow]") {
    ScopedTwEnv env;
    uitest::HiddenHost host(L"ResoluteTwSidebarHost", DefWindowProcW, true);
    REQUIRE(host.ready);

    rui::Sidebar sb;
    std::vector<rui::SidebarEntry> eight;
    for (int i = 0; i < 8; ++i) {
        eight.push_back({100 + i, L"Item " + std::to_wstring(i), "system"});
    }
    sb.SetItems(eight);
    sb.SetShowSelectionIndicator(true);
    sb.Create(host.hwnd, GetModuleHandleW(nullptr), 5101);
    sb.UpdateDpi(96);
    sb.Resize(0, 0, 200, 480);
    rui::AnimationManager::Instance().Flush();

    REQUIRE(sb.ItemCount() == 8);
    REQUIRE(sb.ItemLabel(7) == L"Item 7");

    // Reduced motion OFF: selection indicator animates smoothly.
    g_twReducedMotion = false;
    rui::Sidebar::SetReducedMotionQueryHook(&TwReducedMotionQuery);
    const float y0 = sb.SelectionIndicatorY();
    sb.Select(7);
    REQUIRE(sb.Selected() == 7);
    REQUIRE(sb.SelectedId() == 107);
    REQUIRE(sb.IsSelectionAnimating());
    rui::AnimationManager::Instance().Flush();
    const float y7 = sb.SelectionIndicatorY();
    REQUIRE(y7 > y0 + 100.0f);

    // Reduced motion ON: selection snaps immediately with no animation.
    g_twReducedMotion = true;
    sb.Select(2);
    REQUIRE(sb.Selected() == 2);
    REQUIRE_FALSE(sb.IsSelectionAnimating());
    REQUIRE(sb.SelectionIndicatorY() < y7 - 50.0f);

    // Shrinking item list clamps selection safely.
    sb.Select(7);
    sb.SetItems({{1, L"Alpha", "view-list"}, {2, L"Beta", "settings"}});
    REQUIRE(sb.ItemCount() == 2);
    REQUIRE(sb.Selected() == 0);
    REQUIRE(sb.ItemLabel(1) == L"Beta");
}

// ── 5. 600-DIP collapse/expand, hidden-page input isolation, hosted Chart UIA ──

TEST_CASE("ToolWindow collapses sidebar under 600 DIPs, isolates hidden pages, and hosts interactive Chart",
          "[ui][toolwindow]") {
    ScopedTwEnv env;
    uitest::HiddenHost host(L"ResoluteTwCollapseHost");
    REQUIRE(host.ready);

    rui::Chart hostedChart;
    HWND page0Btn = nullptr;

    rui::ToolWindowConfig cfg;
    cfg.title = L"MemBoost";
    cfg.sections = {
        {
            L"overview", L"Overview", "system", L"Overview status", {},
            [&](HWND parent) {
                page0Btn = CreateWindowExW(0, L"BUTTON", L"Page0", WS_CHILD | WS_VISIBLE,
                                           0, 0, 80, 30, parent, nullptr, GetModuleHandleW(nullptr), nullptr);
                return page0Btn;
            },
            {}, {}, {}
        },
        {
            L"graph", L"Memory Graph", "display", L"Live memory graph", {},
            [&](HWND parent) {
                hostedChart.Create(parent, GetModuleHandleW(nullptr), 5102);
                hostedChart.SetTitle(L"RAM");
                rui::ChartSeries s;
                s.name = L"Working Set";
                s.unit = L"MB";
                s.points = {{1781524800000LL, 40.0}, {1781524860000LL, 68.0}};
                hostedChart.AddSeries(s);
                return hostedChart.Handle();
            },
            [&](HWND, int w, int h, int dpi) {
                hostedChart.UpdateDpi(dpi);
                hostedChart.Resize(static_cast<int>(0), static_cast<int>(0), w, h);
            },
            {}, {}
        },
    };

    rui::ToolWindow tw;
    REQUIRE(tw.Create(cfg, GetModuleHandleW(nullptr), host.hwnd));
    tw.UpdateDpi(96);
    tw.Resize(0, 0, 800, 520);
    rui::AnimationManager::Instance().Flush();

    REQUIRE_FALSE(tw.GetSidebar().IsCollapsed());
    REQUIRE(tw.SelectSection(1));
    REQUIRE(tw.ActiveSectionIndex() == 1);

    // Hidden page 0 must be hidden AND disabled so it cannot receive input.
    REQUIRE(page0Btn != nullptr);
    REQUIRE((GetWindowLongW(page0Btn, GWL_STYLE) & WS_VISIBLE) == 0);
    REQUIRE_FALSE(IsWindowEnabled(page0Btn));
    REQUIRE((GetWindowLongW(hostedChart.Handle(), GWL_STYLE) & WS_VISIBLE) != 0);
    REQUIRE(IsWindowEnabled(hostedChart.Handle()));

    // Hosted Chart retains keyboard inspection and UIA access inside ToolWindow.
    SendMessageW(hostedChart.Handle(), WM_SETFOCUS, 0, 0);
    SendMessageW(hostedChart.Handle(), WM_KEYDOWN, VK_HOME, 0);
    REQUIRE(hostedChart.FocusedReadout().valid);
    REQUIRE(hostedChart.FocusedReadout().value == 40.0);
    SendMessageW(hostedChart.Handle(), WM_KEYDOWN, VK_RIGHT, 0);
    REQUIRE(hostedChart.FocusedReadout().value == 68.0);
    REQUIRE(hostedChart.UiaRootValue().find(L"Working Set") != std::wstring::npos);

    // Resize below 600 DIPs collapses sidebar while keeping section 1 selected.
    tw.Resize(0, 0, 540, 520);
    rui::AnimationManager::Instance().Flush();
    REQUIRE(tw.GetSidebar().IsCollapsed());
    REQUIRE(tw.ActiveSectionIndex() == 1);

    // Resize back above 600 DIPs expands sidebar while keeping section 1 selected.
    tw.Resize(0, 0, 820, 520);
    rui::AnimationManager::Instance().Flush();
    REQUIRE_FALSE(tw.GetSidebar().IsCollapsed());
    REQUIRE(tw.ActiveSectionIndex() == 1);

    // At 144 DPI, 600 DIPs = 900 px: 760 px collapses, 960 px expands.
    tw.UpdateDpi(144);
    tw.Resize(0, 0, 760, 600);
    rui::AnimationManager::Instance().Flush();
    REQUIRE(tw.GetSidebar().IsCollapsed());
    tw.Resize(0, 0, 960, 600);
    rui::AnimationManager::Instance().Flush();
    REQUIRE_FALSE(tw.GetSidebar().IsCollapsed());
}

// ── 6. Full-width status bar, progress, high contrast, densities, placement fallback ──

TEST_CASE("ToolWindow spans full-width status bar, handles high contrast, densities, and off-screen placement clamp",
          "[ui][toolwindow]") {
    ScopedTwEnv env;
    uitest::HiddenHost host(L"ResoluteTwChromeHost");
    REQUIRE(host.ready);

    rui::ToolWindowConfig cfg;
    cfg.title = L"NetRepair";
    cfg.sections = {
        {L"adapters", L"Adapters", "network", L"All adapters online", {}, {}, {}, {}, {}},
    };
    rui::ToolWindow tw;
    REQUIRE(tw.Create(cfg, GetModuleHandleW(nullptr), host.hwnd));
    tw.UpdateDpi(96);
    tw.Resize(0, 0, 840, 520);

    // Status bar spans full width under BOTH sidebar and content.
    REQUIRE(tw.StatusBarRect().left == 0.0f);
    REQUIRE(tw.StatusBarRect().right == 840.0f);
    REQUIRE(tw.CaptionRect().bottom == static_cast<float>(rui::ToolWindow::BASE_CAPTION_HEIGHT));

    // Densities adjust header height cleanly.
    tw.SetDensity(rui::ToolDensity::Compact);
    const float hCompact = tw.HeaderRect().bottom - tw.HeaderRect().top;
    tw.SetDensity(rui::ToolDensity::Normal);
    const float hNormal = tw.HeaderRect().bottom - tw.HeaderRect().top;
    tw.SetDensity(rui::ToolDensity::Comfortable);
    const float hComf = tw.HeaderRect().bottom - tw.HeaderRect().top;
    REQUIRE(hCompact < hNormal);
    REQUIRE(hNormal < hComf);

    // Non-blocking progress stays responsive while switching sections.
    tw.StartProgress();
    tw.SetProgress(0.5f);
    REQUIRE(tw.SelectSectionById(L"activity"));
    REQUIRE(tw.SelectSection(0));
    tw.HideProgress();

    // Live High Contrast switch repaints with system colours.
    g_twHc = FakeTwHc{};
    rui::Theme::SetSystemQueryHooks(&TwHcQuery, &TwSysColorQuery);
    g_twHc.active = false;
    rui::Theme::RefreshHighContrast();
    const auto imgNormal = RenderToolWindowOffscreen(tw, 840, 520);

    g_twHc.active = true;
    SendMessageW(tw.Handle(), WM_SYSCOLORCHANGE, 0, 0);
    const auto imgHc = RenderToolWindowOffscreen(tw, 840, 520);
    REQUIRE(TwDiffPixels(imgNormal, imgHc) > 5000);

    g_twHc.active = false;
    SendMessageW(tw.Handle(), WM_SYSCOLORCHANGE, 0, 0);

    // Placement clamp recovers cleanly from a disconnected monitor rect onto a real visible monitor.
    const RECT offscreen = {-99000, -99000, -98200, -98400};
    const RECT clamped   = rui::ToolWindow::ClampRectToVisibleMonitor(offscreen, 420, 320);
    REQUIRE(clamped.right - clamped.left >= 420);
    REQUIRE(clamped.bottom - clamped.top >= 320);
    HMONITOR visMon = MonitorFromRect(&clamped, MONITOR_DEFAULTTONULL);
    REQUIRE(visMon != nullptr);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    REQUIRE(GetMonitorInfoW(visMon, &mi) != 0);
    REQUIRE(clamped.left >= mi.rcWork.left);
    REQUIRE(clamped.top >= mi.rcWork.top);
    REQUIRE(clamped.right <= mi.rcWork.right);
    REQUIRE(clamped.bottom <= mi.rcWork.bottom);
}

// ── 7. Four captures in Light & Dark at 96 & 144 DPI ───────────

TEST_CASE("ToolWindow captures match in light and dark at 96 and 144 DPI", "[render][toolwindow]") {
    ScopedTwEnv env;
    uitest::HiddenHost host(L"ResoluteTwCaptureHost");
    REQUIRE(host.ready);

    const std::filesystem::path captureDir = std::filesystem::path(RESOLUTE_SOURCE_ROOT) / "docs" / "captures";
    const bool update = ShouldUpdateCaptures();

    struct Variant {
        bool        dark;
        int         dpi;
        const char* file;
    };
    const Variant variants[] = {
        {false, 96,  "toolwindow-light-96.png"},
        {false, 144, "toolwindow-light-144.png"},
        {true,  96,  "toolwindow-dark-96.png"},
        {true,  144, "toolwindow-dark-144.png"},
    };

    for (const auto& v : variants) {
        rui::Theme::SetDark(v.dark);
        rui::Chart sampleChart;
        sampleChart.SetTitle(L"Memory Usage");
        sampleChart.SetUnit(L"MB");
        rui::ChartTimeConfig tcfg;
        tcfg.localeName = L"en-US";
        tcfg.useUtc     = true;
        sampleChart.SetTimeConfig(tcfg);
        constexpr int64_t kT0 = 1781524800000LL;
        sampleChart.SetVisibleTimeRange(kT0, kT0 + 300000);
        sampleChart.SetValueRange(0.0, 500.0);
        sampleChart.AddSeries({
            L"Working Set", L"MB",
            {{kT0, 380.0}, {kT0 + 60000, 420.0}, {kT0 + 120000, 445.0},
             {kT0 + 180000, 412.0}, {kT0 + 240000, 396.0}, {kT0 + 300000, 412.0}},
            rui::ChartSeriesStyle::FilledArea, rui::ChartSeriesRole::Accent
        });
        sampleChart.AddSeries({
            L"Commit Size", L"MB",
            {{kT0, 430.0}, {kT0 + 60000, 448.0}, {kT0 + 120000, 462.0},
             {kT0 + 180000, 450.0}, {kT0 + 240000, 442.0}, {kT0 + 300000, 446.0}},
            rui::ChartSeriesStyle::Line, rui::ChartSeriesRole::Info
        });
        sampleChart.UpdateDpi(v.dpi);

        struct SampleRow {
            std::wstring process;
            std::wstring workingSet;
            std::wstring stateWord;
            std::string  stateIcon;
            bool         isHealthy;
        };
        std::vector<SampleRow> sampleRows = {
            {L"firefox.exe",  L"218 MB", L"Healthy", "check-circle", true},
            {L"chrome.exe",   L"146 MB", L"Trimmed", "check",        false},
            {L"explorer.exe", L"48 MB",  L"Healthy", "check-circle", true},
        };

        rui::ListView liveList;
        HWND contentHost = nullptr;
        int trimClicks = 0;
        int refreshClicks = 0;
        rui::ListItem rowScratch;
        rui::ToolWindow tw;

        rui::ToolWindowConfig cfg;
        cfg.title = L"MemBoost";
        cfg.iconName = "system";
        cfg.version = L"4.2.0";
        cfg.sections = {
            {
                L"memory", L"Memory", "system", L"3 processes monitored, 412 MB working set",
                {
                    {1, L"Refresh",  "", false, true, L"", [&]() {
                        ++refreshClicks;
                        tw.SetSectionStatusText(0, L"3 processes monitored, 412 MB working set (refreshed)");
                    }},
                    {2, L"Trim Now", "", true,  true, L"", [&]() {
                        ++trimClicks;
                        sampleRows[0].workingSet = L"132 MB";
                        sampleRows[0].stateWord  = L"Trimmed";
                        sampleRows[0].stateIcon  = "check";
                        sampleRows[0].isHealthy  = false;
                        liveList.SetItemCount(static_cast<int>(sampleRows.size()));
                        tw.SetSectionStatusText(0, L"3 processes monitored, 326 MB working set (trimmed)");
                    }},
                },
                [&](HWND parent) -> HWND {
                    contentHost = CreateWindowExW(
                        0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN,
                        0, 0, 400, 300, parent, nullptr, GetModuleHandleW(nullptr), nullptr);
                    if (contentHost) {
                        liveList.Create(contentHost, GetModuleHandleW(nullptr), 5901);
                        liveList.UpdateDpi(v.dpi);
                        liveList.AddColumn(L"Process", 260);
                        liveList.AddColumn(L"Working Set", 140);
                        liveList.AddColumn(L"State", 160);
                        liveList.SetItemCount(static_cast<int>(sampleRows.size()));
                        liveList.SetItemProvider([&](int idx) -> const rui::ListItem& {
                            rowScratch.cells.clear();
                            if (idx >= 0 && idx < static_cast<int>(sampleRows.size())) {
                                const auto& sr = sampleRows[static_cast<size_t>(idx)];
                                rowScratch.cells = {sr.process, sr.workingSet, sr.stateWord};
                                rowScratch.category = sr.stateWord;
                            }
                            return rowScratch;
                        });
                        sampleChart.Create(contentHost, GetModuleHandleW(nullptr), 5902);
                        sampleChart.UpdateDpi(v.dpi);
                    }
                    return contentHost;
                },
                [&](HWND content, int cw, int ch, int dpi) {
                    if (!content) return;
                    const int pad = rui::Dpi::Scale(16, dpi);
                    const int listH = rui::Dpi::Scale(124, dpi);
                    liveList.Resize(pad, rui::Dpi::Scale(8, dpi), (std::max)(100, cw - pad * 2), listH);
                    const int chartTop = rui::Dpi::Scale(148, dpi);
                    sampleChart.Resize(pad, chartTop, (std::max)(100, cw - pad * 2),
                                       (std::max)(80, ch - chartTop - pad));
                },
                [&](ID2D1RenderTarget* rt, const D2D1_RECT_F& bounds) {
                    const auto& c = rui::Theme::Colors();
                    const float pad = rui::Dpi::ScaleF(16.0f, v.dpi);
                    const float rowH = rui::Dpi::ScaleF(30.0f, v.dpi);
                    const float hdrH = rui::Dpi::ScaleF(28.0f, v.dpi);
                    const float left = bounds.left + pad;
                    const float right = bounds.right - pad;
                    const float tableW = (std::max)(1.0f, right - left);
                    const float col1W = tableW * 0.44f;
                    const float col2W = tableW * 0.24f;
                    const float col2X = left + col1W;
                    const float col3X = col2X + col2W + rui::Dpi::ScaleF(24.0f, v.dpi);

                    auto bodyFmt = rui::Typography::Format(rui::TypeStyle::Body, rui::FontWeight::Regular, v.dpi);
                    auto hdrFmt  = rui::Typography::Format(rui::TypeStyle::Caption, rui::FontWeight::SemiBold, v.dpi);
                    auto monoFmt = rui::Typography::MonoFormat(rui::TypeStyle::Body, rui::FontWeight::Regular, v.dpi);
                    ComPtr<ID2D1SolidColorBrush> br;
                    rt->CreateSolidColorBrush(rui::ToD2DColor(c.text), &br);
                    if (!br || !bodyFmt || !hdrFmt || !monoFmt) return;

                    // Column headers aligned with header title (16 DIP inset), right-aligned numeric header
                    const float hdrTop = bounds.top + rui::Dpi::ScaleF(8.0f, v.dpi);
                    br->SetColor(rui::ToD2DColor(c.textSecondary));
                    hdrFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                    rt->DrawText(L"Process", 7, hdrFmt.Get(),
                                 D2D1::RectF(left, hdrTop, col2X, hdrTop + hdrH), br.Get());
                    hdrFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
                    rt->DrawText(L"Working Set", 11, hdrFmt.Get(),
                                 D2D1::RectF(col2X, hdrTop, col2X + col2W, hdrTop + hdrH), br.Get());
                    hdrFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                    rt->DrawText(L"State", 5, hdrFmt.Get(),
                                 D2D1::RectF(col3X, hdrTop, right, hdrTop + hdrH), br.Get());

                    const float lineY = std::floor(hdrTop + hdrH) + 0.5f;
                    br->SetColor(rui::ToD2DColor(c.border, 0.45f));
                    rt->DrawLine(D2D1::Point2F(left, lineY), D2D1::Point2F(right, lineY), br.Get(), 1.0f);

                    // Rows: monospace process + right-aligned monospace Working Set + icon & word State
                    const float icoSz = rui::Dpi::ScaleF(14.0f, v.dpi);
                    float y = hdrTop + hdrH + rui::Dpi::ScaleF(2.0f, v.dpi);
                    for (size_t r = 0; r < sampleRows.size(); ++r) {
                        if (r % 2 == 1) {
                            br->SetColor(rui::ToD2DColor(c.surface, 0.55f));
                            rt->FillRectangle(D2D1::RectF(left, y, right, y + rowH), br.Get());
                        }
                        br->SetColor(rui::ToD2DColor(c.text));
                        monoFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                        rt->DrawText(sampleRows[r].process.c_str(), static_cast<UINT32>(sampleRows[r].process.size()),
                                     monoFmt.Get(), D2D1::RectF(left, y, col2X, y + rowH), br.Get());
                        monoFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
                        rt->DrawText(sampleRows[r].workingSet.c_str(), static_cast<UINT32>(sampleRows[r].workingSet.size()),
                                     monoFmt.Get(), D2D1::RectF(col2X, y, col2X + col2W, y + rowH), br.Get());

                        const COLORREF stCol = rui::Theme::EnsureContrast(
                            sampleRows[r].isHealthy ? c.success : c.info, c.background, 4.5f);
                        const uint32_t stRgb = (static_cast<uint32_t>(GetRValue(stCol)) << 16u) |
                                               (static_cast<uint32_t>(GetGValue(stCol)) << 8u) |
                                               static_cast<uint32_t>(GetBValue(stCol));
                        const float iy = y + (rowH - icoSz) * 0.5f;
                        rui::RenderContext::DrawSvgIcon(rt, sampleRows[r].stateIcon.c_str(),
                                                        D2D1::RectF(col3X, iy, col3X + icoSz, iy + icoSz), stRgb, 1.0f);
                        br->SetColor(rui::ToD2DColor(c.text));
                        bodyFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                        rt->DrawText(sampleRows[r].stateWord.c_str(), static_cast<UINT32>(sampleRows[r].stateWord.size()),
                                     bodyFmt.Get(),
                                     D2D1::RectF(col3X + icoSz + rui::Dpi::ScaleF(6.0f, v.dpi), y, right, y + rowH),
                                     br.Get());
                        y += rowH;
                    }

                    // Shared Chart control directly below the process table (DESIGN.md §16 "Graphs")
                    const float chartTop = y + rui::Dpi::ScaleF(16.0f, v.dpi);
                    const float chartBot = bounds.bottom - pad;
                    if (chartBot - chartTop > rui::Dpi::ScaleF(80.0f, v.dpi)) {
                        const D2D1_RECT_F chartRc = D2D1::RectF(left, chartTop, right, chartBot);
                        ComPtr<ID2D1BitmapRenderTarget> sub;
                        if (SUCCEEDED(rt->CreateCompatibleRenderTarget(
                                D2D1::SizeF(chartRc.right - chartRc.left, chartRc.bottom - chartRc.top), &sub)) && sub) {
                            sub->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
                            if (sampleChart.RenderTo(sub.Get())) {
                                ComPtr<ID2D1Bitmap> bmp;
                                if (SUCCEEDED(sub->GetBitmap(&bmp)) && bmp) {
                                    rt->DrawBitmap(bmp.Get(), chartRc);
                                }
                            }
                        }
                    }
                },
                {}
            },
            {L"processes", L"Processes", "programs", L"3 processes", {}, {}, {}, {}, {}},
        };

        REQUIRE(tw.Create(cfg, GetModuleHandleW(nullptr), host.hwnd));
        REQUIRE(contentHost != nullptr);
        REQUIRE(liveList.Handle() != nullptr);
        REQUIRE(sampleChart.Handle() != nullptr);
        tw.UpdateDpi(v.dpi);
        const UINT w = static_cast<UINT>(rui::Dpi::Scale(880, v.dpi));
        const UINT h = static_cast<UINT>(rui::Dpi::Scale(540, v.dpi));
        tw.Resize(0, 0, static_cast<int>(w), static_cast<int>(h));
        rui::AnimationManager::Instance().Flush();

        const auto actual = RenderToolWindowOffscreen(tw, w, h);
        const auto path = captureDir / v.file;
        if (update) {
            REQUIRE(SaveTwPng(path, actual));
        } else {
            TwImage expected;
            REQUIRE(LoadTwPng(path, expected));
            INFO("Capture variant: " << v.file);
            REQUIRE(TwDiffPixels(actual, expected) == 0);
        }

        // Verify Trim Now mutates the live process row and full-width status text, and changes rendered output.
        REQUIRE(tw.InvokePrimaryAction());
        REQUIRE(trimClicks == 1);
        REQUIRE(sampleRows[0].workingSet == L"132 MB");
        REQUIRE(sampleRows[0].stateWord == L"Trimmed");
        REQUIRE(tw.StatusText() == L"3 processes monitored, 326 MB working set (trimmed)");
        const auto afterTrim = RenderToolWindowOffscreen(tw, w, h);
        REQUIRE(TwDiffPixels(afterTrim, actual) > 0);
    }
}
