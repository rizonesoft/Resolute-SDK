// Safety hardening regression suite for D01 T01 §7
// (docs/reviews/2026-11-25-cpp-safety-audit.md findings #1, #2, #7, #10, #12, #13, #18, #20, #21, #22).

#include <catch2/catch_test_macros.hpp>

#include <resolute/animation.h>
#include <resolute/controls/listview.h>
#include <resolute/controls/sidebar.h>
#include <resolute/controls/toolbar.h>
#include <resolute/render.h>
#include <resolute/theme.h>
#include "ui_host.h"

#include <uiautomation.h>
#include <wincodec.h>

#include <atomic>
#include <climits>
#include <memory>
#include <thread>
#include <type_traits>
#include <vector>

namespace {

struct ScopedSafetyUi {
    bool comInited = false;
    ScopedSafetyUi() {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        comInited = SUCCEEDED(hr);
        uitest::EnsureUi();
        rui::AnimationManager::Instance().Stop();
        rui::AnimationManager::Instance().ResetWrongThreadRejectCount();
    }
    ~ScopedSafetyUi() {
        rui::Sidebar::SetBadgeDWriteHooksForTest(nullptr, nullptr);
        rui::ListView::SetIconConvertTestHooks(nullptr);
        rui::Toolbar::SetOverflowMenuTestHooks(nullptr);
        rui::Toolbar::SetModalChoiceHookForTest(nullptr);
        rui::AnimationManager::Instance().Stop();
        rui::AnimationManager::Instance().ResetWrongThreadRejectCount();
        if (comInited) CoUninitialize();
    }
};

ComPtr<ID2D1RenderTarget> CreateOffscreenTarget(UINT w, UINT h) {
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) {
        return nullptr;
    }
    ComPtr<IWICBitmap> bmp;
    if (FAILED(wic->CreateBitmap(w, h, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bmp))) {
        return nullptr;
    }
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);
    ComPtr<ID2D1RenderTarget> rt;
    if (FAILED(rui::RenderContext::D2D()->CreateWicBitmapRenderTarget(bmp.Get(), props, &rt))) {
        return nullptr;
    }
    return rt;
}

HICON CreateSimpleColorIcon() {
    BITMAPV5HEADER bi{};
    bi.bV5Size        = sizeof(bi);
    bi.bV5Width       = 16;
    bi.bV5Height      = -16;
    bi.bV5Planes      = 1;
    bi.bV5BitCount    = 32;
    bi.bV5Compression = BI_RGB;
    void* bits = nullptr;
    HDC hdc = GetDC(nullptr);
    HBITMAP colorBmp = CreateDIBSection(hdc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, hdc);
    HBITMAP maskBmp = CreateBitmap(16, 16, 1, 1, nullptr);
    ICONINFO ii{};
    ii.fIcon    = TRUE;
    ii.hbmColor = colorBmp;
    ii.hbmMask  = maskBmp;
    HICON icon = CreateIconIndirect(&ii);
    if (colorBmp) DeleteObject(colorBmp);
    if (maskBmp)  DeleteObject(maskBmp);
    return icon;
}

// ── Audit #1: Control ownership, destructor detachment, WM_NCDESTROY, UIA teardown ──

