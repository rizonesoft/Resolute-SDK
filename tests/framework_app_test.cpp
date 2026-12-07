// Tests for the framework application shell, lifecycle, and ToolDescriptor (D05 T01 s1).

#include <catch2/catch_test_macros.hpp>

#include <resolute/framework/app.h>
#include <resolute/framework/tool_descriptor.h>

#include <windows.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

rui::fw::ToolDescriptor MakeValidDescriptor() {
    return rui::fw::ToolDescriptor{
        .displayName = L"Complete Internet Repair",
        .shortName = L"ComIntRep",
        .version = L"11.2.3.6400",
        .productUrl = L"https://rizonesoft.com/downloads/complete-internet-repair/",
        .updateShortName = L"comintrep",
        .iconId = L"globe",
        .purpose = L"Repair common internet and network problems.",
        .minWindowsVersion = rui::fw::WindowsVersion{10, 0, 17763},
    };
}

HWND MakeDummyHandle() {
    return reinterpret_cast<HWND>(static_cast<uintptr_t>(1));
}

// Thread-scoped WH_CBT hook that records every window created on the current
// thread at creation time, catching even transient windows created and
// destroyed within a single lifecycle callback.
thread_local std::vector<std::wstring>* g_cbtTitles = nullptr;

LRESULT CALLBACK CbtCreateHookProc(int code, WPARAM wp, LPARAM lp) {
    if (code == HCBT_CREATEWND && g_cbtTitles != nullptr) {
        auto* cw = reinterpret_cast<CBT_CREATEWNDW*>(lp);
        if (cw && cw->lpcs && cw->lpcs->lpszName && !IS_INTRESOURCE(cw->lpcs->lpszName)) {
            g_cbtTitles->emplace_back(cw->lpcs->lpszName);
        } else {
            g_cbtTitles->emplace_back(L"");
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

struct CbtCreateRecorder {
    std::vector<std::wstring> titles;
    HHOOK hook = nullptr;

    CbtCreateRecorder() {
        g_cbtTitles = &titles;
        hook = SetWindowsHookExW(WH_CBT, CbtCreateHookProc, nullptr, GetCurrentThreadId());
    }
    ~CbtCreateRecorder() {
        if (hook) UnhookWindowsHookEx(hook);
        g_cbtTitles = nullptr;
    }
};

bool HasSplashOrDonateTitle(const std::vector<std::wstring>& titles) {
    for (const auto& t : titles) {
        std::wstring lower = t;
        for (wchar_t& c : lower) {
            c = static_cast<wchar_t>(towlower(c));
        }
        if (lower.find(L"splash") != std::wstring::npos || lower.find(L"donate") != std::wstring::npos) {
            return true;
        }
    }
    return false;
}

struct TempDirGuard {
    std::filesystem::path dir;
    explicit TempDirGuard(const wchar_t* tag) {
        const auto base = std::filesystem::temp_directory_path();
        dir = base / (std::wstring(L"resolute-fw-test-") + tag + L"-" + std::to_wstring(GetCurrentProcessId()) +
                      L"-" + std::to_wstring(GetTickCount64()));
        std::filesystem::create_directories(dir);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

std::string ReadFileUtf8(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

LRESULT CALLBACK SessionTestWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    auto* app = reinterpret_cast<rui::fw::Application*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    bool handled = false;
    const LRESULT res = rui::fw::Application::HandleSessionMessage(app, msg, wp, lp, handled);
    if (handled) {
        return res;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

TEST_CASE("ToolDescriptor validates required fields and rejects unsafe values", "[framework]") {
    const auto valid = MakeValidDescriptor();
    const auto ok = rui::fw::ValidateToolDescriptor(valid);
    REQUIRE(ok.ok);
    REQUIRE(ok.error.empty());

    SECTION("empty displayName is rejected") {
        auto d = valid;
        d.displayName.clear();
        const auto res = rui::fw::ValidateToolDescriptor(d);
        REQUIRE_FALSE(res.ok);
        REQUIRE(res.error.find(L"displayName") != std::wstring::npos);
    }

    SECTION("unsafe shortName is rejected") {
        auto d = valid;
        d.shortName = L"..\\ComIntRep";
        const auto res = rui::fw::ValidateToolDescriptor(d);
        REQUIRE_FALSE(res.ok);
        REQUIRE(res.error.find(L"shortName") != std::wstring::npos);
    }

    SECTION("empty version is rejected") {
        auto d = valid;
        d.version.clear();
        const auto res = rui::fw::ValidateToolDescriptor(d);
        REQUIRE_FALSE(res.ok);
        REQUIRE(res.error.find(L"version") != std::wstring::npos);
    }

    SECTION("non-https productUrl is rejected") {
        auto d = valid;
        d.productUrl = L"http://rizonesoft.com/downloads/";
        const auto res = rui::fw::ValidateToolDescriptor(d);
        REQUIRE_FALSE(res.ok);
        REQUIRE(res.error.find(L"productUrl") != std::wstring::npos);
    }

    SECTION("unsafe updateShortName is rejected") {
        auto d = valid;
        d.updateShortName = L"com/intrep";
        const auto res = rui::fw::ValidateToolDescriptor(d);
        REQUIRE_FALSE(res.ok);
        REQUIRE(res.error.find(L"updateShortName") != std::wstring::npos);
    }

    SECTION("empty iconId is rejected") {
        auto d = valid;
        d.iconId.clear();
        const auto res = rui::fw::ValidateToolDescriptor(d);
        REQUIRE_FALSE(res.ok);
        REQUIRE(res.error.find(L"iconId") != std::wstring::npos);
    }

    SECTION("zero minWindowsVersion.major is rejected") {
        auto d = valid;
        d.minWindowsVersion.major = 0;
        const auto res = rui::fw::ValidateToolDescriptor(d);
        REQUIRE_FALSE(res.ok);
        REQUIRE(res.error.find(L"minWindowsVersion") != std::wstring::npos);
    }
}

TEST_CASE("Application enforces minimum Windows version boundary before constructing main window", "[framework]") {
    const auto hostVer = rui::fw::QueryHostWindowsVersion();
    REQUIRE(hostVer.major >= 10);

    SECTION("detected version below minWindowsVersion skips main window and raises incompatibility") {
        bool notified = false;
        bool mainWindowConstructed = false;
        rui::fw::WindowsVersion gotRequired{};
        rui::fw::WindowsVersion gotDetected{};

        rui::fw::AppHooks hooks;
        hooks.queryWindowsVersion = []() { return rui::fw::WindowsVersion{10, 0, 17762}; };
        hooks.onUnsupportedWindows = [&](const rui::fw::WindowsVersion& req, const rui::fw::WindowsVersion& det) {
            notified = true;
            gotRequired = req;
            gotDetected = det;
        };
        hooks.constructMainWindow = [&](const rui::fw::ToolDescriptor&, const rui::fw::AppPaths&) -> HWND {
            mainWindowConstructed = true;
            return MakeDummyHandle();
        };

        rui::fw::Application app(MakeValidDescriptor(), std::move(hooks));
        REQUIRE(app.Run() == 3);
        REQUIRE(notified);
        REQUIRE_FALSE(mainWindowConstructed);
        REQUIRE(gotRequired == rui::fw::WindowsVersion{10, 0, 17763});
        REQUIRE(gotDetected == rui::fw::WindowsVersion{10, 0, 17762});
    }

    SECTION("detected version equal to minWindowsVersion proceeds to main window") {
        bool notified = false;
        bool mainWindowConstructed = false;

        rui::fw::AppHooks hooks;
        hooks.queryWindowsVersion = []() { return rui::fw::WindowsVersion{10, 0, 17763}; };
        hooks.onUnsupportedWindows = [&](const rui::fw::WindowsVersion&, const rui::fw::WindowsVersion&) {
            notified = true;
        };
        hooks.constructMainWindow = [&](const rui::fw::ToolDescriptor&, const rui::fw::AppPaths&) -> HWND {
            mainWindowConstructed = true;
            return MakeDummyHandle();
        };
        hooks.runMessageLoop = [](HWND) { return 0; };

        rui::fw::Application app(MakeValidDescriptor(), std::move(hooks));
        REQUIRE(app.Run() == 0);
        REQUIRE_FALSE(notified);
        REQUIRE(mainWindowConstructed);
    }
}

TEST_CASE("Application runs exact startup and shutdown order with no splash, Donate, or artificial delay",
          "[framework]") {
    STATIC_REQUIRE(rui::fw::StartupContract::kShowSplashScreen == false);
    STATIC_REQUIRE(rui::fw::StartupContract::kShowDonateOnClose == false);

    CbtCreateRecorder cbt;
    REQUIRE(cbt.hook != nullptr);

    std::vector<rui::fw::LifecycleStep> observed;
    HWND createdHwnd = nullptr;

    rui::fw::AppHooks hooks;
    hooks.onStep = [&](rui::fw::LifecycleStep step) { observed.push_back(step); };
    hooks.constructMainWindow = [&](const rui::fw::ToolDescriptor& desc, const rui::fw::AppPaths&) -> HWND {
        createdHwnd = CreateWindowExW(0, L"STATIC", desc.displayName.c_str(), 0, 0, 0, 1, 1, HWND_MESSAGE, nullptr,
                                      GetModuleHandleW(nullptr), nullptr);
        return createdHwnd;
    };
    hooks.runMessageLoop = [](HWND hwnd) -> int {
        REQUIRE(hwnd != nullptr);
        PostMessageW(hwnd, WM_QUIT, 0, 0);
        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        return static_cast<int>(msg.wParam);
    };
    hooks.releaseResources = [&](rui::fw::ShutdownReason) {
        if (createdHwnd) {
            DestroyWindow(createdHwnd);
            createdHwnd = nullptr;
        }
    };

    const auto t0 = std::chrono::steady_clock::now();
    rui::fw::Application app(MakeValidDescriptor(), std::move(hooks));
    const int rc = app.Run();
    const auto elapsedMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();

    REQUIRE(rc == 0);
    REQUIRE(elapsedMs < 500);
    REQUIRE(app.IsShutDown());
    REQUIRE(app.LastShutdownReason() == rui::fw::ShutdownReason::Normal);
    REQUIRE_FALSE(HasSplashOrDonateTitle(cbt.titles));
    // Exactly one window created on the thread during Run(): the tool's own main window.
    REQUIRE(cbt.titles.size() == 1);
    REQUIRE(cbt.titles[0] == L"Complete Internet Repair");

    const std::vector<rui::fw::LifecycleStep> expected = {
        rui::fw::LifecycleStep::CheckWindowsVersion,
        rui::fw::LifecycleStep::ResolveWorkingDirs,
        rui::fw::LifecycleStep::LoadConfiguration,
        rui::fw::LifecycleStep::InitLogging,
        rui::fw::LifecycleStep::ResolveLanguage,
        rui::fw::LifecycleStep::ConstructMainWindow,
        rui::fw::LifecycleStep::RunMessageLoop,
        rui::fw::LifecycleStep::PersistConfiguration,
        rui::fw::LifecycleStep::FlushLog,
        rui::fw::LifecycleStep::ReleaseResources,
    };
    REQUIRE(observed == expected);
    REQUIRE(app.ExecutedSteps() == expected);
}

TEST_CASE("Application handles close save failures with Retry, Cancel, CloseAnyway, and WM_ENDSESSION rules",
          "[framework]") {
    auto dummyWindow = [](const rui::fw::ToolDescriptor&, const rui::fw::AppPaths&) -> HWND {
        return MakeDummyHandle();
    };

    SECTION("WriteRefused with unset onCloseSaveFailed fails closed and does not discard changes") {
        rui::fw::Application* appPtr = nullptr;
        bool closeAllowed = true;
        bool stillOpen = false;

        rui::fw::AppHooks hooks;
        hooks.constructMainWindow = dummyWindow;
        hooks.persistConfiguration = [](rui::fw::ShutdownReason) -> rui::fw::PersistResult {
            return {rui::fw::PersistStatus::WriteRefused, L"disk full"};
        };
        hooks.runMessageLoop = [&](HWND) -> int {
            closeAllowed = appPtr->RequestNormalClose();
            stillOpen = !appPtr->IsShutDown();
            return 0;
        };

        rui::fw::Application app(MakeValidDescriptor(), std::move(hooks));
        appPtr = &app;
        // Message loop returned 0 after failed close with no CloseAnyway consent -> Run() returns 4.
        REQUIRE(app.Run() == 4);
        REQUIRE_FALSE(closeAllowed);
        REQUIRE(stillOpen);
    }

    SECTION("WriteRefused then Retry saves and closes cleanly") {
        int persistAttempts = 0;
        int prompts = 0;
        rui::fw::PersistStatus seenStatus = rui::fw::PersistStatus::Ok;
        rui::fw::Application* appPtr = nullptr;
        bool closeAllowed = false;

        rui::fw::AppHooks hooks;
        hooks.constructMainWindow = dummyWindow;
        hooks.persistConfiguration = [&](rui::fw::ShutdownReason) -> rui::fw::PersistResult {
            ++persistAttempts;
            if (persistAttempts == 1) {
                return {rui::fw::PersistStatus::WriteRefused, L"file locked"};
            }
            return {rui::fw::PersistStatus::Ok, {}};
        };
        hooks.onCloseSaveFailed = [&](const rui::fw::PersistResult& res) {
            ++prompts;
            seenStatus = res.status;
            return rui::fw::CloseFailureAction::Retry;
        };
        hooks.runMessageLoop = [&](HWND) -> int {
            closeAllowed = appPtr->RequestNormalClose();
            return 0;
        };

        rui::fw::Application app(MakeValidDescriptor(), std::move(hooks));
        appPtr = &app;
        REQUIRE(app.Run() == 0);
        REQUIRE(closeAllowed);
        REQUIRE(persistAttempts == 2);
        REQUIRE(prompts == 1);
        REQUIRE(seenStatus == rui::fw::PersistStatus::WriteRefused);
        REQUIRE(app.IsShutDown());
    }

    SECTION("normal loop exit still routes save failures through onCloseSaveFailed") {
        int persistAttempts = 0;
        int prompts = 0;

        rui::fw::AppHooks hooks;
        hooks.constructMainWindow = dummyWindow;
        hooks.persistConfiguration = [&](rui::fw::ShutdownReason) -> rui::fw::PersistResult {
            ++persistAttempts;
            if (persistAttempts == 1) {
                return {rui::fw::PersistStatus::ReadBackFailed, L"stale bytes"};
            }
            return {rui::fw::PersistStatus::Ok, {}};
        };
        hooks.onCloseSaveFailed = [&](const rui::fw::PersistResult& res) {
            ++prompts;
            REQUIRE(res.status == rui::fw::PersistStatus::ReadBackFailed);
            return rui::fw::CloseFailureAction::Retry;
        };
        hooks.runMessageLoop = [](HWND) -> int { return 0; };

        rui::fw::Application app(MakeValidDescriptor(), std::move(hooks));
        REQUIRE(app.Run() == 0);
        REQUIRE(prompts == 1);
        REQUIRE(persistAttempts == 2);
    }

    SECTION("ReadBackFailed then Cancel keeps window open and usable") {
        int persistAttempts = 0;
        rui::fw::PersistStatus seenStatus = rui::fw::PersistStatus::Ok;
        rui::fw::Application* appPtr = nullptr;
        bool firstCloseAllowed = true;
        bool stillOpenAfterCancel = false;
        bool secondCloseAllowed = false;

        rui::fw::AppHooks hooks;
        hooks.constructMainWindow = dummyWindow;
        hooks.persistConfiguration = [&](rui::fw::ShutdownReason) -> rui::fw::PersistResult {
            ++persistAttempts;
            if (persistAttempts == 1) {
                return {rui::fw::PersistStatus::ReadBackFailed, L"read-back mismatch"};
            }
            return {rui::fw::PersistStatus::Ok, {}};
        };
        hooks.onCloseSaveFailed = [&](const rui::fw::PersistResult& res) {
            seenStatus = res.status;
            return rui::fw::CloseFailureAction::Cancel;
        };
        hooks.runMessageLoop = [&](HWND) -> int {
            firstCloseAllowed = appPtr->RequestNormalClose();
            stillOpenAfterCancel = !appPtr->IsShutDown();
            secondCloseAllowed = appPtr->RequestNormalClose();
            return 0;
        };

        rui::fw::Application app(MakeValidDescriptor(), std::move(hooks));
        appPtr = &app;
        REQUIRE(app.Run() == 0);
        REQUIRE_FALSE(firstCloseAllowed);
        REQUIRE(stillOpenAfterCancel);
        REQUIRE(secondCloseAllowed);
        REQUIRE(seenStatus == rui::fw::PersistStatus::ReadBackFailed);
        REQUIRE(persistAttempts == 2);
    }

    SECTION("WM_ENDSESSION during onCloseSaveFailed stops retry and completes shutdown") {
        int persistAttempts = 0;
        bool closeResult = false;
        rui::fw::Application* appPtr = nullptr;

        rui::fw::AppHooks hooks;
        hooks.constructMainWindow = dummyWindow;
        hooks.persistConfiguration = [&](rui::fw::ShutdownReason) -> rui::fw::PersistResult {
            ++persistAttempts;
            return {rui::fw::PersistStatus::WriteRefused, L"locked"};
        };
        hooks.onCloseSaveFailed = [&](const rui::fw::PersistResult&) {
            // Simulate WM_ENDSESSION arriving while the save-failure dialog pumps messages.
            appPtr->HandleEndSession(true);
            return rui::fw::CloseFailureAction::Retry;
        };
        hooks.runMessageLoop = [&](HWND) -> int {
            closeResult = appPtr->RequestNormalClose();
            return 0;
        };

        rui::fw::Application app(MakeValidDescriptor(), std::move(hooks));
        appPtr = &app;
        REQUIRE(app.Run() == 0);
        REQUIRE(closeResult);
        REQUIRE(app.IsShutDown());
        REQUIRE(app.LastShutdownReason() == rui::fw::ShutdownReason::EndSession);
        // 1 initial attempt + 1 EndSession attempt; never retried after teardown.
        REQUIRE(persistAttempts == 2);
    }

    SECTION("WriteRefused then CloseAnyway exits without another write attempt") {
        int persistAttempts = 0;
        rui::fw::Application* appPtr = nullptr;
        bool closeAllowed = false;

        rui::fw::AppHooks hooks;
        hooks.constructMainWindow = dummyWindow;
        hooks.persistConfiguration = [&](rui::fw::ShutdownReason) -> rui::fw::PersistResult {
            ++persistAttempts;
            return {rui::fw::PersistStatus::WriteRefused, L"access denied"};
        };
        hooks.onCloseSaveFailed = [](const rui::fw::PersistResult&) {
            return rui::fw::CloseFailureAction::CloseAnyway;
        };
        hooks.runMessageLoop = [&](HWND) -> int {
            closeAllowed = appPtr->RequestNormalClose();
            return 0;
        };

        rui::fw::Application app(MakeValidDescriptor(), std::move(hooks));
        appPtr = &app;
        REQUIRE(app.Run() == 0);
        REQUIRE(closeAllowed);
        REQUIRE(persistAttempts == 1);
        REQUIRE(app.IsShutDown());
    }

    SECTION("confirmed WM_ENDSESSION on save failure makes one attempt, logs once, and shows no prompt") {
        int persistAttempts = 0;
        int prompts = 0;
        std::vector<std::wstring> loggedErrors;
        rui::fw::Application* appPtr = nullptr;

        rui::fw::AppHooks hooks;
        hooks.constructMainWindow = dummyWindow;
        hooks.persistConfiguration = [&](rui::fw::ShutdownReason) -> rui::fw::PersistResult {
            ++persistAttempts;
            return {rui::fw::PersistStatus::WriteRefused, L"session ending lock"};
        };
        hooks.onCloseSaveFailed = [&](const rui::fw::PersistResult&) {
            ++prompts;
            return rui::fw::CloseFailureAction::Cancel;
        };
        hooks.logCloseFailure = [&](const std::wstring& msg) { loggedErrors.push_back(msg); };
        hooks.runMessageLoop = [&](HWND) -> int {
            bool handled = false;
            REQUIRE(rui::fw::Application::HandleSessionMessage(appPtr, WM_ENDSESSION, FALSE, 0, handled) == 0);
            REQUIRE(handled);
            REQUIRE_FALSE(appPtr->IsShutDown());
            REQUIRE(persistAttempts == 0);

            handled = false;
            REQUIRE(rui::fw::Application::HandleSessionMessage(appPtr, WM_ENDSESSION, TRUE, 0, handled) == 0);
            REQUIRE(handled);
            return 0;
        };

        rui::fw::Application app(MakeValidDescriptor(), std::move(hooks));
        appPtr = &app;
        REQUIRE(app.Run() == 0);
        REQUIRE(persistAttempts == 1);
        REQUIRE(prompts == 0);
        REQUIRE(loggedErrors.size() == 1);
        REQUIRE(app.LastShutdownReason() == rui::fw::ShutdownReason::EndSession);
    }
}

TEST_CASE("WM_ENDSESSION through real WndProc persists changed setting and final log entry to disk", "[framework]") {
    TempDirGuard tmp(L"endsession-disk");
    const auto settingsPath = tmp.dir / L"ComIntRep.ini";
    const auto logPath = tmp.dir / L"ComIntRep.log";

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = SessionTestWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"ResoluteFwSessionTestWindow";
    RegisterClassExW(&wc);

    std::string pendingSetting = "LoggingEnabled=0";
    std::string pendingLogLine = "2026-12-07 Action: settings changed before session end";
    HWND hwnd = nullptr;
    rui::fw::Application* appPtr = nullptr;

    rui::fw::AppHooks hooks;
    hooks.constructMainWindow = [&](const rui::fw::ToolDescriptor& desc, const rui::fw::AppPaths&) -> HWND {
        hwnd = CreateWindowExW(0, wc.lpszClassName, desc.displayName.c_str(), 0, 0, 0, 1, 1, HWND_MESSAGE, nullptr,
                               wc.hInstance, appPtr);
        return hwnd;
    };
    hooks.runMessageLoop = [&](HWND wnd) -> int {
        REQUIRE(wnd != nullptr);
        REQUIRE(SendMessageW(wnd, WM_QUERYENDSESSION, 0, 0) == TRUE);
        REQUIRE(SendMessageW(wnd, WM_ENDSESSION, TRUE, 0) == 0);
        return 0;
    };
    hooks.persistConfiguration = [&](rui::fw::ShutdownReason) -> rui::fw::PersistResult {
        std::ofstream out(settingsPath, std::ios::binary | std::ios::trunc);
        out << "[Settings]\r\n" << pendingSetting << "\r\n";
        out.flush();
        if (!out.good()) {
            return {rui::fw::PersistStatus::WriteRefused, L"write failed"};
        }
        return {rui::fw::PersistStatus::Ok, {}};
    };
    hooks.flushLog = [&](rui::fw::ShutdownReason) {
        std::ofstream out(logPath, std::ios::binary | std::ios::app);
        out << pendingLogLine << "\r\n";
        out.flush();
    };
    hooks.releaseResources = [&](rui::fw::ShutdownReason) {
        if (hwnd) {
            DestroyWindow(hwnd);
            hwnd = nullptr;
        }
    };

    {
        rui::fw::Application app(MakeValidDescriptor(), std::move(hooks));
        appPtr = &app;
        REQUIRE(app.Run() == 0);
        REQUIRE(app.LastShutdownReason() == rui::fw::ShutdownReason::EndSession);
    }

    UnregisterClassW(wc.lpszClassName, wc.hInstance);

    const std::string savedSettings = ReadFileUtf8(settingsPath);
    const std::string savedLog = ReadFileUtf8(logPath);
    REQUIRE(savedSettings.find(pendingSetting) != std::string::npos);
    REQUIRE(savedLog.find(pendingLogLine) != std::string::npos);
}

TEST_CASE("Application aborts startup cleanly on invalid descriptor, missing window hook, or mid-startup failure",
          "[framework]") {
    SECTION("invalid descriptor returns 2 without running startup steps") {
        auto bad = MakeValidDescriptor();
        bad.displayName.clear();
        rui::fw::Application app(bad);
        REQUIRE(app.Run() == 2);
        REQUIRE(app.ExecutedSteps().empty());
    }

    SECTION("unset constructMainWindow fails startup instead of silently succeeding") {
        rui::fw::Application app(MakeValidDescriptor());
        REQUIRE(app.Run() == 1);
        REQUIRE(app.IsShutDown());
    }

    SECTION("failure in InitLogging stops before ResolveLanguage and still releases resources") {
        bool released = false;
        rui::fw::AppHooks hooks;
        hooks.initLogging = [](const rui::fw::ToolDescriptor&, const rui::fw::AppPaths&) { return false; };
        hooks.releaseResources = [&](rui::fw::ShutdownReason) { released = true; };

        rui::fw::Application app(MakeValidDescriptor(), std::move(hooks));
        REQUIRE(app.Run() == 1);
        REQUIRE(released);
        const std::vector<rui::fw::LifecycleStep> expected = {
            rui::fw::LifecycleStep::CheckWindowsVersion,
            rui::fw::LifecycleStep::ResolveWorkingDirs,
            rui::fw::LifecycleStep::LoadConfiguration,
            rui::fw::LifecycleStep::InitLogging,
            rui::fw::LifecycleStep::PersistConfiguration,
            rui::fw::LifecycleStep::ReleaseResources,
        };
        REQUIRE(app.ExecutedSteps() == expected);
    }
}
