#include <catch2/catch_test_macros.hpp>

#include <resolute/framework/app.h>
#include <resolute/framework/logging.h>
#include <resolute/framework/settings.h>

#include <windows.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;

rui::fw::ToolDescriptor MakeTool(std::wstring shortName = L"SampleTool") {
    return rui::fw::ToolDescriptor{
        .displayName = L"Resolute Sample Tool",
        .shortName = std::move(shortName),
        .version = L"1.0.0",
        .productUrl = L"https://rizonesoft.com/downloads/sample-tool/",
        .updateShortName = L"sampletool",
        .iconId = L"wrench",
        .purpose = L"Framework logging test fixture.",
        .minWindowsVersion = rui::fw::WindowsVersion{10, 0, 0},
    };
}

class ScopedTempDir {
public:
    ScopedTempDir() {
        static std::atomic<uint64_t> seq{0};
        const auto n = seq.fetch_add(1, std::memory_order_relaxed);
        m_path = fs::temp_directory_path() /
                 (L"resolute_fw_log_test_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(n));
        std::error_code ec;
        fs::remove_all(m_path, ec);
        fs::create_directories(m_path, ec);
    }

    ~ScopedTempDir() {
        std::error_code ec;
        fs::remove_all(m_path, ec);
    }

    [[nodiscard]] const fs::path& Path() const noexcept { return m_path; }

private:
    fs::path m_path;
};

std::vector<std::string> ReadLines(const fs::path& path) {
    std::vector<std::string> lines;
    std::ifstream in(path, std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        lines.push_back(line);
    }
    return lines;
}

SYSTEMTIME FixedTime(WORD sec) {
    SYSTEMTIME st{};
    st.wYear = 2026;
    st.wMonth = 12;
    st.wDay = 7;
    st.wHour = 9;
    st.wMinute = 15;
    st.wSecond = sec;
    return st;
}

DWORD RunSampleHelper(const std::wstring& args) {
    const std::wstring exePath = fs::path(RESOLUTE_FRAMEWORK_SAMPLE).wstring();
    std::wstring cmdLine = L"\"" + exePath + L"\" " + args;

    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    REQUIRE(job != nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli{};
    jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    REQUIRE(SetInformationJobObject(job, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli)) != FALSE);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    const BOOL created = CreateProcessW(
        exePath.c_str(),
        cmdLine.data(),
        nullptr,
        nullptr,
        FALSE,
        CREATE_NO_WINDOW | CREATE_SUSPENDED,
        nullptr,
        nullptr,
        &si,
        &pi);
    REQUIRE(created != FALSE);
    if (!AssignProcessToJobObject(job, pi.hProcess)) {
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        CloseHandle(job);
        FAIL("AssignProcessToJobObject failed");
    }
    REQUIRE(ResumeThread(pi.hThread) != static_cast<DWORD>(-1));
    const DWORD waitRc = WaitForSingleObject(pi.hProcess, 15000);
    DWORD exitCode = 999;
    if (waitRc != WAIT_OBJECT_0) {
        TerminateProcess(pi.hProcess, 1);
    } else {
        REQUIRE(GetExitCodeProcess(pi.hProcess, &exitCode) != FALSE);
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(job);
    REQUIRE(waitRc == WAIT_OBJECT_0);
    return exitCode;
}

}  // namespace

TEST_CASE("Framework logging: ResolveLogDirectory covers installed and portable modes independently", "[framework]") {
    ScopedTempDir tmp;
    const auto exeDir = tmp.Path() / L"app";
    const auto localAppData = tmp.Path() / L"local";
    fs::create_directories(exeDir);
    fs::create_directories(localAppData);

    const auto tool = MakeTool(L"NetRepair");

    rui::fw::SettingsResolution portableRes;
    portableRes.ok = true;
    portableRes.mode = rui::fw::SettingsMode::Portable;
    portableRes.dataDir = exeDir;
    const auto pLog = rui::fw::ResolveLogDirectory(tool, portableRes);
    REQUIRE(pLog.ok);
    REQUIRE(pLog.mode == rui::fw::SettingsMode::Portable);
    REQUIRE(pLog.logDir == exeDir / L"Logs");
    REQUIRE(pLog.activeLogPath == exeDir / L"Logs" / L"NetRepair.log");
    REQUIRE_FALSE(fs::exists(pLog.logDir));

    rui::fw::SettingsResolution installedRes;
    installedRes.ok = true;
    installedRes.mode = rui::fw::SettingsMode::Installed;
    installedRes.dataDir = localAppData / L"Rizonesoft" / L"NetRepair";
    const auto iLog = rui::fw::ResolveLogDirectory(tool, installedRes);
    REQUIRE(iLog.ok);
    REQUIRE(iLog.mode == rui::fw::SettingsMode::Installed);
    REQUIRE(iLog.logDir == localAppData / L"Rizonesoft" / L"NetRepair" / L"Logs");
    REQUIRE(iLog.activeLogPath == localAppData / L"Rizonesoft" / L"NetRepair" / L"Logs" / L"NetRepair.log");
}

TEST_CASE("Framework logging: all five levels match committed AutoIt fixture, pack seam, and level-only ErrorCount",
          "[framework]") {
    ScopedTempDir tmp;
    const auto fixturePath = fs::path(RESOLUTE_SOURCE_ROOT) / L"tests" / L"fixtures" / L"framework" /
                             L"autoit_sample.log";
    REQUIRE(fs::exists(fixturePath));
    const auto expectedLines = ReadLines(fixturePath);
    REQUIRE(expectedLines.size() == 5);

    rui::fw::SettingsResolution res;
    res.ok = true;
    res.mode = rui::fw::SettingsMode::Portable;
    res.dataDir = tmp.Path();

    WORD sec = 2;
    rui::fw::LogIoHooks hooks;
    hooks.nowLocalTime = [&]() { return FixedTime(sec++); };

    rui::fw::Logger logger(MakeTool(), res, hooks);
    REQUIRE(logger.Open());
    REQUIRE(logger.Write(rui::fw::LogLevel::Information, L"Starting diagnostic pass on network stack."));
    REQUIRE(logger.Write(rui::fw::LogLevel::Success, L"DNS resolver cache flushed."));
    REQUIRE(logger.Write(rui::fw::LogLevel::Warning, L"Adapter Wi-Fi returned status 50."));
    REQUIRE(logger.Write(rui::fw::LogLevel::Error, L"Unable to reset Winsock catalog (5)."));
    REQUIRE(logger.Write(rui::fw::LogLevel::Finished, L"Diagnostic pass complete."));
    logger.Close();

    const auto actualLines = ReadLines(logger.ActiveLogPath());
    REQUIRE(actualLines == expectedLines);
    REQUIRE(logger.ErrorCount() == 1);

    // Level-only ErrorCount: Information containing "error" does NOT count; Error containing "successfully" DOES.
    REQUIRE(logger.Write(rui::fw::LogLevel::Information, L"0 error(s) found during verification."));
    REQUIRE(logger.ErrorCount() == 1);
    REQUIRE(logger.Write(rui::fw::LogLevel::Error, L"Completed successfully? No, verification failed."));
    REQUIRE(logger.ErrorCount() == 2);

    // Pack prefix lookup seam for s4 localization.
    const auto localizedLine = rui::fw::FormatLogLine(
        FixedTime(10),
        rui::fw::LogLevel::Warning,
        L"Disk low",
        [](rui::fw::LogLevel lvl) -> std::wstring {
            if (lvl == rui::fw::LogLevel::Warning) return L"Waarschuwing:";
            return {};
        });
    REQUIRE(localizedLine == L"2026-12-07 09:15:10 : Waarschuwing: Disk low");
}

TEST_CASE("Framework logging: LogAction and child-process TerminateProcess prove OS-flushed durability", "[framework]") {
    ScopedTempDir tmp;
    const DWORD rc = RunSampleHelper(
        L"--log-and-terminate \"" + tmp.Path().wstring() + L"\" reset-winsock network-stack");
    REQUIRE(rc == 42);

    const auto logPath = tmp.Path() / L"Logs" / L"SampleTool.log";
    REQUIRE(fs::exists(logPath));
    const auto lines = ReadLines(logPath);

    size_t matched = 0;
    for (const auto& line : lines) {
        if (line.find("action=reset-winsock") != std::string::npos &&
            line.find("target=network-stack") != std::string::npos) {
            ++matched;
        }
    }
    REQUIRE(matched == 1);
}

TEST_CASE("Framework logging: s2 settings live toggle, rotation, and restart read-back", "[framework]") {
    ScopedTempDir tmp;
    rui::fw::SettingsEnvironment env{
        .executableDir = tmp.Path(),
        .localAppDataDir = tmp.Path(),
        .hasInnoInstallMarker = [](const auto&, const auto&) { return false; },
    };

    rui::fw::Settings settings(MakeTool(), env);
    REQUIRE(settings.Load());
    REQUIRE(settings.GetInt(L"SampleTool", L"LoggingEnabled", 1) == 1);
    REQUIRE(settings.GetInt(L"SampleTool", L"LoggingStorageSize", 5242880) == 5242880);

    rui::fw::Logger logger(MakeTool(), settings.Resolution());
    std::vector<rui::fw::LogEventKind> events;
    const auto token = logger.Subscribe([&](const rui::fw::LogEvent& ev) { events.push_back(ev.kind); });

    logger.ApplySettings(settings);
    REQUIRE(logger.Open());
    REQUIRE(logger.Write(rui::fw::LogLevel::Information, L"First line before disable."));

    // Disable logging live -> writes one final notice, then silences subsequent writes.
    settings.SetInt(L"SampleTool", L"LoggingEnabled", 0);
    logger.ApplySettings(settings);
    REQUIRE_FALSE(logger.IsEnabled());
    REQUIRE(logger.Write(rui::fw::LogLevel::Information, L"Silenced while disabled."));
    const auto linesAfterDisable = ReadLines(logger.ActiveLogPath());
    REQUIRE(linesAfterDisable.size() == 2);
    REQUIRE(linesAfterDisable[1].find("Logging turned off.") != std::string::npos);

    // Re-enable and lower storage limit below current file size -> immediate rotation.
    settings.SetInt(L"SampleTool", L"LoggingEnabled", 1);
    settings.SetInt(L"SampleTool", L"LoggingStorageSize", 32);
    REQUIRE(settings.Save().Ok());
    logger.ApplySettings(settings);
    REQUIRE(logger.IsEnabled());
    REQUIRE(logger.Write(rui::fw::LogLevel::Information, L"Post-rotation line."));

    bool sawRotated = false;
    for (auto kind : events) {
        if (kind == rui::fw::LogEventKind::Rotated) sawRotated = true;
    }
    REQUIRE(sawRotated);

    size_t rotatedFiles = 0;
    for (const auto& entry : fs::directory_iterator(logger.LogDirectory())) {
        const auto name = entry.path().filename().wstring();
        if (name.starts_with(L"SampleTool.") && name.ends_with(L".log") && name != L"SampleTool.log") {
            ++rotatedFiles;
        }
    }
    REQUIRE(rotatedFiles >= 1);
    logger.Unsubscribe(token);
    logger.Close();

    // Restart reads back persisted LoggingEnabled and LoggingStorageSize.
    rui::fw::Settings restarted(MakeTool(), env);
    REQUIRE(restarted.Load());
    rui::fw::Logger restartedLogger(MakeTool(), restarted.Resolution());
    restartedLogger.ApplySettings(restarted);
    REQUIRE(restartedLogger.IsEnabled());
    REQUIRE(restartedLogger.MaxStorageBytes() == 32);
}

TEST_CASE("Framework logging: ClearLog removes only own files, handles locked file, and reopens cleanly", "[framework]") {
    ScopedTempDir tmp;
    rui::fw::SettingsResolution res;
    res.ok = true;
    res.mode = rui::fw::SettingsMode::Portable;
    res.dataDir = tmp.Path();

    rui::fw::Logger logger(MakeTool(L"SampleTool"), res);
    REQUIRE(logger.Open());
    REQUIRE(logger.Write(rui::fw::LogLevel::Information, L"Active log entry."));

    // Create an unrelated file and a rotated file for this tool.
    const auto unrelatedPath = logger.LogDirectory() / L"OtherTool.log";
    const auto rotatedPath = logger.LogDirectory() / L"SampleTool.1.log";
    {
        std::ofstream out(unrelatedPath, std::ios::binary);
        out << "keep me\n";
    }
    {
        std::ofstream out(rotatedPath, std::ios::binary);
        out << "old rotated log\n";
    }

    // Hold rotatedPath open without FILE_SHARE_DELETE to force PartiallyCleared.
    HANDLE lockHandle = CreateFileW(
        rotatedPath.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    REQUIRE(lockHandle != INVALID_HANDLE_VALUE);

    const auto partial = logger.ClearLog();
    REQUIRE(partial.status == rui::fw::ClearLogStatus::PartiallyCleared);
    REQUIRE(partial.deletedCount == 1);
    REQUIRE(partial.failedCount == 1);
    REQUIRE(partial.firstFailedFile == rotatedPath.filename().wstring());
    REQUIRE(partial.winError != 0);
    REQUIRE_FALSE(partial.errorReason.empty());
    REQUIRE(fs::exists(unrelatedPath));
    REQUIRE(partial.reopenedAfterClear);

    CloseHandle(lockHandle);

    // Now clear cleanly while enabled -> removes active + rotated, preserves unrelated, writes "Log cleared."
    const auto cleared = logger.ClearLog();
    REQUIRE(cleared.status == rui::fw::ClearLogStatus::Cleared);
    REQUIRE(cleared.deletedCount == 2);
    REQUIRE(cleared.failedCount == 0);
    REQUIRE(cleared.reopenedAfterClear);
    REQUIRE(fs::exists(unrelatedPath));
    REQUIRE_FALSE(fs::exists(rotatedPath));
    const auto reopenedLines = ReadLines(logger.ActiveLogPath());
    REQUIRE(reopenedLines.size() == 1);
    REQUIRE(reopenedLines[0].find("Log cleared.") != std::string::npos);

    // Clear while disabled -> deletes file, does not recreate, second clear reports NothingToClear.
    logger.Reconfigure(false, rui::fw::Logger::kDefaultMaxStorageBytes);
    const auto disabledClear = logger.ClearLog();
    REQUIRE(disabledClear.status == rui::fw::ClearLogStatus::Cleared);
    REQUIRE_FALSE(disabledClear.reopenedAfterClear);
    REQUIRE_FALSE(fs::exists(logger.ActiveLogPath()));

    const auto nothingClear = logger.ClearLog();
    REQUIRE(nothingClear.status == rui::fw::ClearLogStatus::NothingToClear);
}

TEST_CASE("Framework logging: write/flush failure emits RecordingStopped, maintains disk parity, and TryAgain recovers",
          "[framework]") {
    ScopedTempDir tmp;
    rui::fw::SettingsResolution res;
    res.ok = true;
    res.mode = rui::fw::SettingsMode::Portable;
    res.dataDir = tmp.Path();

    std::atomic<bool> failFlush{false};
    std::atomic<bool> failOpen{false};
    rui::fw::LogIoHooks hooks;
    hooks.openForAppend = [&](const fs::path& path, DWORD& winErr) -> HANDLE {
        if (failOpen.load()) {
            winErr = ERROR_ACCESS_DENIED;
            return INVALID_HANDLE_VALUE;
        }
        HANDLE h = CreateFileW(
            path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
            FILE_ATTRIBUTE_NORMAL, nullptr);
        winErr = (h == INVALID_HANDLE_VALUE) ? GetLastError() : ERROR_SUCCESS;
        return h;
    };
    hooks.flushHandle = [&](HANDLE h, DWORD& winErr) -> bool {
        if (failFlush.load()) {
            winErr = ERROR_DISK_FULL;
            return false;
        }
        if (!FlushFileBuffers(h)) {
            winErr = GetLastError();
            return false;
        }
        winErr = ERROR_SUCCESS;
        return true;
    };

    rui::fw::Logger logger(MakeTool(), res, hooks);
    std::vector<rui::fw::LogEventKind> events;
    logger.Subscribe([&](const rui::fw::LogEvent& ev) { events.push_back(ev.kind); });

    REQUIRE(logger.Open());
    REQUIRE(logger.Write(rui::fw::LogLevel::Information, L"Committed before failure."));
    REQUIRE(logger.Entries().size() == 1);

    // Force FlushFileBuffers failure after WriteFile succeeds: must not confirm durability or emit LineCommitted.
    failFlush.store(true);
    REQUIRE_FALSE(logger.Write(rui::fw::LogLevel::Information, L"Unflushed line."));
    REQUIRE(logger.IsWriteFailed());
    REQUIRE(logger.LastWriteError() == ERROR_DISK_FULL);
    REQUIRE(logger.Entries().size() == 1);
    REQUIRE(events.back() == rui::fw::LogEventKind::RecordingStopped);

    // Repeated failed TryAgain keeps write-failed state.
    failOpen.store(true);
    REQUIRE_FALSE(logger.TryAgain());
    REQUIRE_FALSE(logger.TryAgain());
    REQUIRE(logger.IsWriteFailed());

    // Restore flush + open: TryAgain succeeds and emits RecordingRecovered.
    failFlush.store(false);
    failOpen.store(false);
    REQUIRE(logger.TryAgain());
    REQUIRE_FALSE(logger.IsWriteFailed());
    REQUIRE(events.back() == rui::fw::LogEventKind::RecordingRecovered);

    // Also prove recovery on next ordinary Write without calling TryAgain.
    failFlush.store(true);
    REQUIRE_FALSE(logger.Write(rui::fw::LogLevel::Warning, L"Fail again."));
    REQUIRE(logger.IsWriteFailed());
    failFlush.store(false);
    REQUIRE(logger.Write(rui::fw::LogLevel::Success, L"Recovered via ordinary write."));
    REQUIRE_FALSE(logger.IsWriteFailed());
    REQUIRE(events.size() >= 2);
    REQUIRE(events[events.size() - 2] == rui::fw::LogEventKind::RecordingRecovered);
    REQUIRE(events.back() == rui::fw::LogEventKind::LineCommitted);
}

TEST_CASE("Framework logging: delayed flush on worker thread keeps UI message pump responsive", "[framework]") {
    ScopedTempDir tmp;
    rui::fw::SettingsResolution res;
    res.ok = true;
    res.mode = rui::fw::SettingsMode::Portable;
    res.dataDir = tmp.Path();

    std::atomic<bool> flushEntered{false};
    std::atomic<bool> flushCompleted{false};
    rui::fw::LogIoHooks hooks;
    hooks.flushHandle = [&](HANDLE h, DWORD& winErr) -> bool {
        flushEntered.store(true);
        Sleep(120);
        const BOOL ok = FlushFileBuffers(h);
        winErr = ok ? ERROR_SUCCESS : GetLastError();
        flushCompleted.store(true);
        return ok != FALSE;
    };

    rui::fw::Logger logger(MakeTool(), res, hooks);
    REQUIRE(logger.Open());

    HWND hwnd = CreateWindowExW(
        0, L"STATIC", L"UI Pump Probe", 0, 0, 0, 1, 1, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    REQUIRE(hwnd != nullptr);

    std::atomic<bool> workerDone{false};
    bool writeResult = false;
    std::thread worker([&]() {
        writeResult = logger.LogAction(L"repair", L"dns-cache", rui::fw::LogLevel::Success, L"flushed off UI thread");
        workerDone.store(true);
    });

    // Pump messages on the UI thread while the worker is blocked inside FlushFileBuffers.
    int pumped = 0;
    while (!workerDone.load()) {
        PostMessageW(hwnd, WM_APP + 1, 0, 0);
        MSG msg{};
        if (PeekMessageW(&msg, hwnd, 0, 0, PM_REMOVE)) {
            DispatchMessageW(&msg);
            ++pumped;
        }
        Sleep(5);
    }
    worker.join();
    DestroyWindow(hwnd);

    REQUIRE(writeResult);
    REQUIRE(flushEntered.load());
    REQUIRE(flushCompleted.load());
    REQUIRE(pumped >= 5);
}

TEST_CASE("Framework logging: Application default lifecycle delivers s2 startup logs once and flushes on shutdown",
          "[framework]") {
    ScopedTempDir tmp;
    // Seed a legacy .lng file so s2 emits both mode/path startup log and migration log.
    {
        std::ofstream out(tmp.Path() / L"SampleTool.lng", std::ios::binary);
        out << "[Settings]\r\nLoggingEnabled=1\r\n";
    }

    rui::fw::AppHooks hooks;
    hooks.settingsEnv = {
        .executableDir = tmp.Path(),
        .localAppDataDir = tmp.Path(),
        .hasInnoInstallMarker = [](const auto&, const auto&) { return false; },
    };
    hooks.constructMainWindow = [](const rui::fw::ToolDescriptor&, const rui::fw::AppPaths&) -> HWND {
        return reinterpret_cast<HWND>(static_cast<uintptr_t>(1));
    };
    hooks.runMessageLoop = [](HWND) -> int { return 0; };
    hooks.releaseResources = [](rui::fw::ShutdownReason) {};

    rui::fw::Application app(MakeTool(), std::move(hooks));
    REQUIRE(app.Run() == 0);
    REQUIRE(app.AppLogger() != nullptr);

    const auto logPath = tmp.Path() / L"Logs" / L"SampleTool.log";
    REQUIRE(fs::exists(logPath));
    const auto lines = ReadLines(logPath);

    size_t modeLines = 0;
    size_t migrationLines = 0;
    for (const auto& line : lines) {
        if (line.find("Settings mode=") != std::string::npos) ++modeLines;
        if (line.find("Migrated legacy settings") != std::string::npos) ++migrationLines;
    }
    REQUIRE(modeLines == 1);
    REQUIRE(migrationLines == 1);
}
