// The fenced headful cases for the UI library and focus guard. D00 T02 §10, D00 T01 §3.
//
// Each case here needs the desktop: a modal popup that takes the foreground,
// the toolbar's overflow menu, or the adopted-window flasher probe. They carry
// `[headful]`, which the default test presets exclude, open with the fence's
// gate, and declare where their windows go in a `[place:...]` tag the focus
// guard checks. tests/focus-audit.md gives each one's placement reason.

#include <catch2/catch_test_macros.hpp>

#include <resolute/controls/chart.h>
#include <resolute/controls/popupmenu.h>
#include <resolute/controls/toolbar.h>
#include <resolute/dpi.h>
#include <resolute/theme.h>

#include "fence.h"
#include "focus_guard.h"
#include "headful_helpers.h"
#include "ui_host.h"

#include <oleauto.h>
#include <uiautomation.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

namespace {

// What the driving timer does once the popup or menu it waits for exists.
struct Script {
    WPARAM keys[4]  = {};
    int    keyCount = 0;
    HWND   destroy  = nullptr;  // tear this window down instead
    int    ticks    = 0;
    bool   acted    = false;
};
Script g_script;

// This process's visible window of class `cls`, never one another process
// has open.
HWND OwnWindow(const wchar_t* cls) {
    static const wchar_t* wanted = nullptr;
    static HWND           found  = nullptr;
    wanted = cls;
    found  = nullptr;
    EnumWindows(
        [](HWND hwnd, LPARAM) -> BOOL {
            DWORD owner = 0;
            GetWindowThreadProcessId(hwnd, &owner);
            wchar_t name[64] = {};
            GetClassNameW(hwnd, name, 64);
            if (owner != GetCurrentProcessId() || std::wstring(name) != wanted || !IsWindowVisible(hwnd)) return TRUE;
            found = hwnd;
            return FALSE;
        },
        0);
    return found;
}

// A thread timer, dispatched by whichever modal loop is running: it waits
// for the popup, then plays the script into it. It gives up after 5 s so a
// popup that never appears fails the case instead of waiting for ctest.
void CALLBACK Drive(HWND, UINT, UINT_PTR id, DWORD) {
    HWND popup = OwnWindow(L"ResolutePopupMenu");
    if (fence::InputResumed() && popup) {
        PostMessageW(popup, WM_KEYDOWN, VK_ESCAPE, 0);  // the operator is back: stand down
        KillTimer(nullptr, id);
        return;
    }
    if (!popup) {
        if (++g_script.ticks > 100) {
            KillTimer(nullptr, id);
            PostQuitMessage(9);
        }
        return;
    }
    KillTimer(nullptr, id);
    g_script.acted = true;
    if (g_script.destroy) {
        DestroyWindow(g_script.destroy);
        return;
    }
    for (int i = 0; i < g_script.keyCount; ++i) PostMessageW(popup, WM_KEYDOWN, g_script.keys[i], 0);
}

const rui::DropdownChoice kChoices[] = {
    {4101, L"First", nullptr},
    {4102, L"Second", nullptr},
    {4103, L"Third", nullptr},
};

std::vector<WORD> g_toolbarCommands;

LRESULT CALLBACK ToolbarHost(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_COMMAND) g_toolbarCommands.push_back(LOWORD(wp));
    return DefWindowProcW(hwnd, msg, wp, lp);
}

POINT OnPrimary() {
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi);
    return POINT{mi.rcWork.left + 200, mi.rcWork.top + 200};
}

WORD ShowScripted(HWND owner, Script script) {
    g_script = script;
    SetTimer(nullptr, 0, 50, Drive);
    const WORD chosen = rui::PopupMenu::Show(owner, OnPrimary(), kChoices, 3, 96);
    // A quit the driver posted when the popup never came is not the suite's.
    MSG msg;
    PeekMessageW(&msg, nullptr, WM_QUIT, WM_QUIT, PM_REMOVE);
    return chosen;
}

}  // namespace

