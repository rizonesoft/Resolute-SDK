#pragma once

#include <resolute/framework/localization.h>
#include <resolute/framework/logging.h>
#include <resolute/framework/settings.h>
#include <resolute/framework/tool_descriptor.h>

#include <windows.h>

#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace rui::fw {

// Fixed startup and shutdown lifecycle steps owned by the framework shell.
enum class LifecycleStep {
    CheckWindowsVersion,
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

enum class CloseFailureAction {
    Retry,
    Cancel,
    CloseAnyway,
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
    std::function<WindowsVersion()> queryWindowsVersion;
    std::function<void(const WindowsVersion& required, const WindowsVersion& detected)> onUnsupportedWindows;
    std::function<bool(const ToolDescriptor&, AppPaths&)> resolveWorkingDirs;
    std::function<bool(const ToolDescriptor&, const AppPaths&)> loadConfiguration;
    std::function<bool(const ToolDescriptor&, const AppPaths&)> initLogging;
    std::function<bool(const ToolDescriptor&, const AppPaths&)> resolveLanguage;
    std::function<HWND(const ToolDescriptor&, const AppPaths&)> constructMainWindow;
    std::function<int(HWND)> runMessageLoop;
    std::function<PersistResult(ShutdownReason)> persistConfiguration;
    std::function<CloseFailureAction(const PersistResult&)> onCloseSaveFailed;
    std::function<void(const std::wstring&)> logCloseFailure;
    std::function<void(ShutdownReason)> flushLog;
    std::function<void(ShutdownReason)> releaseResources;
    std::function<void(LifecycleStep)> onStep;
    // Shared settings, priority, and memory-trim configuration (D05 T01 s2).
    // Used automatically by Application when loadConfiguration / persistConfiguration
    // hooks are not overridden.
    SettingsEnvironment settingsEnv;
    SettingsIoHooks settingsIoHooks;
    PriorityHooks priorityHooks;
    MemoryTrimHooks memoryTrimHooks;
    std::function<void(const std::wstring&)> onStartupError;
    // Shared logging hooks (D05 T01 s3). Used automatically by Application when
    // initLogging / flushLog hooks are not overridden.
    LogIoHooks logIoHooks;
    LogPrefixLookup logPrefixLookup;
    // Delivered immediately after InitLogging succeeds (explicit s3 logging handoff).
    std::function<void(const std::wstring&)> onStartupLog;
    // Shared localization hooks and overrides (D05 T01 s4). Used automatically by Application
    // when resolveLanguage is not overridden.
    LocalizationIoHooks localizationIoHooks;
    std::filesystem::path languageDirOverride;
    std::filesystem::path commonLanguageDirOverride;
    StringTable toolBuiltinEnglish;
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
    // Returns 0 on clean exit, 2 on invalid descriptor, 3 on unsupported Windows,
    // 1 on startup failure.
    [[nodiscard]] int Run();

    // Normal user-initiated window close. Persists configuration with Retry /
    // Cancel / CloseAnyway handling on write refusal or read-back failure.
    // Returns true if shutdown completed and the window may close, false if the
    // user cancelled close so the window remains open and usable.
    [[nodiscard]] bool RequestNormalClose();

    // Idempotent shutdown entry points for WM_ENDSESSION and forced termination paths.
    // When sessionEnding is false (cancelled session end), does nothing and leaves
    // the application running. When true, attempts persist once with no prompt,
    // logs any failure once, flushes the log, and releases resources.
    void HandleEndSession(bool sessionEnding);
    void RequestForcedClose();

    // Dispatches WM_QUERYENDSESSION, WM_ENDSESSION, and WM_TIMER (memory trim) for a tool's main window.
    static constexpr UINT_PTR kMemoryTrimTimerId = 0x52554901u;
    static LRESULT HandleSessionMessage(Application* app, UINT msg, WPARAM wp, LPARAM lp, bool& handled);
    static bool HandleTimerMessage(Application* app, WPARAM timerId);

