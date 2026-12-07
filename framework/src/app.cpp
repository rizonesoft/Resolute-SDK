#include <resolute/framework/app.h>

#include <cwctype>
#include <string_view>
#include <utility>

namespace rui::fw {

namespace {

bool IsSafeIdentifier(std::wstring_view value) {
    if (value.empty()) return false;
    for (wchar_t ch : value) {
        const bool ok = (ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') ||
                        (ch >= L'0' && ch <= L'9') || ch == L'-' || ch == L'_';
        if (!ok) return false;
    }
    return true;
}

bool HasHttpsScheme(std::wstring_view url) {
    constexpr std::wstring_view kPrefix = L"https://";
    if (url.size() <= kPrefix.size()) return false;
    for (size_t i = 0; i < kPrefix.size(); ++i) {
        if (std::towlower(url[i]) != kPrefix[i]) return false;
    }
    for (size_t i = kPrefix.size(); i < url.size(); ++i) {
        if (std::iswspace(url[i])) return false;
    }
    return url[kPrefix.size()] != L'/';
}

std::filesystem::path QueryExecutableDirectory() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) {
            return std::filesystem::current_path();
        }
        if (len < buf.size() - 1) {
            buf.resize(len);
            return std::filesystem::path(buf).parent_path();
        }
        if (buf.size() >= 32768) {
            return std::filesystem::current_path();
        }
        buf.resize(buf.size() * 2);
    }
}

using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);

}  // namespace

WindowsVersion QueryHostWindowsVersion() {
    if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll")) {
        auto fn = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion"));
        if (fn) {
            OSVERSIONINFOW info{};
            info.dwOSVersionInfoSize = sizeof(info);
            if (fn(&info) == 0) {
                return WindowsVersion{
                    static_cast<uint32_t>(info.dwMajorVersion),
                    static_cast<uint32_t>(info.dwMinorVersion),
                    static_cast<uint32_t>(info.dwBuildNumber),
                };
            }
        }
    }
    return WindowsVersion{10, 0, 0};
}

DescriptorValidation ValidateToolDescriptor(const ToolDescriptor& desc) {
    if (desc.displayName.empty()) {
        return {false, L"ToolDescriptor.displayName must not be empty"};
    }
    if (!IsSafeIdentifier(desc.shortName)) {
        return {false, L"ToolDescriptor.shortName must contain only ASCII letters, digits, '-' or '_'"};
    }
    if (desc.version.empty()) {
        return {false, L"ToolDescriptor.version must not be empty"};
    }
    if (!HasHttpsScheme(desc.productUrl)) {
        return {false, L"ToolDescriptor.productUrl must be an https:// URL"};
    }
    if (!IsSafeIdentifier(desc.updateShortName)) {
        return {false, L"ToolDescriptor.updateShortName must contain only ASCII letters, digits, '-' or '_'"};
    }
    if (desc.iconId.empty()) {
        return {false, L"ToolDescriptor.iconId must not be empty"};
    }
    if (desc.minWindowsVersion.major == 0) {
        return {false, L"ToolDescriptor.minWindowsVersion.major must be non-zero"};
    }
    return {true, {}};
}

Application::Application(ToolDescriptor descriptor, AppHooks hooks)
    : m_descriptor(std::move(descriptor)), m_hooks(std::move(hooks)) {}

Application::~Application() {
    if (!m_shutDown && !m_steps.empty()) {
        PerformShutdown(ShutdownReason::ForcedClose);
    }
    StopLogWorker();
}

void Application::RecordStep(LifecycleStep step) {
    m_steps.push_back(step);
    if (m_hooks.onStep) {
        m_hooks.onStep(step);
    }
}

bool Application::DefaultResolveWorkingDirs(AppPaths& paths) const {
    paths.executableDir = m_hooks.settingsEnv.executableDir.empty()
                              ? QueryExecutableDirectory()
                              : m_hooks.settingsEnv.executableDir;
    paths.workingDir = paths.executableDir;
    paths.dataDir = paths.executableDir / m_descriptor.shortName;
    return !paths.executableDir.empty();
}

