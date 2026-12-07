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
    // Require at least one host character after the scheme and no whitespace.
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

}  // namespace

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
    return {true, {}};
}

Application::Application(ToolDescriptor descriptor, AppHooks hooks)
    : m_descriptor(std::move(descriptor)), m_hooks(std::move(hooks)) {}

Application::~Application() {
    if (!m_shutDown && !m_steps.empty()) {
        PerformShutdown(ShutdownReason::ForcedClose);
    }
}

void Application::RecordStep(LifecycleStep step) {
    m_steps.push_back(step);
    if (m_hooks.onStep) {
        m_hooks.onStep(step);
    }
}

bool Application::DefaultResolveWorkingDirs(AppPaths& paths) const {
    paths.executableDir = QueryExecutableDirectory();
    paths.workingDir = paths.executableDir;
    paths.dataDir = paths.executableDir / m_descriptor.shortName;
    return !paths.executableDir.empty();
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
                           : true;
    if (!cfgOk) {
        PerformShutdown(ShutdownReason::ForcedClose);
        return 1;
    }
    m_configLoaded = true;

    // 3. Initialize logging.
    RecordStep(LifecycleStep::InitLogging);
    const bool logOk = m_hooks.initLogging
                           ? m_hooks.initLogging(m_descriptor, m_paths)
                           : true;
    if (!logOk) {
        PerformShutdown(ShutdownReason::ForcedClose);
        return 1;
    }
    m_loggingReady = true;

    // 4. Resolve language.
    RecordStep(LifecycleStep::ResolveLanguage);
    const bool langOk = m_hooks.resolveLanguage
                            ? m_hooks.resolveLanguage(m_descriptor, m_paths)
                            : true;
    if (!langOk) {
        PerformShutdown(ShutdownReason::ForcedClose);
        return 1;
    }

    // 5. Construct main window directly (never a splash window).
    RecordStep(LifecycleStep::ConstructMainWindow);
    if (m_hooks.constructMainWindow) {
        m_mainWindow = m_hooks.constructMainWindow(m_descriptor, m_paths);
        if (!m_mainWindow) {
            PerformShutdown(ShutdownReason::ForcedClose);
            return 1;
        }
    }

    // 6. Run message loop.
    RecordStep(LifecycleStep::RunMessageLoop);
    const int exitCode = m_hooks.runMessageLoop
                             ? m_hooks.runMessageLoop(m_mainWindow)
                             : DefaultRunMessageLoop(m_mainWindow);

    // 7-9. Shutdown: persist configuration, flush log, release resources.
    // Never opens a Donate dialog (StartupContract::kShowDonateOnClose == false).
    PerformShutdown(ShutdownReason::Normal);
    return exitCode;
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
    m_shutDown = true;
    m_shutdownReason = reason;

    if (m_configLoaded) {
        RecordStep(LifecycleStep::PersistConfiguration);
        if (m_hooks.persistConfiguration) {
            m_hooks.persistConfiguration(reason);
        }
    }

    if (m_loggingReady) {
        RecordStep(LifecycleStep::FlushLog);
        if (m_hooks.flushLog) {
            m_hooks.flushLog(reason);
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
    handled = false;
    return 0;
}

}  // namespace rui::fw
