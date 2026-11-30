// The fenced headful cases for the UI library and focus guard. D00 T02 §10, D00 T01 §3.
//
// Each case here needs the desktop: a modal popup that takes the foreground,
// the toolbar's overflow menu, or the adopted-window flasher probe. They carry
// `[headful]`, which the default test presets exclude, open with the fence's
// gate, and declare where their windows go in a `[place:...]` tag the focus
// guard checks. tests/focus-audit.md gives each one's placement reason.

#include <catch2/catch_test_macros.hpp>

#include <resolute/controls/popupmenu.h>
#include <resolute/controls/toolbar.h>
#include <resolute/dpi.h>

#include "fence.h"
#include "focus_guard.h"
#include "headful_helpers.h"
#include "ui_host.h"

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