bool Application::DefaultLoadConfiguration() {
    m_startupError.clear();
    m_pendingStartupLogs.clear();
    SettingsEnvironment env = m_hooks.settingsEnv;
    if (env.executableDir.empty()) {
        env.executableDir = m_paths.executableDir;
    }
    m_settings = std::make_unique<Settings>(m_descriptor, std::move(env), m_hooks.settingsIoHooks);
    if (!m_settings->Load(&m_startupError)) {
        if (m_hooks.onStartupError) {
            m_hooks.onStartupError(m_startupError);
        }
        return false;
    }
    m_paths.dataDir = m_settings->Resolution().dataDir;
    if (!m_settings->Resolution().startupLogLine.empty()) {
        m_pendingStartupLogs.push_back(m_settings->Resolution().startupLogLine);
    }
    if (m_settings->Migration().migrated && !m_settings->Migration().logLine.empty()) {
        m_pendingStartupLogs.push_back(m_settings->Migration().logLine);
    }
    m_priorityState = ApplyStartupPriority(*m_settings, m_hooks.priorityHooks);
    m_memoryTrimConfig = ReadMemoryTrimConfig(*m_settings);
    return true;
}

bool Application::DefaultInitLogging() {
    if (!m_settings) {
        return true;
    }
    m_logger = std::make_unique<Logger>(
        m_descriptor,
        m_settings->Resolution(),
        m_hooks.logIoHooks,
        m_hooks.logPrefixLookup);
    if (!m_logger->Resolution().ok) {
        m_startupError = m_logger->Resolution().error;
        if (m_hooks.onStartupError) {
            m_hooks.onStartupError(m_startupError);
        }
        return false;
    }
    m_logger->ApplySettings(*m_settings);
    (void)m_logger->Open();
    if (m_logger->IsEnabled()) {
        std::vector<std::wstring> startupBatch;
        startupBatch.reserve(1 + m_pendingStartupLogs.size());
        startupBatch.push_back(m_logger->SessionStartMessage());
        for (const auto& entry : m_pendingStartupLogs) {
            startupBatch.push_back(entry);
        }
        (void)m_logger->QueueStartupEntries(std::move(startupBatch));
    }
    return true;
}

bool Application::DefaultResolveLanguage() {
    std::filesystem::path toolLangDir = m_hooks.languageDirOverride;
    if (toolLangDir.empty()) {
        const std::filesystem::path baseDir =
            !m_paths.executableDir.empty() ? m_paths.executableDir : m_paths.workingDir;
        const std::filesystem::path toolSubDir = baseDir / L"Language" / m_descriptor.shortName;
        std::error_code ec;
        if (std::filesystem::is_directory(toolSubDir, ec) && !ec) {
            toolLangDir = toolSubDir;
        } else {
            toolLangDir = baseDir / L"Language";
        }
    }
    std::filesystem::path commonLangDir = m_hooks.commonLanguageDirOverride;
    if (commonLangDir.empty()) {
        const std::filesystem::path baseDir =
            !m_paths.executableDir.empty() ? m_paths.executableDir : m_paths.workingDir;
        const std::filesystem::path rebarDir = baseDir / L"Language" / L"ReBar";
        std::error_code ec;
        if (std::filesystem::is_directory(rebarDir, ec) && !ec) {
            commonLangDir = rebarDir;
        }
    }

    m_localization = std::make_unique<Localization>(
        m_descriptor,
        std::move(toolLangDir),
        std::move(commonLangDir),
        m_hooks.toolBuiltinEnglish,
        m_logger.get(),
        m_hooks.localizationIoHooks);

    std::wstring savedLang;
    if (m_settings) {
        savedLang = m_settings->GetString(m_settings->DefaultSection(), L"Language", L"");
    }
    (void)m_localization->LoadFromSettings(savedLang);
    if (m_logger && !m_hooks.logPrefixLookup) {
        m_logger->SetPrefixLookup(m_localization->MakeLogPrefixLookup());
    }
    return true;
}

PersistResult Application::DefaultPersistConfiguration() {
    if (!m_settings) {
        return PersistResult{PersistStatus::Ok, {}};
    }
    if (!m_settings->IsDirty() && !m_settings->HasUnconfirmedSave()) {
        return PersistResult{PersistStatus::Ok, {}};
    }
    return m_settings->Save().ToPersistResult();
}

void Application::StartMemoryTrimTimer() {
    StopMemoryTrimTimer();
    if (!m_memoryTrimConfig.reduceMemory || !m_mainWindow || !IsWindow(m_mainWindow)) {
        return;
    }
    const UINT interval = (m_memoryTrimConfig.reduceEveryMs > 0) ? m_memoryTrimConfig.reduceEveryMs : 300u;
    if (SetTimer(m_mainWindow, kMemoryTrimTimerId, interval, nullptr) != 0) {
        m_memoryTrimTimerActive = true;
    }
}