TEST_CASE("The popup menu returns the command the keyboard chooses", "[ui][headful][place:primary]") {
    RESOLUTE_HEADFUL_GATE();
    uitest::HiddenHost host(L"ResoluteHeadfulHost");
    REQUIRE(host.ready);
    Script s;
    s.keys[0]  = VK_DOWN;  // First
    s.keys[1]  = VK_DOWN;  // Second
    s.keys[2]  = VK_RETURN;
    s.keyCount = 3;
    const WORD chosen = ShowScripted(host.hwnd, s);
    RESOLUTE_HEADFUL_CHECK_INPUT();
    REQUIRE(g_script.acted);
    CHECK(chosen == 4102);
    CHECK(OwnWindow(L"ResolutePopupMenu") == nullptr);
}

TEST_CASE("The popup menu dismissed with Escape returns no command", "[ui][headful][place:primary]") {
    RESOLUTE_HEADFUL_GATE();
    uitest::HiddenHost host(L"ResoluteHeadfulHost");
    REQUIRE(host.ready);
    Script s;
    s.keys[0]  = VK_DOWN;
    s.keys[1]  = VK_ESCAPE;
    s.keyCount = 2;
    const WORD chosen = ShowScripted(host.hwnd, s);
    RESOLUTE_HEADFUL_CHECK_INPUT();
    REQUIRE(g_script.acted);
    CHECK(chosen == 0);
    CHECK(OwnWindow(L"ResolutePopupMenu") == nullptr);
}

TEST_CASE("The popup menu ends when its owner is torn down under it", "[ui][headful][place:primary]") {
    // Before D00 T02 §10 the popup's loop waited for a message that never
    // came once its window died with its owner, which hung the caller.
    RESOLUTE_HEADFUL_GATE();
    HWND owner = CreateWindowExW(0, L"STATIC", L"owner", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr,
                                 GetModuleHandleW(nullptr), nullptr);
    REQUIRE(owner != nullptr);
    struct DestroyOnExit {
        HWND hwnd;
        ~DestroyOnExit() {
            if (IsWindow(hwnd)) DestroyWindow(hwnd);
        }
    } cleanup{owner};
    Script s;
    s.destroy = owner;
    const WORD chosen = ShowScripted(owner, s);
    RESOLUTE_HEADFUL_CHECK_INPUT();
    REQUIRE(g_script.acted);
    CHECK(chosen == 0);
    CHECK_FALSE(IsWindow(owner));
    CHECK(OwnWindow(L"ResolutePopupMenu") == nullptr);
}

TEST_CASE("The toolbar's overflow button offers the hidden commands", "[ui][headful][place:primary]") {
    // Through the real button and its modal menu: the narrow toolbar's
    // overflow button opens the system menu, and choosing Refresh in it
    // reaches the parent as exactly that command.
    RESOLUTE_HEADFUL_GATE();
    g_toolbarCommands.clear();
    uitest::HiddenHost host(L"ResoluteHeadfulToolbarHost", ToolbarHost);
    REQUIRE(host.ready);
    EnableWindow(host.hwnd, TRUE);
    rui::Toolbar tb;
    tb.Create(host.hwnd, GetModuleHandleW(nullptr), 401);
    tb.UpdateDpi(96);
    const int w = rui::Dpi::Scale(140, 96), h = tb.ScaledHeight();
    tb.Resize(0, 0, w, h);
    UpdateWindow(tb.Handle());
    SendMessageW(tb.Handle(), WM_PAINT, 0, 0);  // layout runs in paint

    HMENU expect = tb.BuildOverflowMenu();
    REQUIRE(expect != nullptr);
    int  downs = 0;
    bool found = false;
    for (int i = 0; i < GetMenuItemCount(expect) && !found; ++i) {
        if (GetMenuState(expect, static_cast<UINT>(i), MF_BYPOSITION) & MF_SEPARATOR) continue;
        ++downs;
        found = GetMenuItemID(expect, i) == rui::IDC_TB_REFRESH;
    }
    DestroyMenu(expect);
    REQUIRE(found);

    std::atomic<bool> acted{false};
    std::thread driver([&] {
        for (int tick = 0; tick < 100; ++tick) {
            HWND menu = OwnWindow(L"#32768");
            if (!menu) {
                Sleep(50);
                continue;
            }
            if (fence::InputResumed()) {
                PostMessageW(menu, WM_KEYDOWN, VK_ESCAPE, 0);
                return;
            }
            for (int i = 0; i < downs; ++i) PostMessageW(menu, WM_KEYDOWN, VK_DOWN, 0);
            PostMessageW(menu, WM_KEYDOWN, VK_RETURN, 0);
            acted = true;
            return;
        }
    });
    const D2D1_RECT_F button = tb.OverflowRect(static_cast<float>(w));
    const int         x      = static_cast<int>((button.left + button.right) / 2.0f);
    const int         y      = static_cast<int>((button.top + button.bottom) / 2.0f);
    SendMessageW(tb.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, y));
    SendMessageW(tb.Handle(), WM_LBUTTONUP, 0, MAKELPARAM(x, y));
    driver.join();
    RESOLUTE_HEADFUL_CHECK_INPUT();
    REQUIRE(acted);
    CHECK(g_toolbarCommands == std::vector<WORD>{rui::IDC_TB_REFRESH});
    CHECK(OwnWindow(L"#32768") == nullptr);
    DestroyWindow(tb.Handle());
}

