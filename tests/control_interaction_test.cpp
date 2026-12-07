// Control interaction, accessibility, reduced-motion, and rendering regressions
// for D01 T01 §8 (2026-11-25 audit findings #4, #14, #15, #16, #17, #19, #23, #24, #25).

#include <catch2/catch_test_macros.hpp>

#include <resolute/animation.h>
#include <resolute/controls/listview.h>
#include <resolute/controls/sidebar.h>
#include <resolute/controls/toolbar.h>
#include <resolute/dpi.h>
#include <resolute/render.h>
#include <resolute/theme.h>

#include "ui_host.h"

#include <d2d1.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

struct Img {
    UINT                  w = 0;
    UINT                  h = 0;
    std::vector<uint32_t> px;  // BGRA top-down
};

IWICImagingFactory* InteractionWic() {
    static ComPtr<IWICImagingFactory> factory = [] {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        ComPtr<IWICImagingFactory> f;
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
        return f;
    }();
    return factory.Get();
}

template <typename ControlT>
Img RenderControlToImg(ControlT& ctrl, UINT w, UINT h) {
    Img out{w, h, {}};
    ComPtr<IWICBitmap> bmp;
    REQUIRE(SUCCEEDED(InteractionWic()->CreateBitmap(w, h, GUID_WICPixelFormat32bppPBGRA,
                                                     WICBitmapCacheOnLoad, &bmp)));
    auto props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
    ComPtr<ID2D1RenderTarget> rt;
    REQUIRE(SUCCEEDED(rui::RenderContext::D2D()->CreateWicBitmapRenderTarget(bmp.Get(), props, &rt)));
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    REQUIRE(ctrl.RenderTo(rt.Get()));
    out.px.assign(static_cast<size_t>(w) * h, 0);
    REQUIRE(SUCCEEDED(bmp->CopyPixels(nullptr, w * 4, w * h * 4, reinterpret_cast<BYTE*>(out.px.data()))));
    return out;
}

bool LoadPngExact(const std::filesystem::path& path, Img& out) {
    ComPtr<IWICBitmapDecoder> dec;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> conv;
    if (FAILED(InteractionWic()->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                           WICDecodeMetadataCacheOnDemand, &dec)) ||
        FAILED(dec->GetFrame(0, &frame)) || FAILED(InteractionWic()->CreateFormatConverter(&conv)) ||
        FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone,
                                nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return false;
    }
    conv->GetSize(&out.w, &out.h);
    out.px.assign(static_cast<size_t>(out.w) * out.h, 0);
    return SUCCEEDED(conv->CopyPixels(nullptr, out.w * 4, out.w * out.h * 4,
                                      reinterpret_cast<BYTE*>(out.px.data())));
}

int ExactDiffPixels(const Img& a, const Img& b) {
    if (a.w != b.w || a.h != b.h) return -1;
    int diffs = 0;
    for (size_t i = 0; i < a.px.size(); ++i) {
        if (a.px[i] != b.px[i]) ++diffs;
    }
    return diffs;
}

bool PixelMatchesColor(uint32_t bgra, COLORREF expected, int tol = 12) {
    const int b = static_cast<int>(bgra & 0xFFu);
    const int g = static_cast<int>((bgra >> 8u) & 0xFFu);
    const int r = static_cast<int>((bgra >> 16u) & 0xFFu);
    return std::abs(r - static_cast<int>(GetRValue(expected))) <= tol &&
           std::abs(g - static_cast<int>(GetGValue(expected))) <= tol &&
           std::abs(b - static_cast<int>(GetBValue(expected))) <= tol;
}

struct ScopedInteractionEnv {
    bool savedDark = rui::Theme::IsDark();
    ScopedInteractionEnv() {
        rui::Theme::Init();
        rui::Theme::ApplySystemAccent(std::nullopt);
        rui::AnimationManager::SetReducedMotionQueryHook(nullptr);
        rui::Sidebar::SetReducedMotionQueryHook(nullptr);
        rui::Toolbar::SetModalChoiceHookForTest(nullptr);
        rui::ListView::SetIconConvertTestHooks(nullptr);
    }
    ~ScopedInteractionEnv() {
        rui::AnimationManager::SetReducedMotionQueryHook(nullptr);
        rui::Sidebar::SetReducedMotionQueryHook(nullptr);
        rui::Toolbar::SetModalChoiceHookForTest(nullptr);
        rui::ListView::SetIconConvertTestHooks(nullptr);
        rui::AnimationManager::Instance().CancelAll();
        rui::Theme::SetDark(savedDark);
    }
};

// Creates a 16x16 monochrome HICON (hbmColor == nullptr, 16x32 hbmMask):
//   left half (x 0..7):  AND=1, XOR=0 -> transparent
//   top-right (x 8..15, y 0..7): AND=0, XOR=0 -> opaque black
//   bot-right (x 8..15, y 8..15): AND=0, XOR=1 -> opaque white
HICON CreateTestMonoIcon() {
    uint8_t maskBits[32 * 2] = {};  // 16px wide = 2 bytes per row, 32 rows (16 AND + 16 XOR)
    for (int y = 0; y < 16; ++y) {
        // AND mask: left 8 bits = 1 (0xFF), right 8 bits = 0 (0x00)
        maskBits[y * 2 + 0] = 0xFF;
        maskBits[y * 2 + 1] = 0x00;
        // XOR mask: left 8 bits = 0, right 8 bits = 0 for top half, 1 for bottom half
        maskBits[(16 + y) * 2 + 0] = 0x00;
        maskBits[(16 + y) * 2 + 1] = (y >= 8) ? 0xFF : 0x00;
    }
    HBITMAP hMask = CreateBitmap(16, 32, 1, 1, maskBits);
    ICONINFO ii{};
    ii.fIcon    = TRUE;
    ii.hbmMask  = hMask;
    ii.hbmColor = nullptr;
    HICON hIcon = CreateIconIndirect(&ii);
    DeleteObject(hMask);
    return hIcon;
}