void Application::ApplyMemoryTrimConfig(const MemoryTrimConfig& cfg) {
    m_memoryTrimConfig = cfg;
    if (m_shutDown) {
        StopMemoryTrimTimer();
        return;
    }
    if (m_memoryTrimConfig.reduceMemory) {
        StartMemoryTrimTimer();
    } else {
        StopMemoryTrimTimer();
    }
}

void Application::StopMemoryTrimTimer() {
    if (m_memoryTrimTimerActive && m_mainWindow && IsWindow(m_mainWindow)) {
        KillTimer(m_mainWindow, kMemoryTrimTimerId);
    }
    m_memoryTrimTimerActive = false;
    std::unique_lock<std::mutex> lock(m_logQueueMutex);
    m_trimPending = false;
    m_logQueueCv.wait(lock, [this]() { return !m_trimRunning; });
}

void Application::EnsureLogWorkerLocked() {
    if (m_logWorker.joinable()) return;
    m_logWorker = std::thread([this]() {
        for (;;) {
            std::function<void()> task;
            bool runTrim = false;
            MemoryTrimConfig runCfg{};
            {
                std::unique_lock<std::mutex> qlock(m_logQueueMutex);
                m_logQueueCv.wait(qlock, [this]() {
                    return m_logWorkerStop || !m_logTasks.empty() || m_trimPending;
                });
                if (!m_logTasks.empty()) {
                    task = std::move(m_logTasks.front());
                    m_logTasks.pop_front();
                } else if (m_trimPending) {
                    runCfg = m_pendingTrimCfg;
                    m_trimPending = false;
                    m_trimRunning = true;
                    runTrim = true;
                } else if (m_logWorkerStop) {
                    break;
                } else {
                    continue;
                }
            }
            if (task) {
                try {
                    task();
                } catch (...) {
                    // Never allow a throwing callback on the worker thread to terminate the process.
                }
                continue;
            }
            if (runTrim) {
                try {
                    const bool trimmed = EvaluateMemoryTrimOnce(runCfg, m_hooks.memoryTrimHooks);
                    if (trimmed && m_logger) {
                        (void)m_logger->LogAction(
                            L"memory-trim",
                            m_descriptor.shortName,
                            LogLevel::Information,
                            L"Automatic working-set trim");
                    }
                } catch (...) {
                    // Never allow a throwing subscriber or hook on the worker thread to terminate the process.
                }
                {
                    std::lock_guard<std::mutex> qlock(m_logQueueMutex);
                    m_trimRunning = false;
                }
                m_logQueueCv.notify_all();
            }
        }
    });
}

void Application::ScheduleLogReconfigure(
    bool enabled, uint64_t maxStorageBytes, std::function<void()> onDone) {
    std::lock_guard<std::mutex> lock(m_logQueueMutex);
    if (m_logWorkerStop) return;
    EnsureLogWorkerLocked();
    m_logTasks.push_back([this, enabled, maxStorageBytes, done = std::move(onDone)]() {
        if (m_logger) {
            m_logger->Reconfigure(enabled, maxStorageBytes);
        }
        if (done) {
            done();
        }
    });
    m_logQueueCv.notify_one();
}

void Application::ScheduleClearLog(std::function<void(ClearLogResult)> onDone) {
    std::lock_guard<std::mutex> lock(m_logQueueMutex);
    if (m_logWorkerStop) return;
    EnsureLogWorkerLocked();
    m_logTasks.push_back([this, done = std::move(onDone)]() {
        ClearLogResult res{};
        if (m_logger) {
            res = m_logger->ClearLog();
        }
        if (done) {
            done(res);
        }
    });
    m_logQueueCv.notify_one();
}

void Application::ScheduleMemoryTrim(MemoryTrimConfig cfg) {
    std::lock_guard<std::mutex> lock(m_logQueueMutex);
    if (m_logWorkerStop) return;
    EnsureLogWorkerLocked();
    // Coalesce repeated timer ticks to at most one pending automatic trim+log operation so
    // sustained storage latency can never accumulate an unbounded backlog.
    m_pendingTrimCfg = cfg;
    m_trimPending = true;
    m_logQueueCv.notify_one();
}

void Application::StopLogWorker() {
    {
        std::lock_guard<std::mutex> lock(m_logQueueMutex);
        m_logWorkerStop = true;
    }
    m_logQueueCv.notify_all();
    if (m_logWorker.joinable()) {
        m_logWorker.join();
    }
}