    void ApplyMemoryTrimConfig(const MemoryTrimConfig& cfg);
    void StopMemoryTrimTimer();

    // Dispatches durable Preferences / Clear log commands onto the background log worker so
    // storage latency never freezes the UI thread.
    void ScheduleLogReconfigure(bool enabled, uint64_t maxStorageBytes, std::function<void()> onDone = {});
    void ScheduleClearLog(std::function<void(ClearLogResult)> onDone = {});

    [[nodiscard]] const ToolDescriptor& Descriptor() const noexcept { return m_descriptor; }
    [[nodiscard]] const AppPaths& Paths() const noexcept { return m_paths; }
    [[nodiscard]] HWND MainWindow() const noexcept { return m_mainWindow; }
    [[nodiscard]] bool IsShutDown() const noexcept { return m_shutDown; }
    [[nodiscard]] ShutdownReason LastShutdownReason() const noexcept { return m_shutdownReason; }
    [[nodiscard]] const std::vector<LifecycleStep>& ExecutedSteps() const noexcept { return m_steps; }
    [[nodiscard]] Settings* AppSettings() noexcept { return m_settings.get(); }
    [[nodiscard]] const Settings* AppSettings() const noexcept { return m_settings.get(); }
    [[nodiscard]] Logger* AppLogger() noexcept { return m_logger.get(); }
    [[nodiscard]] const Logger* AppLogger() const noexcept { return m_logger.get(); }
    [[nodiscard]] Localization* AppLocalization() noexcept { return m_localization.get(); }
    [[nodiscard]] const Localization* AppLocalization() const noexcept { return m_localization.get(); }
    [[nodiscard]] const PriorityState& StartupPriorityState() const noexcept { return m_priorityState; }
    [[nodiscard]] const MemoryTrimConfig& CurrentMemoryTrimConfig() const noexcept { return m_memoryTrimConfig; }
    [[nodiscard]] bool IsMemoryTrimTimerActive() const noexcept { return m_memoryTrimTimerActive; }
    [[nodiscard]] const std::wstring& StartupError() const noexcept { return m_startupError; }
    [[nodiscard]] const std::vector<std::wstring>& PendingStartupLogs() const noexcept { return m_pendingStartupLogs; }

private:
    void RecordStep(LifecycleStep step);
    bool DefaultResolveWorkingDirs(AppPaths& paths) const;
    bool DefaultLoadConfiguration();
    bool DefaultInitLogging();
    bool DefaultResolveLanguage();
    PersistResult DefaultPersistConfiguration();
    void StartMemoryTrimTimer();
    void EnsureLogWorkerLocked();
    void ScheduleMemoryTrim(MemoryTrimConfig cfg);
    void StopLogWorker();
    int DefaultRunMessageLoop(HWND hwnd) const;
    void PerformShutdown(ShutdownReason reason);
    void FinishShutdown(ShutdownReason reason);

    ToolDescriptor m_descriptor;
    AppHooks m_hooks;
    AppPaths m_paths;
    std::unique_ptr<Settings> m_settings;
    std::unique_ptr<Logger> m_logger;
    std::unique_ptr<Localization> m_localization;
    std::mutex m_logQueueMutex;
    std::condition_variable m_logQueueCv;
    std::deque<std::function<void()>> m_logTasks;
    bool m_trimPending = false;
    bool m_trimRunning = false;
    MemoryTrimConfig m_pendingTrimCfg;
    bool m_logWorkerStop = false;
    std::thread m_logWorker;
    PriorityState m_priorityState;
    MemoryTrimConfig m_memoryTrimConfig;
    bool m_memoryTrimTimerActive = false;
    std::wstring m_startupError;
    std::vector<std::wstring> m_pendingStartupLogs;
    HWND m_mainWindow = nullptr;
    bool m_configLoaded = false;
    bool m_loggingReady = false;
    bool m_shutDown = false;
    ShutdownReason m_shutdownReason = ShutdownReason::Normal;
    std::vector<LifecycleStep> m_steps;
};

}  // namespace rui::fw