// Creates a 16x16 legacy 32bpp color HICON with ALL alpha bytes = 0 and a 16x16 AND mask
// (left half transparent, right half opaque bright green RGB(0, 220, 40)).
HICON CreateTestLegacyMaskedColorIcon() {
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth       = 16;
    bmi.bmiHeader.biHeight      = -16;
    bmi.bmiHeader.biPlanes      = 1;
    bmi.bmiHeader.biBitCount    = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HDC hdc = GetDC(nullptr);
    HBITMAP hColor = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, hdc);
    auto* px = static_cast<uint32_t*>(bits);
    for (int i = 0; i < 16 * 16; ++i) {
        // BGRA with A=0 (legacy non-alpha): B=40, G=220, R=0, A=0
        px[i] = 0x0000DC28u;
    }
    uint8_t maskBits[16 * 2] = {};
    for (int y = 0; y < 16; ++y) {
        maskBits[y * 2 + 0] = 0xFF;  // left half transparent
        maskBits[y * 2 + 1] = 0x00;  // right half opaque
    }
    HBITMAP hMask = CreateBitmap(16, 16, 1, 1, maskBits);
    ICONINFO ii{};
    ii.fIcon    = TRUE;
    ii.hbmMask  = hMask;
    ii.hbmColor = hColor;
    HICON hIcon = CreateIconIndirect(&ii);
    DeleteObject(hColor);
    DeleteObject(hMask);
    return hIcon;
}

// Creates a 16x16 modern ARGB HICON with partial alpha (a=128, red=255, green=0, blue=0).
HICON CreateTestModernPartialAlphaIcon() {
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth       = 16;
    bmi.bmiHeader.biHeight      = -16;
    bmi.bmiHeader.biPlanes      = 1;
    bmi.bmiHeader.biBitCount    = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HDC hdc = GetDC(nullptr);
    HBITMAP hColor = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, hdc);
    auto* px = static_cast<uint32_t*>(bits);
    for (int i = 0; i < 16 * 16; ++i) {
        // BGRA: B=0, G=0, R=255, A=128
        px[i] = 0x80FF0000u;
    }
    uint8_t maskBits[16 * 2] = {};
    HBITMAP hMask = CreateBitmap(16, 16, 1, 1, maskBits);
    ICONINFO ii{};
    ii.fIcon    = TRUE;
    ii.hbmMask  = hMask;
    ii.hbmColor = hColor;
    HICON hIcon = CreateIconIndirect(&ii);
    DeleteObject(hColor);
    DeleteObject(hMask);
    return hIcon;
}

}  // namespace

// ── 1. Audit #4: ListView inline-edit commit value delivery ────

