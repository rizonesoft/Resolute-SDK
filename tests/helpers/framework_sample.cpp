// Minimal external-style consumer executable proving ResoluteFramework_static's
// public include path, link contract, values-only ToolDescriptor, real Win32
// message loop, and full lifecycle order including resource release (D05 T01 s1).

#include <resolute/framework/app.h>
#include <resolute/framework/tool_descriptor.h>

#include <windows.h>

#include <vector>

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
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

    rui::fw::AppHooks hooks;
    hooks.constructMainWindow = [&](const rui::fw::ToolDescriptor& d, const rui::fw::AppPaths&) -> HWND {
        hwnd = CreateWindowExW(0, L"STATIC", d.displayName.c_str(), 0, 0, 0, 1, 1, HWND_MESSAGE, nullptr, hInst,
                               nullptr);
        if (hwnd) {
            PostMessageW(hwnd, WM_QUIT, 0, 0);
        }
        return hwnd;
    };
    hooks.releaseResources = [&](rui::fw::ShutdownReason) {
        if (hwnd) {
            DestroyWindow(hwnd);
            hwnd = nullptr;
        }
        released = true;
    };

    rui::fw::Application app(std::move(desc), std::move(hooks));
    const int rc = app.Run();
    if (rc != 0 || !released || !app.IsShutDown()) {
        return 10;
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
