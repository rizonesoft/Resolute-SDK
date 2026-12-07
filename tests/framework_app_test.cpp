// Tests for the framework application shell, lifecycle, and ToolDescriptor (D05 T01 s1).

#include <catch2/catch_test_macros.hpp>

#include <resolute/framework/app.h>
#include <resolute/framework/tool_descriptor.h>

#include <windows.h>

#include <algorithm>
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
    };
}

std::vector<std::wstring> CollectThreadWindowTitles() {
    std::vector<std::wstring> titles;
    EnumThreadWindows(
        GetCurrentThreadId(),
        [](HWND hwnd, LPARAM lp) -> BOOL {
            auto* out = reinterpret_cast<std::vector<std::wstring>*>(lp);
            wchar_t buf[256] = {};
            const int len = GetWindowTextW(hwnd, buf, 256);
            if (len > 0) {
                out->emplace_back(buf, static_cast<size_t>(len));
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&titles));
    return titles;
}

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
}

TEST_CASE("Application runs exact startup and shutdown order with no splash or Donate surfaces", "[framework]") {
    STATIC_REQUIRE(rui::fw::StartupContract::kShowSplashScreen == false);
    STATIC_REQUIRE(rui::fw::StartupContract::kShowDonateOnClose == false);

    std::vector<rui::fw::LifecycleStep> observed;
    bool sawSplashOrDonate = false;
    bool persisted = false;
    bool flushed = false;
    bool released = false;

    rui::fw::AppHooks hooks;
    hooks.onStep = [&](rui::fw::LifecycleStep step) {
        observed.push_back(step);
        if (HasSplashOrDonateTitle(CollectThreadWindowTitles())) {
            sawSplashOrDonate = true;
        }
    };
    hooks.constructMainWindow = [](const rui::fw::ToolDescriptor& desc, const rui::fw::AppPaths&) -> HWND {
        // Hidden message-only / non-activating window so no focus is taken.
        return CreateWindowExW(0, L"STATIC", desc.displayName.c_str(), 0, 0, 0, 1, 1, HWND_MESSAGE, nullptr,
                               GetModuleHandleW(nullptr), nullptr);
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
    hooks.persistConfiguration = [&](rui::fw::ShutdownReason reason) {
        REQUIRE(reason == rui::fw::ShutdownReason::Normal);
        persisted = true;
    };
    hooks.flushLog = [&](rui::fw::ShutdownReason reason) {
        REQUIRE(reason == rui::fw::ShutdownReason::Normal);
        flushed = true;
    };
    hooks.releaseResources = [&](rui::fw::ShutdownReason reason) {
        REQUIRE(reason == rui::fw::ShutdownReason::Normal);
        released = true;
    };

    HWND createdHwnd = nullptr;
    auto origConstruct = hooks.constructMainWindow;
    hooks.constructMainWindow = [&](const rui::fw::ToolDescriptor& desc, const rui::fw::AppPaths& paths) -> HWND {
        createdHwnd = origConstruct(desc, paths);
        return createdHwnd;
    };
    auto origRelease = hooks.releaseResources;
    hooks.releaseResources = [&](rui::fw::ShutdownReason reason) {
        origRelease(reason);
        if (createdHwnd) {
            DestroyWindow(createdHwnd);
            createdHwnd = nullptr;
        }
    };

    rui::fw::Application app(MakeValidDescriptor(), std::move(hooks));
    const int rc = app.Run();
    REQUIRE(rc == 0);
    REQUIRE(app.IsShutDown());
    REQUIRE(app.LastShutdownReason() == rui::fw::ShutdownReason::Normal);
    REQUIRE_FALSE(sawSplashOrDonate);
    REQUIRE(persisted);
    REQUIRE(flushed);
    REQUIRE(released);
    REQUIRE_FALSE(app.Paths().executableDir.empty());

    const std::vector<rui::fw::LifecycleStep> expected = {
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

TEST_CASE("Application persists config and flushes log on WM_ENDSESSION and forced close once", "[framework]") {
    int persistCalls = 0;
    int flushCalls = 0;
    int releaseCalls = 0;
    rui::fw::ShutdownReason persistReason = rui::fw::ShutdownReason::Normal;
    rui::fw::ShutdownReason flushReason = rui::fw::ShutdownReason::Normal;

    rui::fw::Application* appPtr = nullptr;

    rui::fw::AppHooks hooks;
    hooks.persistConfiguration = [&](rui::fw::ShutdownReason r) {
        ++persistCalls;
        persistReason = r;
    };
    hooks.flushLog = [&](rui::fw::ShutdownReason r) {
        ++flushCalls;
        flushReason = r;
    };
    hooks.releaseResources = [&](rui::fw::ShutdownReason) { ++releaseCalls; };

    SECTION("WM_QUERYENDSESSION and WM_ENDSESSION trigger idempotent shutdown") {
        hooks.runMessageLoop = [&](HWND) -> int {
            bool handled = false;
            const LRESULT queryRes =
                rui::fw::Application::HandleSessionMessage(appPtr, WM_QUERYENDSESSION, 0, 0, handled);
            REQUIRE(handled);
            REQUIRE(queryRes == TRUE);

            handled = false;
            const LRESULT endRes = rui::fw::Application::HandleSessionMessage(appPtr, WM_ENDSESSION, TRUE, 0, handled);
            REQUIRE(handled);
            REQUIRE(endRes == 0);
            return 0;
        };

        rui::fw::Application app(MakeValidDescriptor(), std::move(hooks));
        appPtr = &app;
        REQUIRE(app.Run() == 0);
        REQUIRE(app.IsShutDown());
        REQUIRE(app.LastShutdownReason() == rui::fw::ShutdownReason::EndSession);
        REQUIRE(persistCalls == 1);
        REQUIRE(flushCalls == 1);
        REQUIRE(releaseCalls == 1);
        REQUIRE(persistReason == rui::fw::ShutdownReason::EndSession);
        REQUIRE(flushReason == rui::fw::ShutdownReason::EndSession);
    }

    SECTION("RequestForcedClose persists and flushes exactly once") {
        hooks.runMessageLoop = [&](HWND) -> int {
            appPtr->RequestForcedClose();
            return 0;
        };

        rui::fw::Application app(MakeValidDescriptor(), std::move(hooks));
        appPtr = &app;
        REQUIRE(app.Run() == 0);
        REQUIRE(app.IsShutDown());
        REQUIRE(app.LastShutdownReason() == rui::fw::ShutdownReason::ForcedClose);
        REQUIRE(persistCalls == 1);
        REQUIRE(flushCalls == 1);
        REQUIRE(releaseCalls == 1);
        REQUIRE(persistReason == rui::fw::ShutdownReason::ForcedClose);
        REQUIRE(flushReason == rui::fw::ShutdownReason::ForcedClose);
    }
}

TEST_CASE("Application aborts startup cleanly on invalid descriptor or mid-startup failure", "[framework]") {
    SECTION("invalid descriptor returns non-zero without running startup steps") {
        auto bad = MakeValidDescriptor();
        bad.displayName.clear();
        rui::fw::Application app(bad);
        REQUIRE(app.Run() != 0);
        REQUIRE(app.ExecutedSteps().empty());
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
            rui::fw::LifecycleStep::ResolveWorkingDirs,
            rui::fw::LifecycleStep::LoadConfiguration,
            rui::fw::LifecycleStep::InitLogging,
            rui::fw::LifecycleStep::PersistConfiguration,
            rui::fw::LifecycleStep::ReleaseResources,
        };
        REQUIRE(app.ExecutedSteps() == expected);
    }
}