TEST_CASE("Audit #4: ListView inline edit delivers committed coordinates and text via callback and WM_COMMAND",
          "[ui][interaction]") {
    ScopedInteractionEnv env;
    struct HostState {
        std::vector<std::string> order;
        int cmdCount = 0;
        std::unique_ptr<rui::ListView>* lvPtr = nullptr;
        bool destroyOnCmd = false;
        bool recreateOnCmd = false;
        HWND hostHwnd = nullptr;
    } state;

    static HostState* g_editState = nullptr;
    g_editState = &state;
    auto proc = [](HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) -> LRESULT {
        if (msg == WM_COMMAND && LOWORD(wp) == rui::IDC_LISTVIEW_EDITED && g_editState) {
            g_editState->order.push_back("wm_command");
            ++g_editState->cmdCount;
            if (g_editState->destroyOnCmd && g_editState->lvPtr) {
                g_editState->lvPtr->reset();
            } else if (g_editState->recreateOnCmd && g_editState->lvPtr && *g_editState->lvPtr) {
                (*g_editState->lvPtr)->Create(g_editState->hostHwnd, GetModuleHandleW(nullptr), 6001);
            }
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    };

    uitest::HiddenHost host(L"ResoluteEditDeliveryHost", proc);
    REQUIRE(host.ready);
    state.hostHwnd = host.hwnd;

    std::vector<rui::ListItem> rows(3);
    rows[0].cells = {L"Row0Col0", L"Row0Col1"};
    rows[1].cells = {L"Row1Col0", L"OldValue"};
    rows[2].cells = {L"Row2Col0", L"Row2Col1"};

    auto lv = std::make_unique<rui::ListView>();
    state.lvPtr = &lv;
    lv->Create(host.hwnd, GetModuleHandleW(nullptr), 6001);
    lv->UpdateDpi(96);
    lv->Resize(0, 0, 400, 200);
    lv->AddColumn(L"Name", 180);
    lv->AddColumn(L"Value", 180);
    lv->SetItemProvider([&](int idx) -> const rui::ListItem& { return rows[static_cast<size_t>(idx)]; });
    lv->SetItemCount(static_cast<int>(rows.size()));

    int cbItem = -1, cbCol = -1;
    std::wstring cbText;
    lv->SetEditCommitCallback([&](int item, int col, const std::wstring& txt) {
        state.order.push_back("callback");
        cbItem = item;
        cbCol  = col;
        cbText = txt;
        rows[static_cast<size_t>(item)].cells[static_cast<size_t>(col)] = txt;
    });

    // Nonzero row (1) and column (1), type change, commit with Enter.
    lv->BeginEdit(1, 1);
    REQUIRE(lv->IsEditing());
    SendMessageW(lv->Handle(), WM_CHAR, L'!', 0);
    SendMessageW(lv->Handle(), WM_KEYDOWN, VK_RETURN, 0);
    REQUIRE_FALSE(lv->IsEditing());
    REQUIRE(cbItem == 1);
    REQUIRE(cbCol == 1);
    REQUIRE(cbText == L"OldValue!");
    REQUIRE(lv->LastEditedItem() == 1);
    REQUIRE(lv->LastEditedColumn() == 1);
    REQUIRE(lv->LastEditedText() == L"OldValue!");
    REQUIRE(state.order == std::vector<std::string>{"callback", "wm_command"});
    REQUIRE(rows[1].cells[1] == L"OldValue!");

    // Escape cancel preserves previous committed snapshot and fires neither callback nor command.
    state.order.clear();
    lv->BeginEdit(2, 0);
    SendMessageW(lv->Handle(), WM_CHAR, L'X', 0);
    SendMessageW(lv->Handle(), WM_KEYDOWN, VK_ESCAPE, 0);
    REQUIRE_FALSE(lv->IsEditing());
    REQUIRE(state.order.empty());
    REQUIRE(lv->LastEditedItem() == 1);
    REQUIRE(lv->LastEditedColumn() == 1);
    REQUIRE(lv->LastEditedText() == L"OldValue!");

    // Empty text commit via Backspace + Enter.
    lv->BeginEdit(0, 1);
    for (int i = 0; i < 16; ++i) SendMessageW(lv->Handle(), WM_KEYDOWN, VK_BACK, 0);
    SendMessageW(lv->Handle(), WM_KEYDOWN, VK_RETURN, 0);
    REQUIRE(lv->LastEditedItem() == 0);
    REQUIRE(lv->LastEditedColumn() == 1);
    REQUIRE(lv->LastEditedText().empty());

    // Click-away commit on another row.
    state.order.clear();
    lv->BeginEdit(2, 1);
    SendMessageW(lv->Handle(), WM_CHAR, L'Z', 0);
    // Click row 0 (y = header 32 + 10 = 42).
    SendMessageW(lv->Handle(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(40, 42));
    REQUIRE_FALSE(lv->IsEditing());
    REQUIRE(lv->LastEditedItem() == 2);
    REQUIRE(lv->LastEditedColumn() == 1);
    REQUIRE(lv->LastEditedText() == L"Row2Col1Z");
    REQUIRE(state.order == std::vector<std::string>{"callback", "wm_command"});

    // Row removal cancels active edit without overwriting previous commit.
    state.order.clear();
    lv->BeginEdit(1, 0);
    SendMessageW(lv->Handle(), WM_CHAR, L'Q', 0);
    lv->SetItemCount(0);
    REQUIRE_FALSE(lv->IsEditing());
    REQUIRE(state.order.empty());
    REQUIRE(lv->LastEditedText() == L"Row2Col1Z");

    // Re-entrant destroy inside EditCommitCallback aborts WM_COMMAND cleanly.
    lv->SetItemCount(static_cast<int>(rows.size()));
    state.order.clear();
    state.cmdCount = 0;
    lv->SetEditCommitCallback([&](int, int, const std::wstring&) {
        state.order.push_back("destroy_cb");
        lv.reset();
    });
    lv->BeginEdit(0, 0);
    SendMessageW(lv->Handle(), WM_KEYDOWN, VK_RETURN, 0);
    REQUIRE(lv == nullptr);
    REQUIRE(state.cmdCount == 0);
    REQUIRE(state.order == std::vector<std::string>{"destroy_cb"});

    // Re-entrant recreate inside WM_COMMAND completes cleanly.
    lv = std::make_unique<rui::ListView>();
    lv->Create(host.hwnd, GetModuleHandleW(nullptr), 6001);
    lv->AddColumn(L"Name", 180);
    lv->SetItemProvider([&](int idx) -> const rui::ListItem& { return rows[static_cast<size_t>(idx)]; });
    lv->SetItemCount(static_cast<int>(rows.size()));
    state.recreateOnCmd = true;
    lv->BeginEdit(0, 0);
    SendMessageW(lv->Handle(), WM_KEYDOWN, VK_RETURN, 0);
    REQUIRE(lv->Handle() != nullptr);
    g_editState = nullptr;
}

// ── 2. Audit #14: Monochrome, legacy mask, and modern alpha icons ─

TEST_CASE("Audit #14: ListView icon conversion preserves monochrome, legacy mask, and modern alpha pixels",
          "[ui][interaction][render]") {
    ScopedInteractionEnv env;
    rui::Theme::SetDark(true);
    const COLORREF bg = rui::Theme::Colors().background;

    uitest::HiddenHost host(L"ResoluteIconConvertHost");
    REQUIRE(host.ready);

    HICON monoIcon   = CreateTestMonoIcon();
    HICON legacyIcon = CreateTestLegacyMaskedColorIcon();
    HICON modernIcon = CreateTestModernPartialAlphaIcon();
    REQUIRE(monoIcon != nullptr);
    REQUIRE(legacyIcon != nullptr);
    REQUIRE(modernIcon != nullptr);
    struct IconCleanup {
        HICON a, b, c;
        ~IconCleanup() {
            if (a) DestroyIcon(a);
            if (b) DestroyIcon(b);
            if (c) DestroyIcon(c);
        }
    } cleanup{monoIcon, legacyIcon, modernIcon};

    // Render each icon in SmallIcons mode (16x16 icon at x=padX=8, y=(cellH-16)/2) and verify pixel read-back.
    auto renderSingleIcon = [&](HICON icon) -> Img {
        rui::ListView lv;
        lv.Create(host.hwnd, GetModuleHandleW(nullptr), 6002);
        lv.UpdateDpi(96);
        lv.Resize(0, 0, 240, 120);
        lv.SetViewMode(rui::ViewMode::SmallIcons);
        rui::ListItem item;
        item.cells = {L""};
        item.icon  = icon;
        lv.SetItemProvider([&](int) -> const rui::ListItem& { return item; });
        lv.SetItemCount(1);
        return RenderControlToImg(lv, 240, 120);
    };

    // SmallIcons: cellRc = (0, 0, cellW, 80), iconRc = (8, 32, 24, 48).
    const Img monoImg = renderSingleIcon(monoIcon);
    // Left half of icon (x=10, y=38) must be transparent -> matches theme background.
    REQUIRE(PixelMatchesColor(monoImg.px[38u * monoImg.w + 10u], bg, 8));
    // Top-right quadrant (x=20, y=35) must be opaque black.
    REQUIRE(PixelMatchesColor(monoImg.px[35u * monoImg.w + 20u], RGB(0, 0, 0), 8));
    // Bottom-right quadrant (x=20, y=44) must be opaque white.
    REQUIRE(PixelMatchesColor(monoImg.px[44u * monoImg.w + 20u], RGB(255, 255, 255), 8));

    const Img legacyImg = renderSingleIcon(legacyIcon);
    // Left half transparent -> matches background.
    REQUIRE(PixelMatchesColor(legacyImg.px[40u * legacyImg.w + 10u], bg, 8));
    // Right half opaque bright green RGB(0, 220, 40).
    REQUIRE(PixelMatchesColor(legacyImg.px[40u * legacyImg.w + 20u], RGB(0, 220, 40), 12));

    const Img modernImg = renderSingleIcon(modernIcon);
    // Partial alpha (128/255 red over dark background): R strictly greater than bg R and strictly less than 200.
    const uint32_t mPx = modernImg.px[40u * modernImg.w + 16u];
    const int mR = static_cast<int>((mPx >> 16u) & 0xFFu);
    REQUIRE(mR > static_cast<int>(GetRValue(bg)) + 80);
    REQUIRE(mR < 200);

    // Forced mask GetDIBits failure must clean up DC and bitmaps without crashing.
    rui::ListView::IconConvertTestHooks hooks{};
    hooks.failMaskGetDIBits = true;
    rui::ListView::SetIconConvertTestHooks(&hooks);
    (void)renderSingleIcon(legacyIcon);
    rui::ListView::SetIconConvertTestHooks(nullptr);
    REQUIRE(hooks.dcReleaseCount >= 1);
    REQUIRE(hooks.bmpDeleteCount >= 2);
}

// ── 3. Audit #15: ListView icon-grid paint virtualization ────────

TEST_CASE("Audit #15: ListView icon-mode painting virtualizes 100,000 items to visible rows only",
          "[ui][interaction][render]") {
    ScopedInteractionEnv env;
    uitest::HiddenHost host(L"ResoluteIconVirtHost");
    REQUIRE(host.ready);

    rui::ListView lv;
    lv.Create(host.hwnd, GetModuleHandleW(nullptr), 6003);
    lv.UpdateDpi(96);
    lv.Resize(0, 0, 400, 240);
    rui::ListItem item;
    item.cells = {L"Item"};
    lv.SetItemProvider([&](int) -> const rui::ListItem& { return item; });

    // LargeIcons: 400x240 -> 4 cols x 3 visible rows (12 items) out of 100,000.
    lv.SetViewMode(rui::ViewMode::LargeIcons);
    lv.SetItemCount(100000);
    lv.ScrollToItem(50000);
    rui::AnimationManager::Instance().Flush();
    (void)RenderControlToImg(lv, 400, 240);
    REQUIRE(lv.LastPaintedIconCount() > 0);
    REQUIRE(lv.LastPaintedIconCount() <= 24);
    const auto largeRange = lv.LastPaintedIconRange();
    REQUIRE(largeRange.first >= 49900);
    REQUIRE(largeRange.second <= 50100);

    // SmallIcons: 400x240 -> scrolled near incomplete final row (item 99,999).
    lv.SetViewMode(rui::ViewMode::SmallIcons);
    lv.ScrollToItem(99999);
    rui::AnimationManager::Instance().Flush();
    (void)RenderControlToImg(lv, 400, 240);
    REQUIRE(lv.LastPaintedIconCount() > 0);
    REQUIRE(lv.LastPaintedIconCount() <= 40);
    REQUIRE(lv.LastPaintedIconRange().second == 99999);

    // Shrink to empty -> visits 0 items.
    lv.SetItemCount(0);
    (void)RenderControlToImg(lv, 400, 240);
    REQUIRE(lv.LastPaintedIconCount() == 0);
    REQUIRE(lv.LastPaintedIconRange().first == -1);
}

// ── 4. Audit #16: Toolbar keyboard dropdown activation ─────────

TEST_CASE("Audit #16: Toolbar keyboard Return, Space, and Down open dropdown popup safely",
          "[ui][interaction]") {
    ScopedInteractionEnv env;
    static std::vector<WORD> g_cmds;
    g_cmds.clear();
    auto proc = [](HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) -> LRESULT {
        if (msg == WM_COMMAND) {
            g_cmds.push_back(LOWORD(wp));
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    };
    uitest::HiddenHost host(L"ResoluteToolbarKbHost", proc);
    REQUIRE(host.ready);

    auto tb = std::make_unique<rui::Toolbar>();
    tb->Create(host.hwnd, GetModuleHandleW(nullptr), 6004);
    tb->UpdateDpi(96);
    tb->Resize(0, 0, 500, tb->ScaledHeight());
    SendMessageW(tb->Handle(), WM_SETFOCUS, 0, 0);

    // Verify WM_GETDLGCODE requests VK_RETURN, VK_SPACE, and VK_DOWN for dialog hosts.
    for (WPARAM vk : {static_cast<WPARAM>(VK_RETURN), static_cast<WPARAM>(VK_SPACE), static_cast<WPARAM>(VK_DOWN)}) {
        MSG dlgMsg{};
        dlgMsg.message = WM_KEYDOWN;
        dlgMsg.wParam  = vk;
        const LRESULT code = SendMessageW(tb->Handle(), WM_GETDLGCODE, vk, reinterpret_cast<LPARAM>(&dlgMsg));
        REQUIRE((code & DLGC_WANTMESSAGE) != 0);
    }

    static WORD g_hookReturn = rui::IDC_TB_VIEW_DETAILS;
    static int  g_hookCalls  = 0;
    static std::unique_ptr<rui::Toolbar>* g_tbDestroy = nullptr;
    g_hookCalls = 0;
    g_tbDestroy = nullptr;
    rui::Toolbar::SetModalChoiceHookForTest([](HWND, bool) -> WORD {
        ++g_hookCalls;
        if (g_tbDestroy) {
            g_tbDestroy->reset();
        }
        return g_hookReturn;
    });

    // Return, Space, and Down on focused dropdown open popup and dispatch chosen command once.
    for (WPARAM vk : {static_cast<WPARAM>(VK_RETURN), static_cast<WPARAM>(VK_SPACE), static_cast<WPARAM>(VK_DOWN)}) {
        g_cmds.clear();
        g_hookCalls  = 0;
        g_hookReturn = rui::IDC_TB_VIEW_DETAILS;
        SendMessageW(tb->Handle(), WM_KEYDOWN, vk, 0);
        REQUIRE(g_hookCalls == 1);
        REQUIRE(g_cmds == std::vector<WORD>{rui::IDC_TB_VIEW_DETAILS});
    }

    // Dismissal (hook returns 0) dispatches no command.
    g_cmds.clear();
    g_hookCalls  = 0;
    g_hookReturn = 0;
    SendMessageW(tb->Handle(), WM_KEYDOWN, VK_RETURN, 0);
    REQUIRE(g_hookCalls == 1);
    REQUIRE(g_cmds.empty());

    // Normal button activation (move focus right to Refresh) still dispatches IDC_TB_REFRESH.
    g_cmds.clear();
    g_hookCalls = 0;
    SendMessageW(tb->Handle(), WM_KEYDOWN, VK_RIGHT, 0);
    SendMessageW(tb->Handle(), WM_KEYDOWN, VK_RETURN, 0);
    REQUIRE(g_hookCalls == 0);
    REQUIRE(g_cmds == std::vector<WORD>{rui::IDC_TB_REFRESH});

    // Destroying toolbar inside modal dropdown return abandons command dispatch safely.
    SendMessageW(tb->Handle(), WM_KEYDOWN, VK_LEFT, 0);
    g_cmds.clear();
    g_hookReturn = rui::IDC_TB_VIEW_LARGE;
    g_tbDestroy  = &tb;
    SendMessageW(tb->Handle(), WM_KEYDOWN, VK_RETURN, 0);
    REQUIRE(tb == nullptr);
    REQUIRE(g_cmds.empty());
    g_tbDestroy = nullptr;
}

// ── 5. Audit #16 & #19: Sidebar keyboard reorder & stable IDs ──

TEST_CASE("Audit #16 and #19: Sidebar keyboard reorder and stable IDs preserve badges and icons",
          "[ui][interaction]") {
    ScopedInteractionEnv env;
    uitest::HiddenHost host(L"ResoluteSidebarReorderHost");
    REQUIRE(host.ready);

    rui::Sidebar sb;
    sb.Create(host.hwnd, GetModuleHandleW(nullptr), 6005);
    sb.UpdateDpi(96);
    sb.Resize(0, 0, sb.ScaledWidth(), 320);

    const int id0 = sb.ItemId(0);
    const int id1 = sb.ItemId(1);
    const std::string icon0 = sb.ItemIconName(0);
    const std::string icon1 = sb.ItemIconName(1);
    sb.SetBadgeById(id0, 7);
    sb.SetBadgeById(id1, 12);
    REQUIRE(sb.BadgeById(id0) == 7);
    REQUIRE(sb.BadgeById(id1) == 12);
    REQUIRE(sb.BadgeById(9999) == 0);
    sb.SetBadgeById(9999, 5);  // unknown ID no-op

    // Focus item 1 while item 0 remains selected (focus != selection).
    SendMessageW(sb.Handle(), WM_SETFOCUS, 0, 0);
    SendMessageW(sb.Handle(), WM_KEYDOWN, VK_DOWN, 0);
    REQUIRE(sb.Selected() == 0);
    REQUIRE(sb.FocusedIndex() == 1);

    // Alt+Up via WM_SYSKEYDOWN (bit 29 set) moves focused item 1 up to slot 0.
    const LPARAM altFlags = (1 << 29);
    SendMessageW(sb.Handle(), WM_SYSKEYDOWN, VK_UP, altFlags);
    REQUIRE(sb.ItemId(0) == id1);
    REQUIRE(sb.ItemId(1) == id0);
    REQUIRE(sb.FocusedIndex() == 0);
    REQUIRE(sb.Selected() == 1);
    REQUIRE(sb.SelectedId() == id0);
    REQUIRE(sb.BadgeById(id1) == 12);
    REQUIRE(sb.BadgeById(id0) == 7);

    // Post-move badge write by stable ID updates the moved slot.
    sb.SetBadgeById(id1, 42);
    REQUIRE(sb.Badge(0) == 42);
    REQUIRE(sb.BadgeById(id1) == 42);

    // Boundary: Alt+Up at slot 0 is a no-op.
    SendMessageW(sb.Handle(), WM_SYSKEYDOWN, VK_UP, altFlags);
    REQUIRE(sb.ItemId(0) == id1);

    // Rebuild icon cache (via DPI change) must keep icons aligned to moved items.
    sb.UpdateDpi(144);
    sb.UpdateDpi(96);
    REQUIRE(sb.ItemIconName(0) == icon1);
    REQUIRE(sb.ItemIconName(1) == icon0);

    // Reverse action: Alt+Down moves id1 back to slot 1.
    SendMessageW(sb.Handle(), WM_SYSKEYDOWN, VK_DOWN, altFlags);
    REQUIRE(sb.ItemId(0) == id0);
    REQUIRE(sb.ItemId(1) == id1);
    REQUIRE(sb.SelectedId() == id0);

    // When reorder is disabled (e.g. ToolWindow), Alt+Down/Up refuses reorder.
    sb.SetReorderEnabled(false);
    SendMessageW(sb.Handle(), WM_SYSKEYDOWN, VK_DOWN, altFlags);
    REQUIRE(sb.ItemId(0) == id0);
    REQUIRE(sb.ItemId(1) == id1);
}

// ── 6. Audit #17: AnimationManager reduced motion + steady caret ─

TEST_CASE("Audit #17: AnimationManager reduced motion completes synchronously and keeps ListView edit caret steady",
          "[ui][interaction]") {
    ScopedInteractionEnv env;
    auto& mgr = rui::AnimationManager::Instance();
    mgr.CancelAll();

    static bool g_rm = true;
    g_rm = true;
    rui::AnimationManager::SetReducedMotionQueryHook([]() { return g_rm; });
    REQUIRE(rui::AnimationManager::IsReducedMotion());

    // Immediate completion without tick or Flush, zero duration & delay.
    float lastVal = -1.0f;
    float lastProgress = -1.0f;
    int completeCount = 0;
    const uint32_t id = mgr.Animate(
        0.0f, 100.0f, 300.0f, rui::ease::OutCubic,
        [&](float v, const rui::Animation& a) { lastVal = v; lastProgress = a.progress; },
        [&]() { ++completeCount; },
        150.0f);
    REQUIRE(id != 0);
    REQUIRE(lastVal == 100.0f);
    REQUIRE(lastProgress == 1.0f);
    REQUIRE(completeCount == 1);
    REQUIRE(mgr.Count() == 0);

    // Cancellation from onUpdate skips onComplete.
    int cancelledComplete = 0;
    int dummyOwner = 0;
    mgr.AnimateFor(
        &dummyOwner, 0.0f, 1.0f, 200.0f, rui::ease::Linear,
        [&](float, const rui::Animation&) { mgr.CancelOwner(&dummyOwner); },
        [&]() { ++cancelledComplete; });
    REQUIRE(cancelledComplete == 0);

    // Nested Add after CancelAll inside onUpdate completes cleanly.
    int outerDone = 0, innerDone = 0;
    mgr.Animate(
        0.0f, 1.0f, 200.0f, rui::ease::Linear,
        [&](float, const rui::Animation&) {
            mgr.CancelAll();
            mgr.Animate(0.0f, 2.0f, 100.0f, rui::ease::Linear, nullptr, [&]() { ++innerDone; });
        },
        [&]() { ++outerDone; });
    REQUIRE(outerDone == 0);
    REQUIRE(innerDone == 1);

    // Staggered completes all items synchronously and fires onAllComplete exactly once.
    int staggeredUpdates = 0, staggeredAllDone = 0;
    mgr.AnimateStaggered(
        5, 0.0f, 1.0f, 200.0f, 40.0f, rui::ease::Linear,
        [&](int, float v) { REQUIRE(v == 1.0f); ++staggeredUpdates; },
        [&]() { ++staggeredAllDone; });
    REQUIRE(staggeredUpdates == 5);
    REQUIRE(staggeredAllDone == 1);
    REQUIRE(mgr.Count() == 0);

    // Wrong-thread refusal runs BEFORE any callback.
    mgr.ResetWrongThreadRejectCount();
    std::atomic<int> wrongThreadCb{0};
    std::thread worker([&] {
        const uint32_t wid = mgr.Animate(
            0.0f, 1.0f, 100.0f, rui::ease::Linear,
            [&](float, const rui::Animation&) { ++wrongThreadCb; },
            [&]() { ++wrongThreadCb; });
        REQUIRE(wid == 0);
    });
    worker.join();
    REQUIRE(wrongThreadCb.load() == 0);
    REQUIRE(mgr.WrongThreadRejectCount() >= 1);

    // ListView::BeginEdit under reduced motion must NOT stack-overflow on BlinkLoop,
    // and editing/commit/cancel must continue to work.
    uitest::HiddenHost host(L"ResoluteReducedMotionEditHost");
    REQUIRE(host.ready);
    rui::ListView lv;
    lv.Create(host.hwnd, GetModuleHandleW(nullptr), 6006);
    lv.AddColumn(L"Name", 180);
    rui::ListItem row;
    row.cells = {L"Alpha"};
    lv.SetItemProvider([&](int) -> const rui::ListItem& { return row; });
    lv.SetItemCount(1);
    lv.BeginEdit(0, 0);
    REQUIRE(lv.IsEditing());
    REQUIRE(mgr.Count() == 0);
    SendMessageW(lv.Handle(), WM_CHAR, L'2', 0);
    SendMessageW(lv.Handle(), WM_KEYDOWN, VK_RETURN, 0);
    REQUIRE_FALSE(lv.IsEditing());
    REQUIRE(lv.LastEditedText() == L"Alpha2");

    // Restoring reduced motion to false restores normal queued animation timing.
    g_rm = false;
    REQUIRE_FALSE(rui::AnimationManager::IsReducedMotion());
    int timedDone = 0;
    mgr.Animate(0.0f, 1.0f, 300.0f, rui::ease::Linear, nullptr, [&]() { ++timedDone; });
    REQUIRE(timedDone == 0);
    REQUIRE(mgr.Count() == 1);
    mgr.Flush();
    REQUIRE(timedDone == 1);
}

// ── 7. Audit #23: Toolbar tooltip creation, hidden-host safety, and teardown ─

TEST_CASE("Audit #23: Toolbar tooltip timer creates non-activating tooltip window and cleans up cleanly",
          "[ui][interaction]") {
    ScopedInteractionEnv env;
    uitest::HiddenHost host(L"ResoluteToolbarTipHost");
    REQUIRE(host.ready);

    auto tb = std::make_unique<rui::Toolbar>();
    tb->Create(host.hwnd, GetModuleHandleW(nullptr), 6007);
    tb->UpdateDpi(96);
    // Narrow width forces compact icon-only mode where tooltips matter most.
    tb->Resize(0, 0, 220, tb->ScaledHeight());
    (void)RenderControlToImg(*tb, 220, static_cast<UINT>(tb->ScaledHeight()));

    // Hover item 0 (View Mode) and fire timer 0xAA01.
    SendMessageW(tb->Handle(), WM_MOUSEMOVE, 0, MAKELPARAM(18, 20));
    SendMessageW(tb->Handle(), WM_TIMER, 0xAA01, 0);

    HWND tipHwnd = tb->TooltipHandle();
    REQUIRE(tipHwnd != nullptr);
    REQUIRE(IsWindow(tipHwnd));
    wchar_t buf[128] = {};
    GetWindowTextW(tipHwnd, buf, static_cast<int>(_countof(buf)));
    REQUIRE(std::wstring(buf) == L"View Mode");
    REQUIRE(tb->ActiveTooltipText() == L"View Mode");
    // Hidden host must produce no visible popup window (focus-guard safe).
    REQUIRE_FALSE(tb->IsTooltipVisible());
    REQUIRE_FALSE(IsWindowVisible(tipHwnd));

    // WM_MOUSELEAVE dismisses tooltip; a stale WM_TIMER cannot reopen it.
    SendMessageW(tb->Handle(), WM_MOUSELEAVE, 0, 0);
    REQUIRE(tb->ActiveTooltipText().empty());
    SendMessageW(tb->Handle(), WM_TIMER, 0xAA01, 0);
    REQUIRE(tb->ActiveTooltipText().empty());

    // Hover + timer + WM_LBUTTONDOWN dismisses tooltip (modal hook prevents blocking on dropdown popup).
    rui::Toolbar::SetModalChoiceHookForTest([](HWND, bool) -> WORD { return 0; });
    SendMessageW(tb->Handle(), WM_MOUSEMOVE, 0, MAKELPARAM(18, 20));
    SendMessageW(tb->Handle(), WM_TIMER, 0xAA01, 0);
    REQUIRE(tb->ActiveTooltipText() == L"View Mode");
    SendMessageW(tb->Handle(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(18, 20));
    SendMessageW(tb->Handle(), WM_LBUTTONUP, 0, MAKELPARAM(18, 20));
    REQUIRE(tb->ActiveTooltipText().empty());

    // Destroying the toolbar destroys its tooltip window via WM_NCDESTROY.
    DestroyWindow(tb->Handle());
    REQUIRE_FALSE(IsWindow(tipHwnd));
}

// ── 8. Audit #24: Sidebar default highlight animates at m_selectionY and matches settled goldens ─

TEST_CASE("Audit #24: Sidebar default selection highlight renders at interpolated m_selectionY and matches settled goldens",
          "[ui][interaction][render]") {
    ScopedInteractionEnv env;
    static bool g_rmOff = false;
    rui::AnimationManager::SetReducedMotionQueryHook([]() { return g_rmOff; });
    rui::Sidebar::SetReducedMotionQueryHook([]() { return g_rmOff; });

    uitest::HiddenHost host(L"ResoluteSidebarSelYHost");
    REQUIRE(host.ready);

    // 1) Controlled intermediate frame with m_showSelectionIndicator == false.
    rui::Theme::SetDark(true);
    rui::Sidebar sb;
    sb.Create(host.hwnd, GetModuleHandleW(nullptr), 6008);
    sb.UpdateDpi(96);
    sb.Resize(0, 0, 200, 320);
    sb.Select(0);
    rui::AnimationManager::Instance().Flush();
    const float y0 = sb.SelectionIndicatorY();

    sb.Select(3);
    REQUIRE(sb.IsSelectionAnimating());
    // Step halfway by flushing? No: advance a few frames via SelectionIndicatorY check after Select(3) before Flush.
    // Right after Select(3) starts animation, m_selectionY is still at y0 while m_selected == 3!
    // Render before Flush: the accentSubtle pill must appear around y0, NOT jumped to row 3!
    const Img midImg = RenderControlToImg(sb, 200, 320);
    const COLORREF accentSubtle = rui::Theme::Colors().accentSubtle;
    const COLORREF surface      = rui::Theme::Colors().surface;
    const int sampleX = 160;  // right of label text, inside pill
    const int row0Y = static_cast<int>(std::round(y0));
    const int row3Y = row0Y + 3 * 40;
    REQUIRE(PixelMatchesColor(midImg.px[static_cast<size_t>(row0Y) * midImg.w + sampleX], accentSubtle, 10));
    REQUIRE(PixelMatchesColor(midImg.px[static_cast<size_t>(row3Y) * midImg.w + sampleX], surface, 10));

    // After Flush, pill settles at row 3.
    rui::AnimationManager::Instance().Flush();
    const Img endImg = RenderControlToImg(sb, 200, 320);
    REQUIRE(PixelMatchesColor(endImg.px[static_cast<size_t>(row3Y) * endImg.w + sampleX], accentSubtle, 10));
    REQUIRE(PixelMatchesColor(endImg.px[static_cast<size_t>(row0Y) * endImg.w + sampleX], surface, 10));

    // 2) At rest, compare settled default Sidebar against committed goldens with 0-tolerance exact pixel equality.
    const std::filesystem::path goldenDir(RESOLUTE_GOLDEN_DIR);
    struct Variant { bool dark; int dpi; const char* file; };
    const Variant variants[] = {
        {false, 96,  "sidebar-light-96.png"},
        {false, 144, "sidebar-light-144.png"},
        {true,  96,  "sidebar-dark-96.png"},
        {true,  144, "sidebar-dark-144.png"},
    };
    for (const auto& v : variants) {
        Img expected;
        REQUIRE(LoadPngExact(goldenDir / v.file, expected));
        rui::Theme::SetDark(v.dark);
        rui::Sidebar gsb;
        gsb.Create(host.hwnd, GetModuleHandleW(nullptr), 6009);
        gsb.UpdateDpi(v.dpi);
        gsb.Resize(0, 0, static_cast<int>(expected.w), static_cast<int>(expected.h));
        rui::AnimationManager::Instance().Flush();
        const Img actual = RenderControlToImg(gsb, expected.w, expected.h);
        INFO("Exact golden comparison: " << v.file);
        REQUIRE(ExactDiffPixels(actual, expected) == 0);
    }
}

// ── 9. Audit #25: Cross-frame brush reuse across Sidebar, Toolbar, and ListView ─

TEST_CASE("Audit #25: Sidebar, Toolbar, and ListView reuse one cached Direct2D solid brush per render target",
          "[ui][interaction][render]") {
    ScopedInteractionEnv env;
    uitest::HiddenHost host(L"ResoluteBrushReuseHost");
    REQUIRE(host.ready);

    // Sidebar: 5 repeated stateful WM_PAINTs on m_hwndRt -> exactly 1 brush created.
    {
        rui::Sidebar sb;
        sb.Create(host.hwnd, GetModuleHandleW(nullptr), 6010);
        sb.UpdateDpi(96);
        sb.Resize(0, 0, 200, 320);
        sb.SetBadge(0, 3);
        rui::AnimationManager::Instance().Flush();
        for (int i = 0; i < 5; ++i) {
            SendMessageW(sb.Handle(), WM_MOUSEMOVE, 0, MAKELPARAM(40, 60 + i * 20));
            SendMessageW(sb.Handle(), WM_PAINT, 0, 0);
        }
        REQUIRE(sb.BrushCreateCount() == 1);
        // Switching to a new offscreen target creates exactly 1 additional brush.
        (void)RenderControlToImg(sb, 200, 320);
        REQUIRE(sb.BrushCreateCount() == 2);
    }

    // Toolbar: 5 repeated stateful WM_PAINTs on m_hwndRt -> exactly 1 brush created.
    {
        rui::Toolbar tb;
        tb.Create(host.hwnd, GetModuleHandleW(nullptr), 6011);
        tb.UpdateDpi(96);
        tb.Resize(0, 0, 480, tb.ScaledHeight());
        SendMessageW(tb.Handle(), WM_SETFOCUS, 0, 0);
        for (int i = 0; i < 5; ++i) {
            SendMessageW(tb.Handle(), WM_MOUSEMOVE, 0, MAKELPARAM(20 + i * 30, 20));
            SendMessageW(tb.Handle(), WM_PAINT, 0, 0);
        }
        REQUIRE(tb.BrushCreateCount() == 1);
        (void)RenderControlToImg(tb, 480, static_cast<UINT>(tb.ScaledHeight()));
        REQUIRE(tb.BrushCreateCount() == 2);
    }

    // ListView: 5 repeated stateful WM_PAINTs on m_hwndRt -> exactly 1 brush created.
    {
        rui::ListView lv;
        lv.Create(host.hwnd, GetModuleHandleW(nullptr), 6012);
        lv.UpdateDpi(96);
        lv.Resize(0, 0, 400, 240);
        lv.AddColumn(L"Name", 200);
        rui::ListItem row;
        row.cells = {L"Item"};
        lv.SetItemProvider([&](int) -> const rui::ListItem& { return row; });
        lv.SetItemCount(10);
        for (int i = 0; i < 5; ++i) {
            lv.Select(i % 3);
            rui::AnimationManager::Instance().Flush();
            SendMessageW(lv.Handle(), WM_PAINT, 0, 0);
        }
        REQUIRE(lv.BrushCreateCount() == 1);
        (void)RenderControlToImg(lv, 400, 240);
        REQUIRE(lv.BrushCreateCount() == 2);
    }
}
