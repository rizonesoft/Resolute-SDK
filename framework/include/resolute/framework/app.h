#pragma once

#include <resolute/framework/tool_descriptor.h>

#include <windows.h>

#include <filesystem>
#include <functional>
#include <vector>

namespace rui::fw {

// Fixed startup and shutdown lifecycle steps owned by the framework shell.
enum class LifecycleStep {
    ResolveWorkingDirs,
    LoadConfiguration,
    InitLogging,
    ResolveLanguage,
    ConstructMainWindow,
    RunMessageLoop,
    PersistConfiguration,
    FlushLog,
    ReleaseResources,
};

enum class ShutdownReason {
    Normal,
    EndSession,
    ForcedClose,
};

struct AppPaths {
    std::filesystem::path executableDir;
    std::filesystem::path workingDir;
    std::filesystem::path dataDir;
};

// Framework startup/shutdown policy constants (D01 T03 section 7).
// A system utility opens immediately with no splash screen and closes without
// interrupting the user with a Donate dialog.
struct StartupContract {
    static constexpr bool kShowSplashScreen = false;
    static constexpr bool kShowDonateOnClose = false;
};

struct AppHooks {
    std::function<bool(const ToolDescriptor&, AppPaths&)> resolveWorkingDirs;
    std::function<bool(const ToolDescriptor&, const AppPaths&)> loadConfiguration;
    std::function<bool(const ToolDescriptor&, const AppPaths&)> initLogging;
    std::function<bool(const ToolDescriptor&, const AppPaths&)> resolveLanguage;
    std::function<HWND(const ToolDescriptor&, const AppPaths&)> constructMainWindow;
    std::function<int(HWND)> runMessageLoop;
    std::function<void(ShutdownReason)> persistConfiguration;
    std::function<void(ShutdownReason)> flushLog;
    std::function<void(ShutdownReason)> releaseResources;
    std::function<void(LifecycleStep)> onStep;
};

class Application {
public:
    explicit Application(ToolDescriptor descriptor, AppHooks hooks = {});
    ~Application();

    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;
    Application(Application&&) = delete;
    Application& operator=(Application&&) = delete;

    // Runs the full startup -> message loop -> shutdown lifecycle.
    // Returns 0 on clean exit, non-zero on invalid descriptor or startup failure.
    [[nodiscard]] int Run();

    // Idempotent shutdown entry points for WM_ENDSESSION and forced termination paths.
    void HandleEndSession(bool sessionEnding);
    void RequestForcedClose();

    // Dispatches WM_QUERYENDSESSION and WM_ENDSESSION for a tool's main window.
    static LRESULT HandleSessionMessage(Application* app, UINT msg, WPARAM wp, LPARAM lp, bool& handled);

    [[nodiscard]] const ToolDescriptor& Descriptor() const noexcept { return m_descriptor; }
    [[nodiscard]] const AppPaths& Paths() const noexcept { return m_paths; }
    [[nodiscard]] HWND MainWindow() const noexcept { return m_mainWindow; }
    [[nodiscard]] bool IsShutDown() const noexcept { return m_shutDown; }
    [[nodiscard]] ShutdownReason LastShutdownReason() const noexcept { return m_shutdownReason; }
    [[nodiscard]] const std::vector<LifecycleStep>& ExecutedSteps() const noexcept { return m_steps; }

private:
    void RecordStep(LifecycleStep step);
    bool DefaultResolveWorkingDirs(AppPaths& paths) const;
    int DefaultRunMessageLoop(HWND hwnd) const;
    void PerformShutdown(ShutdownReason reason);

    ToolDescriptor m_descriptor;
    AppHooks m_hooks;
    AppPaths m_paths;
    HWND m_mainWindow = nullptr;
    bool m_configLoaded = false;
    bool m_loggingReady = false;
    bool m_shutDown = false;
    ShutdownReason m_shutdownReason = ShutdownReason::Normal;
    std::vector<LifecycleStep> m_steps;
};

}  // namespace rui::fw