int Application::DefaultRunMessageLoop(HWND hwnd) const {
    if (!hwnd) return 0;
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

int Application::Run() {
    m_steps.clear();
    m_shutDown = false;
    m_configLoaded = false;
    m_loggingReady = false;
    m_mainWindow = nullptr;

    const auto validation = ValidateToolDescriptor(m_descriptor);
    if (!validation.ok) {
        return 2;
    }

    // 0. Check minimum Windows version before constructing any tool window.
    RecordStep(LifecycleStep::CheckWindowsVersion);
    const WindowsVersion detected =
        m_hooks.queryWindowsVersion ? m_hooks.queryWindowsVersion() : QueryHostWindowsVersion();
    if (detected < m_descriptor.minWindowsVersion) {
        if (m_hooks.onUnsupportedWindows) {
            m_hooks.onUnsupportedWindows(m_descriptor.minWindowsVersion, detected);
        }
        PerformShutdown(ShutdownReason::ForcedClose);
        return 3;
    }

    // 1. Resolve working directories (no splash screen: StartupContract::kShowSplashScreen == false).
    RecordStep(LifecycleStep::ResolveWorkingDirs);
    const bool dirsOk = m_hooks.resolveWorkingDirs
                            ? m_hooks.resolveWorkingDirs(m_descriptor, m_paths)
                            : DefaultResolveWorkingDirs(m_paths);
    if (!dirsOk) {
        PerformShutdown(ShutdownReason::ForcedClose);
        return 1;
    }

    // 2. Load configuration.
    RecordStep(LifecycleStep::LoadConfiguration);
    const bool cfgOk = m_hooks.loadConfiguration
                           ? m_hooks.loadConfiguration(m_descriptor, m_paths)
                           : DefaultLoadConfiguration();
    if (!cfgOk) {
        PerformShutdown(ShutdownReason::ForcedClose);
        return 1;
    }
    m_configLoaded = true;

    // 3. Initialize logging, then deliver buffered startup settings/migration lines (s3 handoff).
    RecordStep(LifecycleStep::InitLogging);
    const bool logOk = m_hooks.initLogging
                           ? m_hooks.initLogging(m_descriptor, m_paths)
                           : DefaultInitLogging();
    if (!logOk) {
        PerformShutdown(ShutdownReason::ForcedClose);
        return 1;
    }
    m_loggingReady = true;
    if (m_hooks.onStartupLog) {
        for (const auto& entry : m_pendingStartupLogs) {
            m_hooks.onStartupLog(entry);
        }
    }

    // 4. Resolve language.
    RecordStep(LifecycleStep::ResolveLanguage);
    const bool langOk = m_hooks.resolveLanguage
                            ? m_hooks.resolveLanguage(m_descriptor, m_paths)
                            : DefaultResolveLanguage();
    if (!langOk) {
        PerformShutdown(ShutdownReason::ForcedClose);
        return 1;
    }

    // 5. Construct main window directly (never a splash window).
    RecordStep(LifecycleStep::ConstructMainWindow);
    if (!m_hooks.constructMainWindow) {
        PerformShutdown(ShutdownReason::ForcedClose);
        return 1;
    }
    m_mainWindow = m_hooks.constructMainWindow(m_descriptor, m_paths);
    if (!m_mainWindow) {
        PerformShutdown(ShutdownReason::ForcedClose);
        return 1;
    }
    if (m_settings && m_memoryTrimConfig.reduceMemory) {
        StartMemoryTrimTimer();
    }

    // 6. Run message loop.
    RecordStep(LifecycleStep::RunMessageLoop);
    const int exitCode = m_hooks.runMessageLoop
                             ? m_hooks.runMessageLoop(m_mainWindow)
                             : DefaultRunMessageLoop(m_mainWindow);

    // 7-9. Shutdown: persist configuration through the close save-failure path,
    // flush log, release resources. Never opens a Donate dialog.
    if (!m_shutDown) {
        if (!RequestNormalClose()) {
            // The message loop has already exited and the save was not confirmed
            // or consented to via CloseAnyway: release resources and report failure.
            FinishShutdown(ShutdownReason::Normal);
            return (exitCode != 0) ? exitCode : 4;
        }
    }
    return exitCode;
}

bool Application::RequestNormalClose() {
    if (m_shutDown) return true;

    const bool hasPersister = static_cast<bool>(m_hooks.persistConfiguration) || static_cast<bool>(m_settings);
    if (m_configLoaded && hasPersister) {
        for (;;) {
            if (m_shutDown) return true;
            RecordStep(LifecycleStep::PersistConfiguration);
            const PersistResult res = m_hooks.persistConfiguration
                                          ? m_hooks.persistConfiguration(ShutdownReason::Normal)
                                          : DefaultPersistConfiguration();
            if (res.Ok()) {
                break;
            }
            const std::wstring prefix = (res.status == PersistStatus::ReadBackFailed)
                                            ? L"Settings read-back failed on close: "
                                            : L"Settings write refused on close: ";
            if (m_hooks.logCloseFailure) {
                m_hooks.logCloseFailure(prefix + res.detail);
            } else if (m_logger) {
                (void)m_logger->Write(LogLevel::Error, prefix + res.detail);
            }
            if (!m_hooks.onCloseSaveFailed) {
                // Fail closed: never discard unsaved changes without explicit CloseAnyway consent.
                return false;
            }
            const CloseFailureAction action = m_hooks.onCloseSaveFailed(res);
            // Session end may have completed shutdown while the failure dialog pumped messages.
            if (m_shutDown) return true;
            if (action == CloseFailureAction::Retry) {
                continue;
            }
            if (action == CloseFailureAction::Cancel) {
                return false;
            }
            // CloseAnyway: exit without another write attempt.
            break;
        }
    } else if (m_configLoaded) {
        RecordStep(LifecycleStep::PersistConfiguration);
    }

    FinishShutdown(ShutdownReason::Normal);
    return true;
}

void Application::HandleEndSession(bool sessionEnding) {
    if (!sessionEnding) return;
    PerformShutdown(ShutdownReason::EndSession);
}

void Application::RequestForcedClose() {
    PerformShutdown(ShutdownReason::ForcedClose);
}

void Application::PerformShutdown(ShutdownReason reason) {
    if (m_shutDown) return;

    if (m_configLoaded) {
        RecordStep(LifecycleStep::PersistConfiguration);
        const bool hasPersister = static_cast<bool>(m_hooks.persistConfiguration) || static_cast<bool>(m_settings);
        if (hasPersister) {
            const PersistResult res = m_hooks.persistConfiguration
                                          ? m_hooks.persistConfiguration(reason)
                                          : DefaultPersistConfiguration();
            if (!res.Ok()) {
                const std::wstring prefix = (res.status == PersistStatus::ReadBackFailed)
                                                ? L"Settings read-back failed on shutdown: "
                                                : L"Settings write refused on shutdown: ";
                if (m_hooks.logCloseFailure) {
                    m_hooks.logCloseFailure(prefix + res.detail);
                } else if (m_logger) {
                    (void)m_logger->Write(LogLevel::Error, prefix + res.detail);
                }
            }
        }
    }

    FinishShutdown(reason);
}

void Application::FinishShutdown(ShutdownReason reason) {
    if (m_shutDown) return;
    m_shutDown = true;
    m_shutdownReason = reason;

    if (m_memoryTrimTimerActive && m_mainWindow && IsWindow(m_mainWindow)) {
        KillTimer(m_mainWindow, kMemoryTrimTimerId);
    }
    m_memoryTrimTimerActive = false;
    StopLogWorker();

    if (m_loggingReady) {
        RecordStep(LifecycleStep::FlushLog);
        if (m_hooks.flushLog) {
            m_hooks.flushLog(reason);
        } else if (m_logger) {
            (void)m_logger->Flush();
            m_logger->Close();
        }
    }

    RecordStep(LifecycleStep::ReleaseResources);
    if (m_hooks.releaseResources) {
        m_hooks.releaseResources(reason);
    }
    m_mainWindow = nullptr;
}

LRESULT Application::HandleSessionMessage(Application* app, UINT msg, WPARAM wp, LPARAM /*lp*/, bool& handled) {
    if (msg == WM_QUERYENDSESSION) {
        handled = true;
        return TRUE;
    }
    if (msg == WM_ENDSESSION) {
        handled = true;
        if (app && wp != 0) {
            app->HandleEndSession(true);
        }
        return 0;
    }
    if (msg == WM_TIMER && HandleTimerMessage(app, wp)) {
        handled = true;
        return 0;
    }
    handled = false;
    return 0;
}

bool Application::HandleTimerMessage(Application* app, WPARAM timerId) {
    if (!app || timerId != kMemoryTrimTimerId) {
        return false;
    }
    if (app->m_shutDown || !app->m_memoryTrimTimerActive || !app->m_memoryTrimConfig.reduceMemory) {
        return true;
    }
    app->ScheduleMemoryTrim(app->m_memoryTrimConfig);
    return true;
}

}  // namespace rui::fw