TEST_CASE("An adopted window is placed where it was shown, not where it moved", "[ui][headful][place:primary]") {
    // The flasher shows a window on the primary monitor and moves it to the
    // other one at once. The guard's in-context hook in the adopted process
    // must record the primary, where it was shown.
    RESOLUTE_HEADFUL_GATE();
    focusguard::Drain();
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    headful::Child flasher;
    std::wstring   cmd = L"\"" + std::filesystem::path(RESOLUTE_FLASHER).wstring() + L"\"";
    REQUIRE(headful::StartInJob(cmd, si, flasher.pi));
    REQUIRE(focusguard::AdoptProcess(flasher.pi.dwProcessId));
    ResumeThread(flasher.pi.hThread);
    const bool done =
        headful::WaitOrStandDown([&] { return WaitForSingleObject(flasher.pi.hProcess, 0) == WAIT_OBJECT_0; }, 10000);
    RESOLUTE_HEADFUL_CHECK_INPUT();
    REQUIRE(done);
    DWORD rc = 1;
    GetExitCodeProcess(flasher.pi.hProcess, &rc);
    if (rc == 2) {
        std::printf("SKIP \"%s\" hardware absent: one monitor, nowhere to move to; re-probed each night\n",
                    Catch::getResultCapture().getCurrentTestName().c_str());
        std::fflush(stdout);
        SKIP("hardware absent: one monitor");
    }
    MONITORINFOEXW primary{};
    primary.cbSize = sizeof(primary);
    GetMonitorInfoW(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY), &primary);
    const auto events = focusguard::Drain();
    bool       shownOnPrimary = false;
    for (const auto& e : events)
        if (e.kind == focusguard::Event::Kind::Shown && e.window.cls == L"ResoluteFlasher")
            shownOnPrimary = shownOnPrimary || e.window.monitor == primary.szDevice;
    CHECK(shownOnPrimary);
    const UINT     primaryDpi = focusguard::MonitorDpi(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY));
    const HMONITOR other      = focusguard::MonitorWithDpi(primaryDpi == 96 ? 144 : 96);
    if (!other) {
        std::printf("SKIP \"%s\" hardware absent: no monitor at a second DPI to declare; re-probed each night\n",
                    Catch::getResultCapture().getCurrentTestName().c_str());
        std::fflush(stdout);
        SKIP("hardware absent: no monitor at a second DPI");
    }
    {
        const std::string place = "place:dpi" + std::to_string(focusguard::MonitorDpi(other));
        const std::string name  = Catch::getResultCapture().getCurrentTestName();
        const auto        lines = focusguard::Check(name, true, place, {}, events, {}, nullptr);
        CAPTURE(place);
        CHECK(std::any_of(lines.begin(), lines.end(), [&](const std::string& l) {
            return l.find("FOCUS-VIOLATION " + name + ": a window is not where [" + place + "] declares") == 0 &&
                   l.find("class=ResoluteFlasher") != std::string::npos;
        }));
    }
}

