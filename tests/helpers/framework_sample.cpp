// Minimal external-style consumer executable proving ResoluteFramework_static's
// public include path, link contract, values-only ToolDescriptor, real Win32
// message loop, and full lifecycle order including resource release (D05 T01 s1).

#include <resolute/framework/app.h>
#include <resolute/framework/tool_descriptor.h>

#include <windows.h>
#include <shellapi.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

constexpr WORD kCmdRunUserRepair = 4001;

struct SampleWindowState {
    rui::fw::Application* app = nullptr;
    std::wstring userTarget;
    std::wstring sessionId;
    bool ok = true;
};

LRESULT CALLBACK SampleWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<SampleWindowState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    if (st && st->app) {
        bool handled = false;
        const LRESULT lr = rui::fw::Application::HandleSessionMessage(st->app, msg, wp, lp, handled);
        if (handled) {
            return lr;
        }
        if (msg == WM_COMMAND && LOWORD(wp) == kCmdRunUserRepair) {
            // Normal user-initiated operation handler invoked via WM_COMMAND:
            // perform the actual file repair on disk, read it back to confirm, then log the action.
            const std::filesystem::path targetPath(st->userTarget);
            const std::string expectedPayload =
                "repaired:" + std::string(st->sessionId.begin(), st->sessionId.end()) + "\n";
            {
                std::ofstream out(targetPath, std::ios::binary | std::ios::trunc);
                out.write(expectedPayload.data(), static_cast<std::streamsize>(expectedPayload.size()));
                out.flush();
            }
            std::string readBack;
            {
                std::ifstream in(targetPath, std::ios::binary);
                readBack.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            }
            if (readBack != expectedPayload) {
                st->ok = false;
                return 0;
            }
            if (st->app->AppLogger()) {
                if (!st->app->AppLogger()->LogAction(
                        L"user-repair", st->userTarget, rui::fw::LogLevel::Success, L"WM_COMMAND user operation")) {
                    st->ok = false;
                }
            } else {
                st->ok = false;
            }
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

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
    SampleWindowState winState{};

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = SampleWndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = L"ResoluteFrameworkSampleWnd";
    RegisterClassExW(&wc);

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
        // Ensure the memory-load gate triggers deterministically even on an idle high-RAM host,
        // while keeping trimWorkingSet unset so the real Win32 EmptyWorkingSet runs.
        hooks.memoryTrimHooks.queryMemoryLoad = [](uint32_t& out) {
            out = 95;
            return true;
        };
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
        }
        winState.app = appPtr;
        winState.userTarget = valArg;
        winState.sessionId = keyArg;
        winState.ok = true;
        hwnd = CreateWindowExW(
            0, wc.lpszClassName, d.displayName.c_str(), 0, 0, 0, 1, 1, HWND_MESSAGE, nullptr, hInst, &winState);
        if (hwnd && mode != L"--run-actions") {
            PostMessageW(hwnd, WM_QUIT, 0, 0);
        }
        return hwnd;
    };
    if (mode == L"--run-actions") {
        hooks.runMessageLoop = [&](HWND w) -> int {
            if (appPtr && w) {
                // Drive the real user-initiated operation through WM_COMMAND and the real Win32
                // EmptyWorkingSet automatic memory trim through WM_TIMER.
                SendMessageW(w, WM_COMMAND, MAKEWPARAM(kCmdRunUserRepair, 0), 0);
                appPtr->ApplyMemoryTrimConfig(rui::fw::MemoryTrimConfig{true, 300, 80});
                SendMessageW(w, WM_TIMER, rui::fw::Application::kMemoryTrimTimerId, 0);
                if (!winState.ok) {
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