TEST_CASE("Audit #1: Sidebar, ListView, and Toolbar enforce unique ownership and safe teardown", "[ui][safety]") {
    static_assert(!std::is_copy_constructible_v<rui::Sidebar>);
    static_assert(!std::is_copy_assignable_v<rui::Sidebar>);
    static_assert(!std::is_copy_constructible_v<rui::ListView>);
    static_assert(!std::is_copy_assignable_v<rui::ListView>);
    static_assert(!std::is_copy_constructible_v<rui::Toolbar>);
    static_assert(!std::is_copy_assignable_v<rui::Toolbar>);

    ScopedSafetyUi env;
    uitest::HiddenHost host(L"ResoluteSafetyAudit1Host");
    REQUIRE(host.ready);

    // 1. Wrapper destroyed BEFORE parent HWND (with pending animation) -> HWND destroyed/detached, no UAF on Flush.
    int deadCallbacks = 0;
    {
        auto sb = std::make_unique<rui::Sidebar>();
        sb->Create(host.hwnd, GetModuleHandleW(nullptr), 6001);
        HWND sbHwnd = sb->Handle();
        REQUIRE(sbHwnd != nullptr);
        rui::AnimationManager::Instance().AnimateFor(
            sb.get(), 0.0f, 1.0f, 200.0f, rui::ease::Linear,
            [&](float, const rui::Animation&) { ++deadCallbacks; });

        // Obtain root and child UIA providers BEFORE destroying Sidebar and require both!
        ComPtr<IUIAutomation> uia;
        REQUIRE(SUCCEEDED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia))));
        REQUIRE(uia != nullptr);
        ComPtr<IUIAutomationElement> sbElem;
        REQUIRE(SUCCEEDED(uia->ElementFromHandle(sbHwnd, &sbElem)));
        REQUIRE(sbElem != nullptr);
        ComPtr<IUIAutomationTreeWalker> walker;
        REQUIRE(SUCCEEDED(uia->get_ControlViewWalker(&walker)));
        REQUIRE(walker != nullptr);
        ComPtr<IUIAutomationElement> firstChild;
        REQUIRE(SUCCEEDED(walker->GetFirstChildElement(sbElem.Get(), &firstChild)));
        REQUIRE(firstChild != nullptr);

        sb.reset();
        REQUIRE_FALSE(IsWindow(sbHwnd));
        rui::AnimationManager::Instance().Flush();
        REQUIRE(deadCallbacks == 0);

        // Both retained root and child UIA providers must fail with static_cast<HRESULT>(UIA_E_ELEMENTNOTAVAILABLE) after teardown.
        {
            BSTR nm = nullptr;
            const HRESULT hrChild = firstChild->get_CurrentName(&nm);
            if (nm) SysFreeString(nm);
            REQUIRE(hrChild == static_cast<HRESULT>(UIA_E_ELEMENTNOTAVAILABLE));
        }
        {
            BSTR nm = nullptr;
            const HRESULT hrRoot = sbElem->get_CurrentName(&nm);
            if (nm) SysFreeString(nm);
            REQUIRE(hrRoot == static_cast<HRESULT>(UIA_E_ELEMENTNOTAVAILABLE));
        }
    }

    // 1b. Calling Sidebar::Create() twice routes old HWND through WM_NCDESTROY and disconnects old UIA provider.
    {
        rui::Sidebar sb;
        sb.Create(host.hwnd, GetModuleHandleW(nullptr), 6009);
        HWND firstHwnd = sb.Handle();
        REQUIRE(firstHwnd != nullptr);
        ComPtr<IUIAutomation> uia;
        REQUIRE(SUCCEEDED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia))));
        ComPtr<IUIAutomationElement> oldElem;
        REQUIRE(SUCCEEDED(uia->ElementFromHandle(firstHwnd, &oldElem)));
        REQUIRE(oldElem != nullptr);
        ComPtr<IUIAutomationTreeWalker> walker;
        REQUIRE(SUCCEEDED(uia->get_ControlViewWalker(&walker)));
        ComPtr<IUIAutomationElement> oldChild;
        REQUIRE(SUCCEEDED(walker->GetFirstChildElement(oldElem.Get(), &oldChild)));
        REQUIRE(oldChild != nullptr);

        sb.Create(host.hwnd, GetModuleHandleW(nullptr), 6009);
        REQUIRE_FALSE(IsWindow(firstHwnd));
        REQUIRE(sb.Handle() != nullptr);
        REQUIRE(sb.Handle() != firstHwnd);
        BSTR nm = nullptr;
        const HRESULT hrOld = oldChild->get_CurrentName(&nm);
        if (nm) SysFreeString(nm);
        REQUIRE(hrOld == static_cast<HRESULT>(UIA_E_ELEMENTNOTAVAILABLE));
    }

    // 2. HWND destroyed BEFORE wrapper (with pending animation) -> Handle() becomes nullptr, animations cancelled.
    {
        rui::Sidebar sb;
        sb.Create(host.hwnd, GetModuleHandleW(nullptr), 6002);
        HWND h = sb.Handle();
        REQUIRE(h != nullptr);
        rui::AnimationManager::Instance().AnimateFor(
            &sb, 0.0f, 1.0f, 200.0f, rui::ease::Linear,
            [&](float, const rui::Animation&) { ++deadCallbacks; });
        DestroyWindow(h);
        REQUIRE(sb.Handle() == nullptr);
        rui::AnimationManager::Instance().Flush();
        REQUIRE(deadCallbacks == 0);
    }

    {
        auto lv = std::make_unique<rui::ListView>();
        lv->Create(host.hwnd, GetModuleHandleW(nullptr), 6003);
        HWND h = lv->Handle();
        REQUIRE(h != nullptr);
        rui::AnimationManager::Instance().AnimateFor(
            lv.get(), 0.0f, 1.0f, 200.0f, rui::ease::Linear,
            [&](float, const rui::Animation&) { ++deadCallbacks; });
        lv.reset();
        REQUIRE_FALSE(IsWindow(h));
        rui::AnimationManager::Instance().Flush();
        REQUIRE(deadCallbacks == 0);
    }

    {
        rui::ListView lv;
        lv.Create(host.hwnd, GetModuleHandleW(nullptr), 6004);
        HWND h = lv.Handle();
        REQUIRE(h != nullptr);
        rui::AnimationManager::Instance().AnimateFor(
            &lv, 0.0f, 1.0f, 200.0f, rui::ease::Linear,
            [&](float, const rui::Animation&) { ++deadCallbacks; });
        DestroyWindow(h);
        REQUIRE(lv.Handle() == nullptr);
        rui::AnimationManager::Instance().Flush();
        REQUIRE(deadCallbacks == 0);
    }

    {
        auto tb = std::make_unique<rui::Toolbar>();
        tb->Create(host.hwnd, GetModuleHandleW(nullptr), 6005);
        HWND h = tb->Handle();
        REQUIRE(h != nullptr);
        rui::AnimationManager::Instance().AnimateFor(
            tb.get(), 0.0f, 1.0f, 200.0f, rui::ease::Linear,
            [&](float, const rui::Animation&) { ++deadCallbacks; });
        tb.reset();
        REQUIRE_FALSE(IsWindow(h));
        rui::AnimationManager::Instance().Flush();
        REQUIRE(deadCallbacks == 0);
    }

    {
        rui::Toolbar tb;
        tb.Create(host.hwnd, GetModuleHandleW(nullptr), 6006);
        HWND h = tb.Handle();
        REQUIRE(h != nullptr);
        rui::AnimationManager::Instance().AnimateFor(
            &tb, 0.0f, 1.0f, 200.0f, rui::ease::Linear,
            [&](float, const rui::Animation&) { ++deadCallbacks; });
        DestroyWindow(h);
        REQUIRE(tb.Handle() == nullptr);
        rui::AnimationManager::Instance().Flush();
        REQUIRE(deadCallbacks == 0);
    }
}