TEST_CASE("Chart UIA child SetFocus selects target series and updates focus",
          "[ui][chart][headful][place:primary]") {
    RESOLUTE_HEADFUL_GATE();

    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    struct ScopedCoUninit {
        bool active;
        ~ScopedCoUninit() {
            if (active) CoUninitialize();
        }
    } coGuard{coHr == S_OK || coHr == S_FALSE};
    REQUIRE((SUCCEEDED(coHr) || coHr == RPC_E_CHANGED_MODE));
    REQUIRE(uitest::EnsureUi());
    rui::Theme::Init();

    const POINT pos = OnPrimary();
    WNDCLASSW wc{};
    wc.lpfnWndProc   = DefWindowProcW;
    wc.hInstance     = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"ResoluteChartHeadfulHost";
    RegisterClassW(&wc);
    HWND host = CreateWindowExW(0, L"ResoluteChartHeadfulHost", L"ResoluteChartHeadfulHost",
                                WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN,
                                pos.x, pos.y, 440, 260, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    REQUIRE(host != nullptr);
    SetForegroundWindow(host);
    struct DestroyOnExit {
        HWND hwnd;
        ~DestroyOnExit() {
            if (IsWindow(hwnd)) DestroyWindow(hwnd);
        }
    } hostGuard{host};

    rui::Chart chart;
    chart.Create(host, GetModuleHandleW(nullptr), 4101);
    REQUIRE(chart.Handle() != nullptr);
    chart.UpdateDpi(96);
    chart.Resize(0, 0, 440, 260);
    chart.SetTitle(L"Memory");
    chart.SetUnit(L"MB");
    constexpr int64_t kT0 = 1781524800000LL;
    chart.SetVisibleTimeRange(kT0, kT0 + 60000);
    chart.SetValueRange(0.0, 100.0);

    rui::ChartSeries s0;
    s0.name   = L"Working Set";
    s0.unit   = L"MB";
    s0.style  = rui::ChartSeriesStyle::FilledArea;
    s0.role   = rui::ChartSeriesRole::Accent;
    s0.points = {{kT0, 25.0}, {kT0 + 60000, 65.0}};

    rui::ChartSeries s1;
    s1.name   = L"Commit Size";
    s1.unit   = L"MB";
    s1.style  = rui::ChartSeriesStyle::Line;
    s1.role   = rui::ChartSeriesRole::Info;
    s1.points = {{kT0, 40.0}, {kT0 + 60000, 80.0}};

    chart.AddSeries(s0);
    chart.AddSeries(s1);
    chart.FocusSeries(0);
    REQUIRE(chart.FocusedSeriesIndex() == 0);

    // UIA client calls must run on a separate MTA thread while the UI thread pumps
    // messages so UIAutomationCore can re-enter WM_GETOBJECT and GetFocus without
    // deadlocking on the same STA thread.
    struct UiaOutcome {
        HRESULT          coHr               = E_FAIL;
        HRESULT          createHr           = E_FAIL;
        HRESULT          rootHr             = E_FAIL;
        HRESULT          valPatHr           = E_FAIL;
        HRESULT          beforeValHr        = E_FAIL;
        std::wstring     beforeVal;
        HRESULT          walkerHr           = E_FAIL;
        HRESULT          firstChildHr       = E_FAIL;
        HRESULT          secondChildHr      = E_FAIL;
        HRESULT          secondRidHr        = E_FAIL;
        std::vector<int> secondChildRid;
        HRESULT          setFocusHr         = E_FAIL;
        HRESULT          firstChildFocusHr  = E_FAIL;
        BOOL             firstChildHasFocus = TRUE;
        HRESULT          childFocusHr       = E_FAIL;
        BOOL             childHasFocus      = FALSE;
        HRESULT          afterValHr         = E_FAIL;
        std::wstring     afterVal;
        HRESULT          getFocusedHr       = E_FAIL;
        std::wstring     focusedName;
        HRESULT          compareHr          = E_FAIL;
        BOOL             sameElement        = FALSE;
        HWND             fgAfter            = nullptr;
        HWND             focusAfter         = nullptr;
    } out;

    const HWND chartHwnd = chart.Handle();
    std::atomic<bool> uiaDone{false};
    std::thread uiaThread([&] {
        // Declared first so it signals completion only after every COM pointer
        // and the MTA apartment guard have been destroyed on any exit path.
        struct SignalDone {
            std::atomic<bool>& flag;
            ~SignalDone() { flag = true; }
        } doneGuard{uiaDone};

        using Microsoft::WRL::ComPtr;
        out.coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        struct ScopedMtaUninit {
            bool active;
            ~ScopedMtaUninit() {
                if (active) CoUninitialize();
            }
        } mtaGuard{out.coHr == S_OK || out.coHr == S_FALSE};

        ComPtr<IUIAutomation> uia;
        out.createHr = CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia));
        if (FAILED(out.createHr) || !uia) return;

        ComPtr<IUIAutomationElement> root;
        out.rootHr = uia->ElementFromHandle(chartHwnd, &root);
        if (FAILED(out.rootHr) || !root) return;

        ComPtr<IUIAutomationValuePattern> rootVal;
        out.valPatHr = root->GetCurrentPatternAs(UIA_ValuePatternId, IID_PPV_ARGS(&rootVal));
        if (FAILED(out.valPatHr) || !rootVal) return;

        BSTR beforeBstr = nullptr;
        out.beforeValHr = rootVal->get_CurrentValue(&beforeBstr);
        if (SUCCEEDED(out.beforeValHr) && beforeBstr) {
            out.beforeVal = beforeBstr;
            SysFreeString(beforeBstr);
        }

        ComPtr<IUIAutomationTreeWalker> walker;
        out.walkerHr = uia->get_ControlViewWalker(&walker);
        if (FAILED(out.walkerHr) || !walker) return;

        ComPtr<IUIAutomationElement> firstChild;
        out.firstChildHr = walker->GetFirstChildElement(root.Get(), &firstChild);
        if (FAILED(out.firstChildHr) || !firstChild) return;

        ComPtr<IUIAutomationElement> secondChild;
        out.secondChildHr = walker->GetNextSiblingElement(firstChild.Get(), &secondChild);
        if (FAILED(out.secondChildHr) || !secondChild) return;

        SAFEARRAY* ridPsa = nullptr;
        out.secondRidHr = secondChild->GetRuntimeId(&ridPsa);
        if (SUCCEEDED(out.secondRidHr) && ridPsa) {
            LONG lb = 0, ub = -1;
            if (SUCCEEDED(SafeArrayGetLBound(ridPsa, 1, &lb)) &&
                SUCCEEDED(SafeArrayGetUBound(ridPsa, 1, &ub))) {
                for (LONG i = lb; i <= ub; ++i) {
                    int v = 0;
                    if (SUCCEEDED(SafeArrayGetElement(ridPsa, &i, &v))) {
                        out.secondChildRid.push_back(v);
                    }
                }
            }
            SafeArrayDestroy(ridPsa);
        }

        out.setFocusHr = secondChild->SetFocus();
        if (FAILED(out.setFocusHr)) return;

        out.firstChildFocusHr = firstChild->get_CurrentHasKeyboardFocus(&out.firstChildHasFocus);
        out.childFocusHr      = secondChild->get_CurrentHasKeyboardFocus(&out.childHasFocus);
        out.fgAfter           = GetForegroundWindow();

        BSTR afterBstr = nullptr;
        out.afterValHr = rootVal->get_CurrentValue(&afterBstr);
        if (SUCCEEDED(out.afterValHr) && afterBstr) {
            out.afterVal = afterBstr;
            SysFreeString(afterBstr);
        }

        ComPtr<IUIAutomationElement> focused;
        out.getFocusedHr = uia->GetFocusedElement(&focused);
        if (SUCCEEDED(out.getFocusedHr) && focused) {
            BSTR focusedNameBstr = nullptr;
            if (SUCCEEDED(focused->get_CurrentName(&focusedNameBstr)) && focusedNameBstr) {
                out.focusedName = focusedNameBstr;
                SysFreeString(focusedNameBstr);
            }
            out.compareHr = uia->CompareElements(focused.Get(), secondChild.Get(), &out.sameElement);
        }
    });

    while (!uiaDone.load()) {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(2);
    }
    uiaThread.join();
    out.focusAfter = GetFocus();

    // Unconditionally verify ChartUiaProvider::GetFocus() returns the exact secondChild
    // fragment (name, focus flag, and runtime ID) even on a locked desktop where Windows
    // denies global foreground activation.
    std::wstring     fragName;
    std::vector<int> fragRid;
    bool             fragHasFocus = false;
    REQUIRE(chart.QueryUiaFocusedElement(fragName, fragRid, fragHasFocus));

    RESOLUTE_HEADFUL_CHECK_INPUT();

    REQUIRE(SUCCEEDED(out.coHr));
    REQUIRE(SUCCEEDED(out.createHr));
    REQUIRE(SUCCEEDED(out.rootHr));
    REQUIRE(SUCCEEDED(out.valPatHr));
    REQUIRE(SUCCEEDED(out.beforeValHr));
    REQUIRE(out.beforeVal.find(L"Working Set") != std::wstring::npos);
    REQUIRE(out.beforeVal.find(L"Commit Size") == std::wstring::npos);
    REQUIRE(SUCCEEDED(out.walkerHr));
    REQUIRE(SUCCEEDED(out.firstChildHr));
    REQUIRE(SUCCEEDED(out.secondChildHr));
    REQUIRE(SUCCEEDED(out.secondRidHr));
    REQUIRE_FALSE(out.secondChildRid.empty());
    REQUIRE(SUCCEEDED(out.setFocusHr));
    REQUIRE(chart.FocusedSeriesIndex() == 1);
    REQUIRE(out.focusAfter == chartHwnd);
    REQUIRE(SUCCEEDED(out.firstChildFocusHr));
    REQUIRE(out.firstChildHasFocus == FALSE);
    REQUIRE(SUCCEEDED(out.childFocusHr));
    REQUIRE(out.childHasFocus == TRUE);
    REQUIRE(fragName == L"Commit Size (MB)");
    REQUIRE(fragHasFocus);
    REQUIRE(fragRid == std::vector<int>{UiaAppendRuntimeId, 2});
    REQUIRE(out.secondChildRid.back() == 2);
    REQUIRE(SUCCEEDED(out.afterValHr));
    REQUIRE(out.afterVal.find(L"Commit Size") != std::wstring::npos);
    // Global UIA GetFocusedElement queries the OS foreground window; when the desktop
    // is unlocked and our host holds foreground, assert CompareElements directly.
    if (out.fgAfter == host) {
        REQUIRE(SUCCEEDED(out.getFocusedHr));
        INFO("GetFocusedElement name: " << std::string(out.focusedName.begin(), out.focusedName.end()));
        REQUIRE(SUCCEEDED(out.compareHr));
        REQUIRE(out.sameElement != FALSE);
    }
}

