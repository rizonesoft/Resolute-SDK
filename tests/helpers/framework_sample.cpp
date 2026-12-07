// Minimal external-style consumer executable proving ResoluteFramework_static's
// public include path, link contract, values-only ToolDescriptor, real Win32
// message loop, and full lifecycle order including resource release (D05 T01 s1).

#include <resolute/framework/app.h>
#include <resolute/framework/tool_descriptor.h>

#include <windows.h>
#include <shellapi.h>

#include <string>
#include <vector>

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring mode;
    std::wstring dirArg;
    std::wstring keyArg;
    std::wstring valArg;
    std::wstring extraArg;
    if (argv && argc >= 5) {
        mode = argv[1];
        dirArg = argv[2];
        keyArg = argv[3];
        valArg = argv[4];
        if (argc >= 6) {
            extraArg = argv[5];
        }
    }
    if (argv) LocalFree(argv);

    rui::fw::ToolDescriptor desc{
        .displayName = L"Resolute Sample Tool",
        .shortName = L"SampleTool",
        .version = L"1.0.0",
        .productUrl = L"https://rizonesoft.com/downloads/sample-tool/",
        .updateShortName = L"sampletool",
        .iconId = L"wrench",
        .purpose = L"Verify the public ResoluteFramework_static consumer seam.",
        .minWindowsVersion = rui::fw::WindowsVersion{10, 0, 0},
    };

    HWND hwnd = nullptr;
    bool released = false;
    bool verifiedOk = true;
    rui::fw::Application* appPtr = nullptr;

    rui::fw::AppHooks hooks;
    if (!dirArg.empty()) {
        hooks.settingsEnv = {
            .executableDir = dirArg,
            .localAppDataDir = dirArg,
            .hasInnoInstallMarker = [](const auto&, const auto&) { return false; },
        };
    }
    if (mode == L"--run-actions" && !keyArg.empty()) {
        hooks.logIoHooks.sessionIdOverride = keyArg;
        hooks.memoryTrimHooks.queryMemoryLoad = [](uint32_t& out) {
            out = 95;
            return true;
        };
        hooks.memoryTrimHooks.trimWorkingSet = []() { return true; };
    }
    hooks.constructMainWindow = [&](const rui::fw::ToolDescriptor& d, const rui::fw::AppPaths&) -> HWND {
        if (mode == L"--write-setting" && appPtr && appPtr->AppSettings()) {
            appPtr->AppSettings()->SetString(L"SampleTool", keyArg, valArg);
        } else if (mode == L"--verify-setting" && appPtr && appPtr->AppSettings()) {
            const auto got = appPtr->AppSettings()->GetString(L"SampleTool", keyArg, L"");
            verifiedOk = (got == valArg) && std::filesystem::exists(appPtr->AppSettings()->FilePath());
        } else if (mode == L"--log-and-terminate" && appPtr && appPtr->AppLogger()) {
            const bool logged = appPtr->AppLogger()->LogAction(
                keyArg, valArg, rui::fw::LogLevel::Information, L"forced termination durability probe");
            if (!logged) {
                TerminateProcess(GetCurrentProcess(), 13);
            }
            TerminateProcess(GetCurrentProcess(), 42);
        } else if (mode == L"--run-actions" && appPtr && appPtr->AppLogger()) {
            // Drive one normal user-initiated action (automatic WM_TIMER memory-trim runs in runMessageLoop).
            if (!appPtr->AppLogger()->LogAction(
                    L"user-repair", valArg, rui::fw::LogLevel::Success, L"normal user operation")) {
                verifiedOk = false;
            }
        }
        hwnd = CreateWindowExW(0, L"STATIC", d.displayName.c_str(), 0, 0, 0, 1, 1, HWND_MESSAGE, nullptr, hInst,
                               nullptr);
        if (hwnd && mode != L"--run-actions") {
            PostMessageW(hwnd, WM_QUIT, 0, 0);
        }
        return hwnd;
    };
    if (mode == L"--run-actions") {
        hooks.runMessageLoop = [&](HWND) -> int {
            if (appPtr) {
                appPtr->ApplyMemoryTrimConfig(rui::fw::MemoryTrimConfig{true, 300, 80});
                bool handled = false;
                rui::fw::Application::HandleSessionMessage(
                    appPtr, WM_TIMER, rui::fw::Application::kMemoryTrimTimerId, 0, handled);
                if (!handled) {
                    verifiedOk = false;
                }
            }
            return 0;
        };
    }
    hooks.releaseResources = [&](rui::fw::ShutdownReason) {
        if (hwnd) {
            DestroyWindow(hwnd);
            hwnd = nullptr;
        }
        released = true;
    };

    rui::fw::Application app(std::move(desc), std::move(hooks));
    appPtr = &app;
    const int rc = app.Run();
    if (rc != 0 || !released || !app.IsShutDown()) {
        return 10;
    }
    if (!verifiedOk) {
        return 12;
    }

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
    return (app.ExecutedSteps() == expected) ? 0 : 11;
}