// ── Audit #2: Synchronous WM_COMMAND and modal return re-entrancy ──

struct ReentrancyState {
    std::unique_ptr<rui::Sidebar>  sb;
    std::unique_ptr<rui::ListView> lv;
    std::unique_ptr<rui::Toolbar>  tb;
    int  editNotifs   = 0;
    int  selectNotifs = 0;
    int  tbNotifs     = 0;
    bool destroyOnEdit        = false;
    bool destroyHwndOnlyOnSel = false;
    bool recreateOnSel        = false;
    bool destroySbOnCmd       = false;
    bool destroyTbOnCmd       = false;
    HWND parentHwnd           = nullptr;
};

ReentrancyState* g_reent = nullptr;

LRESULT CALLBACK ReentrancyParentProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_COMMAND && g_reent) {
        const WORD lo = LOWORD(wp);
        const WORD hi = HIWORD(wp);
        if (lo == 6101 && g_reent->destroySbOnCmd) {
            g_reent->sb.reset();
            return 0;
        }
        if (lo == rui::IDC_LISTVIEW_EDITED) {
            ++g_reent->editNotifs;
            if (g_reent->destroyOnEdit) {
                g_reent->lv.reset();
            }
            return 0;
        }
        if (hi == rui::IDC_LISTVIEW_SELECT) {
            ++g_reent->selectNotifs;
            if (g_reent->destroyHwndOnlyOnSel && g_reent->lv && g_reent->lv->Handle()) {
                DestroyWindow(g_reent->lv->Handle());
            } else if (g_reent->recreateOnSel && g_reent->lv && g_reent->lv->Handle()) {
                DestroyWindow(g_reent->lv->Handle());
                g_reent->lv->Create(g_reent->parentHwnd, GetModuleHandleW(nullptr), 6102);
            }
            return 0;
        }
        if (lo == rui::IDC_TB_REFRESH || lo == rui::IDC_TB_VIEW_LARGE) {
            ++g_reent->tbNotifs;
            if (g_reent->destroyTbOnCmd) {
                g_reent->tb.reset();
            }
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

TEST_CASE("Audit #2: Synchronous notifications and modal returns survive destruction and recreation", "[ui][safety]") {
    ScopedSafetyUi env;
    ReentrancyState st;
    g_reent = &st;
    uitest::HiddenHost host(L"ResoluteSafetyAudit2Host", ReentrancyParentProc);
    REQUIRE(host.ready);
    st.parentHwnd = host.hwnd;

    // 1. Sidebar destroyed inside WM_COMMAND during mouse click AND via public Select(idx, true).
    st.sb = std::make_unique<rui::Sidebar>();
    st.sb->Create(host.hwnd, GetModuleHandleW(nullptr), 6101);
    st.sb->UpdateDpi(96);
    st.sb->Resize(0, 0, 200, 400);
    st.destroySbOnCmd = true;
    // Click item 1 (header 44px + row0 40px + mid row1 20px = 104px)
    SendMessageW(st.sb->Handle(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(40, 104));
    REQUIRE(st.sb == nullptr);

    // Public Sidebar::Select(1, true) destroying wrapper inside WM_COMMAND must NOT repaint freed this.
    st.sb = std::make_unique<rui::Sidebar>();
    st.sb->Create(host.hwnd, GetModuleHandleW(nullptr), 6101);
    st.sb->UpdateDpi(96);
    st.sb->Resize(0, 0, 200, 400);
    st.sb->Select(1, true);
    REQUIRE(st.sb == nullptr);

    // 2. ListView row-click while editing: parent destroys ListView inside IDC_LISTVIEW_EDITED.
    //    Caller in WM_LBUTTONDOWN must abandon cleanly with zero IDC_LISTVIEW_SELECT sent!
    rui::ListItem sampleItem;
    sampleItem.cells = {L"Alpha", L"Beta"};
    st.lv = std::make_unique<rui::ListView>();
    st.lv->Create(host.hwnd, GetModuleHandleW(nullptr), 6102);
    st.lv->UpdateDpi(96);
    st.lv->Resize(0, 0, 400, 300);
    st.lv->AddColumn(L"Name", 200);
    st.lv->SetItemCount(5);
    st.lv->SetItemProvider([&](int) -> const rui::ListItem& { return sampleItem; });
    st.lv->BeginEdit(0, 0);
    REQUIRE(st.lv->IsEditing());
    st.destroyOnEdit = true;
    // Click row 1 (header 32px + row0 28px + mid row1 14px = 74px)
    SendMessageW(st.lv->Handle(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(40, 74));
    REQUIRE(st.editNotifs == 1);
    REQUIRE(st.selectNotifs == 0);
    REQUIRE(st.lv == nullptr);

    // 3. ListView HWND-only destruction inside IDC_LISTVIEW_SELECT.
    st.destroyOnEdit = false;
    st.destroyHwndOnlyOnSel = true;
    st.lv = std::make_unique<rui::ListView>();
    st.lv->Create(host.hwnd, GetModuleHandleW(nullptr), 6102);
    st.lv->UpdateDpi(96);
    st.lv->Resize(0, 0, 400, 300);
    st.lv->AddColumn(L"Name", 200);
    st.lv->SetItemCount(5);
    st.lv->SetItemProvider([&](int) -> const rui::ListItem& { return sampleItem; });
    SendMessageW(st.lv->Handle(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(40, 74));
    REQUIRE(st.selectNotifs == 1);
    REQUIRE(st.lv->Handle() == nullptr);

    // 4. ListView destroy + recreate inside IDC_LISTVIEW_SELECT.
    st.destroyHwndOnlyOnSel = false;
    st.recreateOnSel = true;
    st.lv->Create(host.hwnd, GetModuleHandleW(nullptr), 6102);
    st.lv->UpdateDpi(96);
    st.lv->Resize(0, 0, 400, 300);
    HWND origHwnd = st.lv->Handle();
    SendMessageW(origHwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(40, 74));
    REQUIRE(st.selectNotifs == 2);
    REQUIRE(st.lv->Handle() != nullptr);
    REQUIRE(st.lv->Handle() != origHwnd);
    st.lv.reset();

    // 5. Toolbar normal click destroying wrapper inside WM_COMMAND.
    st.tb = std::make_unique<rui::Toolbar>();
    st.tb->Create(host.hwnd, GetModuleHandleW(nullptr), 6103);
    st.tb->UpdateDpi(96);
    st.tb->Resize(0, 0, 500, 44);
    st.destroyTbOnCmd = true;
    // Refresh button sits after View(86)+pad(4)+sep(9)+pad(4)+margin(8) ~= 111..147
    SendMessageW(st.tb->Handle(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(125, 22));
    SendMessageW(st.tb->Handle(), WM_LBUTTONUP, 0, MAKELPARAM(125, 22));
    REQUIRE(st.tbNotifs == 1);
    REQUIRE(st.tb == nullptr);

    // 6. Toolbar dropdown modal return: destroy during modal must NOT dispatch stale choice.
    st.destroyTbOnCmd = false;
    st.tbNotifs = 0;
    st.tb = std::make_unique<rui::Toolbar>();
    st.tb->Create(host.hwnd, GetModuleHandleW(nullptr), 6103);
    st.tb->UpdateDpi(96);
    st.tb->Resize(0, 0, 500, 44);
    rui::Toolbar::SetModalChoiceHookForTest([](HWND, bool) -> WORD {
        if (g_reent) g_reent->tb.reset();
        return rui::IDC_TB_VIEW_LARGE;
    });
    SendMessageW(st.tb->Handle(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(30, 22));
    SendMessageW(st.tb->Handle(), WM_LBUTTONUP, 0, MAKELPARAM(30, 22));
    REQUIRE(st.tb == nullptr);
    REQUIRE(st.tbNotifs == 0);

    // 7. Toolbar overflow modal return: dismissal and destroy-during-modal.
    st.tb = std::make_unique<rui::Toolbar>();
    st.tb->Create(host.hwnd, GetModuleHandleW(nullptr), 6103);
    st.tb->UpdateDpi(96);
    st.tb->Resize(0, 0, 140, 44);
    auto rt = CreateOffscreenTarget(140, 44);
    REQUIRE(rt != nullptr);
    REQUIRE(st.tb->RenderTo(rt.Get()));
    const auto ovRc = st.tb->OverflowRect(140.0f);
    const int ovX = static_cast<int>((ovRc.left + ovRc.right) * 0.5f);
    const int ovY = static_cast<int>((ovRc.top + ovRc.bottom) * 0.5f);
    // Dismissal returns 0, keeps toolbar alive and clears pressed state.
    rui::Toolbar::SetModalChoiceHookForTest([](HWND, bool) -> WORD { return 0; });
    SendMessageW(st.tb->Handle(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(ovX, ovY));
    SendMessageW(st.tb->Handle(), WM_LBUTTONUP, 0, MAKELPARAM(ovX, ovY));
    REQUIRE(st.tb->PressedIndex() == -1);
    REQUIRE(st.tbNotifs == 0);
    // Destroy during overflow modal must NOT dispatch stale choice.
    rui::Toolbar::SetModalChoiceHookForTest([](HWND, bool) -> WORD {
        if (g_reent) g_reent->tb.reset();
        return rui::IDC_TB_REFRESH;
    });
    SendMessageW(st.tb->Handle(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(ovX, ovY));
    SendMessageW(st.tb->Handle(), WM_LBUTTONUP, 0, MAKELPARAM(ovX, ovY));
    REQUIRE(st.tb == nullptr);
    REQUIRE(st.tbNotifs == 0);

    g_reent = nullptr;
}

// ── Audit #7: ListView SetItemCount shrink clamping (Details + Grid, immediate + post-Flush) ──

TEST_CASE("Audit #7: ListView SetItemCount clamps selection, scroll, and edit state across animations", "[ui][safety]") {
    ScopedSafetyUi env;
    int selCmdCount  = 0;
    int editCmdCount = 0;
    static int* s_selCmd  = nullptr;
    static int* s_editCmd = nullptr;
    s_selCmd  = &selCmdCount;
    s_editCmd = &editCmdCount;
    auto shrinkParentProc = [](HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) -> LRESULT {
        if (msg == WM_COMMAND) {
            if (HIWORD(wp) == rui::IDC_LISTVIEW_SELECT && s_selCmd) ++(*s_selCmd);
            if (LOWORD(wp) == rui::IDC_LISTVIEW_EDITED && s_editCmd) ++(*s_editCmd);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    };
    uitest::HiddenHost host(L"ResoluteSafetyAudit7Host", shrinkParentProc);
    REQUIRE(host.ready);

    rui::ListItem item;
    item.cells = {L"Row"};

    rui::ListView lv;
    lv.Create(host.hwnd, GetModuleHandleW(nullptr), 6201);
    lv.UpdateDpi(96);
    lv.Resize(0, 0, 400, 200);
    lv.AddColumn(L"Name", 240);
    lv.SetItemProvider([&](int) -> const rui::ListItem& { return item; });

    // Details layout: click row 2 to arm m_lastClickIdx + 0xAA02 slow-double-click timer,
    // scroll & edit row 40, then shrink to 2, advance animation + timer, and verify next key & click.
    lv.SetViewMode(rui::ViewMode::Details);
    lv.SetItemCount(50);
    // Click row 2 (header 32px + 2*28px + 14px = 102px) to arm m_lastClickIdx=2 and timer 0xAA02
    SendMessageW(lv.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(40, 102));
    REQUIRE(lv.SelectedIndex() == 2);
    lv.Select(40);
    lv.ScrollToItem(40);
    lv.BeginEdit(40, 0);
    REQUIRE(lv.SelectedIndex() == 40);
    REQUIRE(lv.IsEditing());

    // Shrink to 2: cancels edit, clears m_lastClickIdx (2 >= 2), clamps selection to 1 and scroll to 0.
    lv.SetItemCount(2);
    REQUIRE(lv.SelectedIndex() == 1);
    REQUIRE_FALSE(lv.IsEditing());
    REQUIRE(lv.ScrollY() == 0.0f);
    rui::AnimationManager::Instance().Flush();
    SendMessageW(lv.Handle(), WM_TIMER, 0xAA02, 0);
    REQUIRE(lv.SelectedIndex() == 1);
    REQUIRE(lv.ScrollY() == 0.0f);

    // Next key (VK_UP) delivers valid selection (0), never out of range, and never commits removed edit.
    const int selBeforeKey = selCmdCount;
    SendMessageW(lv.Handle(), WM_KEYDOWN, VK_UP, 0);
    REQUIRE(lv.SelectedIndex() == 0);
    REQUIRE(selCmdCount == selBeforeKey + 1);
    REQUIRE(editCmdCount == 0);
    // Next click on row 1 delivers IDC_LISTVIEW_SELECT and selects row 1 without triggering stale edit on removed row 2.
    const int selBeforeClick = selCmdCount;
    SendMessageW(lv.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(40, 74));
    REQUIRE(lv.SelectedIndex() == 1);
    REQUIRE(selCmdCount == selBeforeClick + 1);
    REQUIRE_FALSE(lv.IsEditing());
    REQUIRE(editCmdCount == 0);

    // Shrink to 0 and negative count -> selection becomes -1, item count 0.
    lv.SetItemCount(0);
    REQUIRE(lv.ItemCount() == 0);
    REQUIRE(lv.SelectedIndex() == -1);
    lv.SetItemCount(-10);
    REQUIRE(lv.ItemCount() == 0);
    REQUIRE(lv.SelectedIndex() == -1);

    // Grid layout (LargeIcons): arm pending click on item 3, shrink to 2, advance animation + timer,
    // and verify next key & click deliver only valid in-range selection without stale edit.
    lv.SetViewMode(rui::ViewMode::LargeIcons);
    lv.SetItemCount(60);
    // Row 0, col 3 (cellW=96 -> x=3*96+48=336, y=40) arms m_lastClickIdx=3 and timer 0xAA02
    SendMessageW(lv.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(336, 40));
    REQUIRE(lv.SelectedIndex() == 3);
    lv.Select(55);
    lv.ScrollToItem(55);
    lv.SetItemCount(2);
    REQUIRE(lv.SelectedIndex() == 1);
    REQUIRE(lv.ScrollY() == 0.0f);
    rui::AnimationManager::Instance().Flush();
    SendMessageW(lv.Handle(), WM_TIMER, 0xAA02, 0);
    REQUIRE(lv.SelectedIndex() == 1);
    REQUIRE(lv.ScrollY() == 0.0f);

    const int gridSelBeforeKey = selCmdCount;
    SendMessageW(lv.Handle(), WM_KEYDOWN, VK_UP, 0);
    REQUIRE(lv.SelectedIndex() == 0);
    REQUIRE(selCmdCount == gridSelBeforeKey + 1);
    const int gridSelBeforeClick = selCmdCount;
    SendMessageW(lv.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(144, 40));
    REQUIRE(lv.SelectedIndex() == 1);
    REQUIRE(selCmdCount == gridSelBeforeClick + 1);
    REQUIRE_FALSE(lv.IsEditing());
    REQUIRE(editCmdCount == 0);

    s_selCmd  = nullptr;
    s_editCmd = nullptr;
}

// ── Audit #18: WM_CAPTURECHANGED and WM_CANCELMODE across Sidebar, ListView, Toolbar ──

int* g_captureCmdCount = nullptr;
WORD g_captureLastCmd  = 0;

LRESULT CALLBACK CaptureParentProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_COMMAND && g_captureCmdCount) {
        ++(*g_captureCmdCount);
        g_captureLastCmd = LOWORD(wp);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

TEST_CASE("Audit #18: Capture loss and WM_CANCELMODE clear drag, resize, and press state cleanly", "[ui][safety]") {
    ScopedSafetyUi env;
    int cmdCount = 0;
    g_captureCmdCount = &cmdCount;
    g_captureLastCmd  = 0;
    uitest::HiddenHost host(L"ResoluteSafetyAudit18Host", CaptureParentProc);
    REQUIRE(host.ready);

    // Secondary sibling window to steal capture legitimately
    HWND otherWnd = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE,
                                    0, 0, 100, 100, host.hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    REQUIRE(otherWnd != nullptr);

    // 1. ListView column resize: WM_CAPTURECHANGED keeps new owner's capture and clears resize; WM_CANCELMODE releases capture.
    rui::ListView lv;
    lv.Create(host.hwnd, GetModuleHandleW(nullptr), 6301);
    lv.UpdateDpi(96);
    lv.Resize(0, 0, 400, 300);
    lv.AddColumn(L"Col0", 120.0f);
    lv.AddColumn(L"Col1", 120.0f);
    // Press on column 0 right edge (x=120, y=12 inside header)
    SendMessageW(lv.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(120, 12));
    REQUIRE(lv.IsResizingColumn());
    SetCapture(otherWnd);
    REQUIRE_FALSE(lv.IsResizingColumn());
    REQUIRE(GetCapture() == otherWnd);
    ReleaseCapture();

    // Start resize again, then send WM_CANCELMODE
    SendMessageW(lv.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(120, 12));
    REQUIRE(lv.IsResizingColumn());
    SendMessageW(lv.Handle(), WM_CANCELMODE, 0, 0);
    REQUIRE_FALSE(lv.IsResizingColumn());
    REQUIRE(GetCapture() != lv.Handle());

    // 2. Toolbar press: WM_CAPTURECHANGED & WM_CANCELMODE clear pressed state,
    //    subsequent button-up fires zero commands, and normal click + dropdown still work afterward.
    rui::Toolbar tb;
    tb.Create(host.hwnd, GetModuleHandleW(nullptr), 6302);
    tb.UpdateDpi(96);
    tb.Resize(0, 0, 500, 44);
    SendMessageW(tb.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(125, 22));
    REQUIRE(tb.PressedIndex() >= 0);
    SetCapture(otherWnd);
    REQUIRE(tb.PressedIndex() == -1);
    REQUIRE(GetCapture() == otherWnd);
    ReleaseCapture();
    SendMessageW(tb.Handle(), WM_LBUTTONUP, 0, MAKELPARAM(125, 22));
    REQUIRE(cmdCount == 0);

    SendMessageW(tb.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(125, 22));
    REQUIRE(tb.PressedIndex() >= 0);
    SendMessageW(tb.Handle(), WM_CANCELMODE, 0, 0);
    REQUIRE(tb.PressedIndex() == -1);
    REQUIRE(GetCapture() != tb.Handle());
    SendMessageW(tb.Handle(), WM_LBUTTONUP, 0, MAKELPARAM(125, 22));
    REQUIRE(cmdCount == 0);

    // Recovery: normal Refresh click and View dropdown still deliver commands cleanly.
    SendMessageW(tb.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(125, 22));
    SendMessageW(tb.Handle(), WM_LBUTTONUP, 0, MAKELPARAM(125, 22));
    REQUIRE(cmdCount == 1);
    REQUIRE(g_captureLastCmd == rui::IDC_TB_REFRESH);

    rui::Toolbar::SetModalChoiceHookForTest([](HWND, bool) -> WORD { return rui::IDC_TB_VIEW_DETAILS; });
    SendMessageW(tb.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(30, 22));
    SendMessageW(tb.Handle(), WM_LBUTTONUP, 0, MAKELPARAM(30, 22));
    rui::Toolbar::SetModalChoiceHookForTest(nullptr);
    REQUIRE(cmdCount == 2);
    REQUIRE(g_captureLastCmd == rui::IDC_TB_VIEW_DETAILS);
    g_captureCmdCount = nullptr;

    // 3. Sidebar drag: WM_CAPTURECHANGED & WM_CANCELMODE clear drag state without reordering.
    rui::Sidebar sb;
    sb.Create(host.hwnd, GetModuleHandleW(nullptr), 6303);
    sb.UpdateDpi(96);
    sb.Resize(0, 0, 200, 400);
    const std::wstring label0Before = sb.ItemLabel(0);
    SendMessageW(sb.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(40, 60));
    SetCapture(otherWnd);
    REQUIRE(GetCapture() == otherWnd);
    ReleaseCapture();
    SendMessageW(sb.Handle(), WM_MOUSEMOVE, 0, MAKELPARAM(40, 180));
    SendMessageW(sb.Handle(), WM_LBUTTONUP, 0, MAKELPARAM(40, 180));
    REQUIRE(sb.ItemLabel(0) == label0Before);

    SendMessageW(sb.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(40, 60));
    SendMessageW(sb.Handle(), WM_CANCELMODE, 0, 0);
    REQUIRE(GetCapture() != sb.Handle());
    REQUIRE(sb.ItemLabel(0) == label0Before);

    DestroyWindow(otherWnd);
}

// ── Audit #12, #13, #20: Nullable DirectWrite, Icon overflow/RAII, Overflow submenu cleanup ──

TEST_CASE("Audit #12, #13, #20: DirectWrite null guards, icon layout/RAII, and submenu cleanup", "[ui][safety]") {
    ScopedSafetyUi env;
    uitest::HiddenHost host(L"ResoluteSafetyAudit121320Host");
    REQUIRE(host.ready);

    // 1. Audit #12: Sidebar badge painting survives independently failed DWrite factory and failed text format.
    rui::Sidebar sb;
    sb.Create(host.hwnd, GetModuleHandleW(nullptr), 6401);
    sb.UpdateDpi(96);
    sb.Resize(0, 0, 200, 300);
    sb.SetBadge(0, 42);
    rui::AnimationManager::Instance().Flush();
    auto rt = CreateOffscreenTarget(200, 300);
    REQUIRE(rt != nullptr);

    rui::Sidebar::SetBadgeDWriteHooksForTest([]() -> IDWriteFactory* { return nullptr; }, nullptr);
    REQUIRE(sb.RenderTo(rt.Get()));

    rui::Sidebar::SetBadgeDWriteHooksForTest(nullptr, [](int) -> ComPtr<IDWriteTextFormat> { return nullptr; });
    REQUIRE(sb.RenderTo(rt.Get()));
    rui::Sidebar::SetBadgeDWriteHooksForTest(nullptr, nullptr);

    // 2. Audit #13: ComputeIconBufferLayout arithmetic boundaries + RAII cleanup on GetDIBits / alloc failure.
    size_t pixels = 0, bytes = 0;
    UINT32 pitch = 0;
    REQUIRE_FALSE(rui::ListView::ComputeIconBufferLayout(0, 16, pixels, bytes, pitch));
    REQUIRE_FALSE(rui::ListView::ComputeIconBufferLayout(-4, 16, pixels, bytes, pitch));
    REQUIRE_FALSE(rui::ListView::ComputeIconBufferLayout(INT_MAX, INT_MAX, pixels, bytes, pitch));
    REQUIRE_FALSE(rui::ListView::ComputeIconBufferLayout(20000, 20000, pixels, bytes, pitch));
    REQUIRE(rui::ListView::ComputeIconBufferLayout(32, 32, pixels, bytes, pitch));
    REQUIRE(pixels == 1024u);
    REQUIRE(bytes == 4096u);
    REQUIRE(pitch == 128u);

    HICON icon = CreateSimpleColorIcon();
    REQUIRE(icon != nullptr);
    rui::ListView lv;
    lv.Create(host.hwnd, GetModuleHandleW(nullptr), 6402);
    lv.Resize(0, 0, 200, 200);
    lv.SetViewMode(rui::ViewMode::LargeIcons);
    rui::ListItem iconItem;
    iconItem.cells = {L"Item"};
    iconItem.icon  = icon;
    lv.SetItemCount(1);
    lv.SetItemProvider([&](int) -> const rui::ListItem& { return iconItem; });

    rui::ListView::IconConvertTestHooks hooks{};
    hooks.failGetDIBits = true;
    rui::ListView::SetIconConvertTestHooks(&hooks);
    REQUIRE(lv.RenderTo(rt.Get()));
    REQUIRE(hooks.dcReleaseCount == 1);
    REQUIRE(hooks.bmpDeleteCount == 2);

    hooks = {};
    hooks.throwOnAlloc = true;
    rui::ListView::SetIconConvertTestHooks(&hooks);
    REQUIRE(lv.RenderTo(rt.Get()));
    REQUIRE(hooks.dcReleaseCount == 1);
    REQUIRE(hooks.bmpDeleteCount == 2);
    rui::ListView::SetIconConvertTestHooks(nullptr);
    DestroyIcon(icon);

    // 3. Audit #20: Toolbar::BuildOverflowMenu destroys unattached submenu on failed AppendMenuW.
    rui::Toolbar tb;
    tb.Create(host.hwnd, GetModuleHandleW(nullptr), 6403);
    tb.Resize(0, 0, 120, 44);
    auto tbRt = CreateOffscreenTarget(120, 44);
    REQUIRE(tbRt != nullptr);
    REQUIRE(tb.RenderTo(tbRt.Get()));

    rui::Toolbar::OverflowMenuTestHooks ovHooks{};
    ovHooks.failPopupAppend = true;
    rui::Toolbar::SetOverflowMenuTestHooks(&ovHooks);
    HMENU failedMenu = tb.BuildOverflowMenu();
    REQUIRE(failedMenu != nullptr);
    REQUIRE(ovHooks.submenuDestroyCount == 1);
    DestroyMenu(failedMenu);

    ovHooks = {};
    rui::Toolbar::SetOverflowMenuTestHooks(&ovHooks);
    HMENU okMenu = tb.BuildOverflowMenu();
    REQUIRE(okMenu != nullptr);
    REQUIRE(ovHooks.submenuDestroyCount == 0);
    DestroyMenu(okMenu);
    rui::Toolbar::SetOverflowMenuTestHooks(nullptr);
}

// ── Audit #10, #21, #22: AnimationManager UI-thread affinity, in-callback Count, invalid inputs ──

TEST_CASE("Audit #10, #21, #22: AnimationManager thread affinity, in-callback queries, and input validation",
          "[ui][safety]") {
    ScopedSafetyUi env;
    uitest::HiddenHost host(L"ResoluteSafetyAuditAnimHost");
    REQUIRE(host.ready);

    auto& mgr = rui::AnimationManager::Instance();
    mgr.Start(host.hwnd);
    REQUIRE(mgr.UiThreadId() == GetCurrentThreadId());

    // Audit #10: Wrong-thread mutations are deterministically refused without mutating state.
    const DWORD uiTid = GetCurrentThreadId();
    DWORD callbackTid = 0;
    const uint32_t uiId = mgr.Animate(
        0.0f, 1.0f, 100.0f, rui::ease::Linear,
        [&](float, const rui::Animation&) { callbackTid = GetCurrentThreadId(); });
    REQUIRE(uiId != 0);
    REQUIRE(mgr.Count() == 1);

    uint32_t workerAddId = 999;
    std::thread worker([&]() {
        workerAddId = mgr.Animate(0.0f, 1.0f, 50.0f, rui::ease::Linear, [](float, const rui::Animation&) {});
        mgr.Cancel(uiId);
        mgr.CancelAll();
        mgr.Flush();
        mgr.Stop();
    });
    worker.join();
    REQUIRE(workerAddId == 0);
    REQUIRE(mgr.WrongThreadRejectCount() >= 5);
    REQUIRE(mgr.Count() == 1);
    mgr.Flush();
    REQUIRE(callbackTid == uiTid);
    REQUIRE(mgr.Count() == 0);

    // Audit #21: Accurate in-callback Count(), IsAnimating(), and nested Flush() without re-invoking callbacks.
    int countInUpdate   = -1;
    int countInComplete = -1;
    int nestedFlushRet  = -1;
    bool animatingInUpdate = false;
    int secondUpdateCalls  = 0;

    uint32_t secondId = 0;
    mgr.Animate(
        0.0f, 1.0f, 10.0f, rui::ease::Linear,
        [&](float, const rui::Animation&) {
            // Current anim is finished (dt=1e9 in Flush), second sibling is still unstepped -> Count() == 1.
            countInUpdate     = mgr.Count();
            animatingInUpdate = mgr.IsAnimating();
            nestedFlushRet    = mgr.Flush();
        },
        [&]() {
            countInComplete = mgr.Count();
        });
    secondId = mgr.Animate(
        0.0f, 1.0f, 10.0f, rui::ease::Linear,
        [&](float, const rui::Animation&) { ++secondUpdateCalls; });
    REQUIRE(secondId != 0);
    mgr.Flush();
    REQUIRE(countInUpdate == 1);
    REQUIRE(animatingInUpdate);
    REQUIRE(nestedFlushRet == 1);
    REQUIRE(countInComplete == 1);
    REQUIRE(secondUpdateCalls == 1);
    REQUIRE(mgr.Count() == 0);
    REQUIRE_FALSE(mgr.IsAnimating());

    // Audit #21b: CancelAll() + Add() inside onUpdate -> Count() reports 1 and replacement survives!
    int countAfterReplace = -1;
    int replacementRan    = 0;
    mgr.Animate(
        0.0f, 1.0f, 10.0f, rui::ease::Linear,
        [&](float, const rui::Animation&) {
            mgr.CancelAll();
            mgr.Animate(0.0f, 1.0f, 10.0f, rui::ease::Linear,
                        [&](float, const rui::Animation&) { ++replacementRan; });
            countAfterReplace = mgr.Count();
        });
    mgr.Flush();
    REQUIRE(countAfterReplace == 1);
    REQUIRE(replacementRan == 1);
    REQUIRE(mgr.Count() == 0);

    // Audit #10b: Stop() inside a callback releases UI-thread affinity after the frame finishes
    // so a replacement thread can subsequently bind and run animations.
    mgr.Animate(
        0.0f, 1.0f, 10.0f, rui::ease::Linear,
        [&](float, const rui::Animation&) { mgr.Stop(); });
    mgr.Flush();
    REQUIRE(mgr.UiThreadId() == 0);
    uint32_t newThreadAnimId = 0;
    std::thread newUiThread([&]() {
        newThreadAnimId = mgr.Animate(0.0f, 1.0f, 10.0f, rui::ease::Linear, [](float, const rui::Animation&) {});
        mgr.Flush();
        mgr.Stop();
    });
    newUiThread.join();
    REQUIRE(newThreadAnimId != 0);
    REQUIRE(mgr.UiThreadId() == 0);
    mgr.Start(host.hwnd);

    // Audit #22: Zero/negative duration, negative delay/dt, and null easing pointer complete cleanly.
    rui::Animation zeroAnim;
    zeroAnim.from     = 10.0f;
    zeroAnim.to       = 50.0f;
    zeroAnim.duration = 0.0f;
    zeroAnim.delay    = -5.0f;
    zeroAnim.easing   = nullptr;
    REQUIRE(zeroAnim.Step(-1.0f));
    REQUIRE(zeroAnim.finished);
    REQUIRE(zeroAnim.progress == 1.0f);
    REQUIRE(zeroAnim.current == 50.0f);

    int negUpdateCount   = 0;
    int negCompleteCount = 0;
    float negFinalVal    = 0.0f;
    mgr.Animate(
        5.0f, 25.0f, -20.0f, nullptr,
        [&](float v, const rui::Animation&) {
            ++negUpdateCount;
            negFinalVal = v;
        },
        [&]() { ++negCompleteCount; },
        -10.0f);
    mgr.Flush();
    REQUIRE(negUpdateCount == 1);
    REQUIRE(negCompleteCount == 1);
    REQUIRE(negFinalVal == 25.0f);
    REQUIRE(mgr.Count() == 0);
}

} // namespace