TEST_CASE("Toolbar tooltip shows without activating on a visible host",
          "[ui][headful][place:primary]") {
    RESOLUTE_HEADFUL_GATE();
    REQUIRE(uitest::EnsureUi());
    rui::Theme::Init();

    const POINT pos = OnPrimary();
    WNDCLASSW wc{};
    wc.lpfnWndProc   = DefWindowProcW;
    wc.hInstance     = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"ResoluteToolbarTipHeadfulHost";
    RegisterClassW(&wc);
    HWND host = CreateWindowExW(0, L"ResoluteToolbarTipHeadfulHost", L"ResoluteToolbarTipHeadfulHost",
                                WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN,
                                pos.x, pos.y, 320, 120, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    REQUIRE(host != nullptr);
    struct DestroyOnExit {
        HWND hwnd;
        ~DestroyOnExit() {
            if (IsWindow(hwnd)) DestroyWindow(hwnd);
        }
    } hostGuard{host};

    rui::Toolbar tb;
    tb.Create(host, GetModuleHandleW(nullptr), 4102);
    REQUIRE(tb.Handle() != nullptr);
    tb.UpdateDpi(96);
    tb.Resize(0, 0, 220, tb.ScaledHeight());
    SetFocus(tb.Handle());

    SendMessageW(tb.Handle(), WM_MOUSEMOVE, 0, MAKELPARAM(18, 20));
    const UINT_PTR tid = tb.PendingTooltipTimerId();
    REQUIRE(tid != 0);
    SendMessageW(tb.Handle(), WM_TIMER, tid, 0);
    REQUIRE(tb.IsTooltipVisible());
    REQUIRE(IsWindowVisible(tb.TooltipHandle()) != FALSE);
    REQUIRE(tb.ActiveTooltipText() == L"View Mode");
    REQUIRE(GetFocus() != tb.TooltipHandle());

    SendMessageW(tb.Handle(), WM_MOUSELEAVE, 0, 0);
    REQUIRE_FALSE(tb.IsTooltipVisible());
    REQUIRE(tb.ActiveTooltipText().empty());
    RESOLUTE_HEADFUL_CHECK_INPUT();
}
