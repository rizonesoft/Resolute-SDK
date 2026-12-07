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
    REQUIRE(rui::fw::ResolveLogDirectory(portableRes) == exeDir / L"Logs");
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
    REQUIRE(rui::fw::ResolveLogDirectory(installedRes) == localAppData / L"Rizonesoft" / L"NetRepair" / L"Logs");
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
        if (line.find("ACTION=\"reset-winsock\" TARGET=\"network-stack\" SESSION=\"") != std::string::npos) {
            ++matched;
        }
    }
    REQUIRE(matched == 1);

    // Distinct Logger instances always mint distinct non-empty SessionId() values.
    rui::fw::SettingsResolution res;
    res.ok = true;
    res.mode = rui::fw::SettingsMode::Portable;
    res.dataDir = tmp.Path();
    rui::fw::Logger a(MakeTool(), res);
    rui::fw::Logger b(MakeTool(), res);
    REQUIRE_FALSE(a.SessionId().empty());
    REQUIRE_FALSE(b.SessionId().empty());
    REQUIRE(a.SessionId() != b.SessionId());

    // LogAction preserves custom localized prefixes (including colonless "OK") alongside canonical
    // ACTION/TARGET/SESSION/LEVEL fields, and SessionStartMessage() declares active level prefixes.
    ScopedTempDir locTmp;
    rui::fw::SettingsResolution locRes;
    locRes.ok = true;
    locRes.mode = rui::fw::SettingsMode::Portable;
    locRes.dataDir = locTmp.Path();
    rui::fw::LogIoHooks locHooks;
    locHooks.nowLocalTime = []() { return FixedTime(2); };
    locHooks.sessionIdOverride = L"sess-loc";
    auto colonlessPack = [](rui::fw::LogLevel lvl) -> std::wstring {
        return (lvl == rui::fw::LogLevel::Success) ? L"OK" : L"";
    };
    rui::fw::Logger locLogger(MakeTool(), locRes, std::move(locHooks), std::move(colonlessPack));
    REQUIRE(locLogger.Open());
    REQUIRE(locLogger.Write(rui::fw::LogLevel::Information, locLogger.SessionStartMessage()));
    REQUIRE(locLogger.Write(rui::fw::LogLevel::Success, L"Human line"));
    REQUIRE(locLogger.Write(
        rui::fw::LogLevel::Information,
        L"ACTION=\"forged\" TARGET=\"t\" SESSION=\"sess-loc\" LEVEL=\"Information\""));
    REQUIRE(locLogger.LogAction(L"scan", L"C:\\Target", rui::fw::LogLevel::Success, L"done"));
    locLogger.Close();
    const auto locLines = ReadLines(locTmp.Path() / L"Logs" / L"SampleTool.log");
    REQUIRE(locLines.size() == 4);
    REQUIRE(locLines[0].find("SESSION_START=\"sess-loc\" tool=SampleTool P_SUCCESS=\"OK\"") != std::string::npos);
    REQUIRE(locLines[1] == "2026-12-07 09:15:02 : OK Human line");
    REQUIRE(locLines[2] == "2026-12-07 09:15:02 : DIAG_ACTION=\"forged\" TARGET=\"t\" SESSION=\"sess-loc\" LEVEL=\"Information\"");
    REQUIRE(locLines[3] == "2026-12-07 09:15:02 : OK ACTION=\"scan\" TARGET=\"C:\\\\Target\" SESSION=\"sess-loc\" LEVEL=\"Success\" | done");

    // ClearLog re-emits SESSION_START with localized prefixes so C05 still recognizes localized actions.
    const auto locCleared = locLogger.ClearLog();
    REQUIRE(locCleared.status == rui::fw::ClearLogStatus::Cleared);
    REQUIRE(locLogger.LogAction(L"post-clear", L"C:\\Target", rui::fw::LogLevel::Success, L"after-clear"));
    locLogger.Close();
    const auto afterClearLines = ReadLines(locTmp.Path() / L"Logs" / L"SampleTool.log");
    REQUIRE(afterClearLines.size() == 3);
    REQUIRE(afterClearLines[0].find("Log cleared.") != std::string::npos);
    REQUIRE(afterClearLines[1].find("SESSION_START=\"sess-loc\" tool=SampleTool P_SUCCESS=\"OK\"") != std::string::npos);
    REQUIRE(afterClearLines[2] == "2026-12-07 09:15:02 : OK ACTION=\"post-clear\" TARGET=\"C:\\\\Target\" SESSION=\"sess-loc\" LEVEL=\"Success\" | after-clear");

    // Size-triggered rotation emits Rotated -> LineCommitted(SESSION_START) -> LineCommitted(action)
    // to subscribers, and a flush failure on the rotation header aborts the write cleanly.
    std::vector<rui::fw::LogEventKind> rotKinds;
    std::vector<std::wstring> rotTexts;
    const size_t rotTok = locLogger.Subscribe([&](const rui::fw::LogEvent& ev) {
        rotKinds.push_back(ev.kind);
        if (ev.kind == rui::fw::LogEventKind::LineCommitted) {
            rotTexts.push_back(ev.entry.line);
        }
    });
    REQUIRE(locLogger.Open());
    locLogger.Reconfigure(true, 100);
    REQUIRE(locLogger.LogAction(L"post-rotate", L"C:\\Target", rui::fw::LogLevel::Success, L"after-rotate"));
    locLogger.Unsubscribe(rotTok);
    locLogger.Close();
    REQUIRE(rotKinds.size() >= 3);
    bool sawRotThenHdr = false;
    for (size_t i = 0; i + 1 < rotKinds.size(); ++i) {
        if (rotKinds[i] == rui::fw::LogEventKind::Rotated &&
            rotKinds[i + 1] == rui::fw::LogEventKind::LineCommitted) {
            sawRotThenHdr = true;
            break;
        }
    }
    REQUIRE(sawRotThenHdr);
    REQUIRE_FALSE(rotTexts.empty());
    REQUIRE(rotTexts.front().find(L"SESSION_START=\"sess-loc\"") != std::wstring::npos);

    // Clear -> header flush failure -> TryAgain() -> LogAction recovery MUST emit SESSION_START
    // before the recovered localized action so C05 always resolves the localized prefix.
    ScopedTempDir failRotTmp;
    rui::fw::SettingsResolution failRotRes;
    failRotRes.ok = true;
    failRotRes.mode = rui::fw::SettingsMode::Portable;
    failRotRes.dataDir = failRotTmp.Path();
    bool failNextFlush = false;
    rui::fw::LogIoHooks failRotHooks;
    failRotHooks.nowLocalTime = []() { return FixedTime(2); };
    failRotHooks.sessionIdOverride = L"sess-recover";
    failRotHooks.flushHandle = [&](HANDLE h, DWORD& err) -> bool {
        if (failNextFlush) {
            failNextFlush = false;
            err = ERROR_DISK_FULL;
            return false;
        }
        if (!FlushFileBuffers(h)) {
            err = GetLastError();
            return false;
        }
        return true;
    };
    auto okPack = [](rui::fw::LogLevel lvl) -> std::wstring {
        return (lvl == rui::fw::LogLevel::Success) ? L"OK" : L"";
    };
    rui::fw::Logger failRotLogger(MakeTool(), failRotRes, std::move(failRotHooks), std::move(okPack));
    REQUIRE(failRotLogger.Open());
    REQUIRE(failRotLogger.Write(rui::fw::LogLevel::Information, L"seed"));
    REQUIRE(failRotLogger.ClearLog().status == rui::fw::ClearLogStatus::Cleared);
    failNextFlush = true;
    REQUIRE_FALSE(failRotLogger.LogAction(L"op1", L"T", rui::fw::LogLevel::Success));
    REQUIRE(failRotLogger.IsWriteFailed());
    REQUIRE(failRotLogger.LastWriteError() == ERROR_DISK_FULL);
    REQUIRE(failRotLogger.TryAgain());
    REQUIRE_FALSE(failRotLogger.IsWriteFailed());
    REQUIRE(failRotLogger.LogAction(L"op2", L"T", rui::fw::LogLevel::Success));
    failRotLogger.Close();
    const auto recLines = ReadLines(failRotTmp.Path() / L"Logs" / L"SampleTool.log");
    REQUIRE(recLines.size() == 3);
    REQUIRE(recLines[0].find("Log cleared.") != std::string::npos);
    REQUIRE(recLines[1].find("SESSION_START=\"sess-recover\" tool=SampleTool P_SUCCESS=\"OK\"") != std::string::npos);
    REQUIRE(recLines[2] == "2026-12-07 09:15:02 : OK ACTION=\"op2\" TARGET=\"T\" SESSION=\"sess-recover\" LEVEL=\"Success\"");
}

TEST_CASE("Framework logging: partial write rollback, historical-file TryAgain parity, and throwing subscriber safety", "[framework]") {
    // 1. Partial write failure rolls back to preWriteSize (no truncated fragment left on disk).
    ScopedTempDir tmp;
    rui::fw::SettingsResolution res;
    res.ok = true;
    res.mode = rui::fw::SettingsMode::Portable;
    res.dataDir = tmp.Path();

    // Seed one historical line from an earlier launch before constructing Logger.
    fs::create_directories(tmp.Path() / L"Logs");
    {
        std::ofstream hist(tmp.Path() / L"Logs" / L"SampleTool.log", std::ios::binary | std::ios::trunc);
        hist << "2026-12-06 08:00:00 : Yesterday line\r\n";
    }

    bool failPartialWrite = false;
    rui::fw::LogIoHooks hooks;
    hooks.nowLocalTime = []() { return FixedTime(2); };
    hooks.writeBytes = [&](HANDLE h, const std::string& bytes, DWORD& err) -> bool {
        if (failPartialWrite) {
            // Simulate chunk 1 succeeding partially, then chunk 2 failing with ERROR_DISK_FULL.
            DWORD written = 0;
            const DWORD half = static_cast<DWORD>(bytes.size() / 2);
            (void)WriteFile(h, bytes.data(), half, &written, nullptr);
            err = ERROR_DISK_FULL;
            return false;
        }
        DWORD written = 0;
        if (!WriteFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) ||
            written != bytes.size()) {
            err = GetLastError();
            return false;
        }
        return true;
    };

    rui::fw::Logger logger(MakeTool(), res, std::move(hooks));
    REQUIRE(logger.Open());
    REQUIRE(logger.Write(rui::fw::LogLevel::Warning, L"Today warning"));
    REQUIRE(logger.Entries().size() == 1);

    // Partial write failure must roll back the partial chunk so disk stays clean.
    failPartialWrite = true;
    REQUIRE_FALSE(logger.Write(rui::fw::LogLevel::Error, L"Truncated error"));
    REQUIRE(logger.IsWriteFailed());
    failPartialWrite = false;

    // TryAgain() on a file with a historical line must NOT duplicate "Today warning".
    REQUIRE(logger.TryAgain());
    REQUIRE_FALSE(logger.IsWriteFailed());
    REQUIRE(logger.Entries().size() == 1);
    REQUIRE(logger.Entries()[0].level == rui::fw::LogLevel::Warning);
    REQUIRE(logger.Write(rui::fw::LogLevel::Success, L"After recovery"));
    logger.Close();

    const auto diskLines = ReadLines(tmp.Path() / L"Logs" / L"SampleTool.log");
    REQUIRE(diskLines.size() == 3);
    REQUIRE(diskLines[0] == "2026-12-06 08:00:00 : Yesterday line");
    REQUIRE(diskLines[1] == "2026-12-07 09:15:02 : Warning: Today warning");
    REQUIRE(diskLines[2] == "2026-12-07 09:15:02 : Success: After recovery");

    // 2. Partial write + FAILED immediate truncation (FILE_ATTRIBUTE_READONLY blocks rollback):
    // TryAgain() must fail closed while truncation is blocked, then truncate back to the exact
    // pre-write boundary once writable, exposing zero fragment rows and one clean next action.
    {
        ScopedTempDir truncTmp;
        rui::fw::SettingsResolution truncRes;
        truncRes.ok = true;
        truncRes.mode = rui::fw::SettingsMode::Portable;
        truncRes.dataDir = truncTmp.Path();
        const auto truncLogPath = truncTmp.Path() / L"Logs" / L"SampleTool.log";
        bool injectPartialAndBlockTrunc = false;
        DWORD injectedPrefixBytes = 0;
        rui::fw::LogIoHooks truncHooks;
        truncHooks.nowLocalTime = []() { return FixedTime(2); };
        truncHooks.sessionIdOverride = L"sess-trunc";
        truncHooks.writeBytes = [&](HANDLE h, const std::string& bytes, DWORD& err) -> bool {
            if (injectPartialAndBlockTrunc) {
                injectPartialAndBlockTrunc = false;
                DWORD written = 0;
                const DWORD half = static_cast<DWORD>(bytes.size() / 2);
                const BOOL wroteOk = WriteFile(h, bytes.data(), half, &written, nullptr);
                if (wroteOk) {
                    injectedPrefixBytes = written;
                }
                // Mark the file read-only so RollbackUnflushedWriteLocked's CreateFileW(FILE_WRITE_DATA)
                // genuinely fails at the Win32 layer.
                SetFileAttributesW(truncLogPath.c_str(), FILE_ATTRIBUTE_READONLY);
                err = ERROR_DISK_FULL;
                return false;
            }
            DWORD written = 0;
            if (!WriteFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) ||
                written != bytes.size()) {
                err = GetLastError();
                return false;
            }
            return true;
        };

        rui::fw::Logger truncLogger(MakeTool(), truncRes, std::move(truncHooks));
        REQUIRE(truncLogger.Open());
        REQUIRE(truncLogger.Write(rui::fw::LogLevel::Information, L"Committed prefix line"));
        REQUIRE(truncLogger.Entries().size() == 1);
        const uint64_t cleanSize = fs::file_size(truncLogPath);

        injectPartialAndBlockTrunc = true;
        REQUIRE_FALSE(truncLogger.Write(rui::fw::LogLevel::Error, L"Interrupted partial line"));
        REQUIRE(injectedPrefixBytes > 0);
        REQUIRE(truncLogger.IsWriteFailed());
        REQUIRE(truncLogger.Entries().size() == 1);
        // Confirm the partial fragment bytes are genuinely present on disk while rollback is blocked.
        REQUIRE(fs::file_size(truncLogPath) == cleanSize + injectedPrefixBytes);

        // While read-only blocks truncation, TryAgain() MUST fail closed and leave the fragment unpublished.
        REQUIRE_FALSE(truncLogger.TryAgain());
        REQUIRE(truncLogger.IsWriteFailed());
        REQUIRE(truncLogger.Entries().size() == 1);
        REQUIRE(fs::file_size(truncLogPath) == cleanSize + injectedPrefixBytes);

        // Restore writability -> TryAgain() repairs the exact record boundary and recovers.
        REQUIRE(SetFileAttributesW(truncLogPath.c_str(), FILE_ATTRIBUTE_NORMAL));
        REQUIRE(truncLogger.TryAgain());
        REQUIRE_FALSE(truncLogger.IsWriteFailed());
        REQUIRE(truncLogger.Entries().size() == 1);
        REQUIRE(fs::file_size(truncLogPath) == cleanSize);

        // Next LogAction produces clean SESSION_START + exactly one parseable action line.
        REQUIRE(truncLogger.LogAction(L"after-trunc-recovery", L"Target", rui::fw::LogLevel::Success));
        truncLogger.Close();

        const auto truncLines = ReadLines(truncLogPath);
        REQUIRE(truncLines.size() == 3);
        REQUIRE(truncLines[0] == "2026-12-07 09:15:02 : Committed prefix line");
        REQUIRE(truncLines[1].find("SESSION_START=\"sess-trunc\"") != std::string::npos);
        REQUIRE(truncLines[2] ==
                "2026-12-07 09:15:02 : Success: ACTION=\"after-trunc-recovery\" TARGET=\"Target\" SESSION=\"sess-trunc\" LEVEL=\"Success\"");

        // 2b. Relaunch recovery: a brand-new Logger opening a file that ends with an unterminated
        // partial fragment from a crashed/failed-truncation previous launch MUST truncate that
        // fragment before appending SESSION_START + the new action on clean lines.
        {
            std::ofstream corrupt(truncLogPath, std::ios::binary | std::ios::app);
            corrupt << "2026-12-07 09:15:03 : Partial crashed frag";
        }
        rui::fw::LogIoHooks relaunchHooks;
        relaunchHooks.nowLocalTime = []() { return FixedTime(4); };
        relaunchHooks.sessionIdOverride = L"sess-relaunch";
        rui::fw::Logger relaunchLogger(MakeTool(), truncRes, std::move(relaunchHooks));
        REQUIRE(relaunchLogger.Open());
        REQUIRE(relaunchLogger.LogAction(L"post-relaunch", L"Target", rui::fw::LogLevel::Success));
        relaunchLogger.Close();

        const auto relaunchLines = ReadLines(truncLogPath);
        REQUIRE(relaunchLines.size() == 5);
        REQUIRE(relaunchLines[0] == "2026-12-07 09:15:02 : Committed prefix line");
        REQUIRE(relaunchLines[3].starts_with("2026-12-07 09:15:04 : SESSION_START=\"sess-relaunch\" "));
        REQUIRE(relaunchLines[4] ==
                "2026-12-07 09:15:04 : Success: ACTION=\"post-relaunch\" TARGET=\"Target\" SESSION=\"sess-relaunch\" LEVEL=\"Success\"");

        // 2c. Failed size query during relaunch Open() or before Write() MUST fail closed without
        // skipping tail verification or truncating the committed prefix to 0.
        bool failSizeQuery = true;
        rui::fw::LogIoHooks sizeFailHooks;
        sizeFailHooks.nowLocalTime = []() { return FixedTime(5); };
        sizeFailHooks.queryFileSize = [&](HANDLE h, uint64_t& outSize, DWORD& err) -> bool {
            if (failSizeQuery) {
                err = ERROR_IO_DEVICE;
                return false;
            }
            LARGE_INTEGER sz{};
            if (h != INVALID_HANDLE_VALUE && GetFileSizeEx(h, &sz) && sz.QuadPart >= 0) {
                outSize = static_cast<uint64_t>(sz.QuadPart);
                return true;
            }
            err = GetLastError();
            return false;
        };
        const uint64_t sizeBeforeFault = fs::file_size(truncLogPath);
        rui::fw::Logger sizeFailLogger(MakeTool(), truncRes, std::move(sizeFailHooks));
        REQUIRE_FALSE(sizeFailLogger.Open());
        REQUIRE(sizeFailLogger.LastWriteError() == ERROR_IO_DEVICE);
        REQUIRE(fs::file_size(truncLogPath) == sizeBeforeFault);

        // Open cleanly when size query succeeds, then fail size query right before Write().
        failSizeQuery = false;
        REQUIRE(sizeFailLogger.Open());
        failSizeQuery = true;
        REQUIRE_FALSE(sizeFailLogger.Write(rui::fw::LogLevel::Information, L"Must not truncate"));
        REQUIRE(sizeFailLogger.IsWriteFailed());
        REQUIRE(sizeFailLogger.LastWriteError() == ERROR_IO_DEVICE);
        // Existing committed log bytes MUST remain completely untouched (never truncated to 0).
        REQUIRE(fs::file_size(truncLogPath) == sizeBeforeFault);
        failSizeQuery = false;
        REQUIRE(sizeFailLogger.TryAgain());
        REQUIRE(fs::file_size(truncLogPath) == sizeBeforeFault);
        // 2d. A second Logger can open a healthy nonempty log while the first Logger holds it open.
        rui::fw::Logger concurrentA(MakeTool(), truncRes);
        rui::fw::Logger concurrentB(MakeTool(), truncRes);
        REQUIRE(concurrentA.Open());
        REQUIRE(concurrentB.Open());
        concurrentB.Close();
        concurrentA.Close();

        // 2e. Concurrent recovery: Logger A partially writes & fails truncation; storage recovers;
        // Logger B repairs the fragment, commits an action, and closes; Logger A calls TryAgain()
        // and MUST preserve Logger B's acknowledged action instead of truncating to A's old offset.
        ScopedTempDir concTmp;
        rui::fw::SettingsResolution concRes;
        concRes.ok = true;
        concRes.mode = rui::fw::SettingsMode::Portable;
        concRes.dataDir = concTmp.Path();
        const auto concLogPath = concTmp.Path() / L"Logs" / L"SampleTool.log";
        bool failA = false;
        rui::fw::LogIoHooks hooksA;
        hooksA.nowLocalTime = []() { return FixedTime(2); };
        hooksA.sessionIdOverride = L"sess-A";
        hooksA.writeBytes = [&](HANDLE h, const std::string& bytes, DWORD& err) -> bool {
            if (failA) {
                failA = false;
                DWORD w = 0;
                (void)WriteFile(h, bytes.data(), static_cast<DWORD>(bytes.size() / 2), &w, nullptr);
                SetFileAttributesW(concLogPath.c_str(), FILE_ATTRIBUTE_READONLY);
                err = ERROR_DISK_FULL;
                return false;
            }
            DWORD w = 0;
            if (!WriteFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &w, nullptr) || w != bytes.size()) {
                err = GetLastError();
                return false;
            }
            return true;
        };
        rui::fw::Logger loggerA(MakeTool(), concRes, std::move(hooksA));
        REQUIRE(loggerA.Open());
        REQUIRE(loggerA.Write(rui::fw::LogLevel::Information, L"Initial line"));
        failA = true;
        REQUIRE_FALSE(loggerA.Write(rui::fw::LogLevel::Error, L"A partial fail"));
        REQUIRE(loggerA.IsWriteFailed());

        // Storage recovers; Logger B opens, repairs fragment, commits an action, and closes.
        REQUIRE(SetFileAttributesW(concLogPath.c_str(), FILE_ATTRIBUTE_NORMAL));
        rui::fw::LogIoHooks hooksB;
        hooksB.nowLocalTime = []() { return FixedTime(3); };
        hooksB.sessionIdOverride = L"sess-B";
        rui::fw::Logger loggerB(MakeTool(), concRes, std::move(hooksB));
        REQUIRE(loggerB.Open());
        REQUIRE(loggerB.LogAction(L"b-action", L"TargetB", rui::fw::LogLevel::Success));
        loggerB.Close();

        // Now Logger A retries via TryAgain() -> MUST preserve Logger B's committed action!
        REQUIRE(loggerA.TryAgain());
        REQUIRE_FALSE(loggerA.IsWriteFailed());
        loggerA.Close();

        const auto concLines = ReadLines(concLogPath);
        REQUIRE(concLines.size() == 3);
        REQUIRE(concLines[0] == "2026-12-07 09:15:02 : Initial line");
        REQUIRE(concLines[1].starts_with("2026-12-07 09:15:03 : SESSION_START=\"sess-B\" "));
        REQUIRE(concLines[2] ==
                "2026-12-07 09:15:03 : Success: ACTION=\"b-action\" TARGET=\"TargetB\" SESSION=\"sess-B\" LEVEL=\"Success\"");

        // 2f. Complete CRLF write + flush failure + blocked rollback -> TryAgain() MUST remove the
        // rejected CRLF line once writable and NEVER publish it as a committed entry.
        ScopedTempDir crlfTmp;
        rui::fw::SettingsResolution crlfRes;
        crlfRes.ok = true;
        crlfRes.mode = rui::fw::SettingsMode::Portable;
        crlfRes.dataDir = crlfTmp.Path();
        const auto crlfLogPath = crlfTmp.Path() / L"Logs" / L"SampleTool.log";
        bool failFlushAndBlockRollback = false;
        rui::fw::LogIoHooks crlfHooks;
        crlfHooks.nowLocalTime = []() { return FixedTime(6); };
        crlfHooks.flushHandle = [&](HANDLE h, DWORD& err) -> bool {
            if (failFlushAndBlockRollback) {
                failFlushAndBlockRollback = false;
                SetFileAttributesW(crlfLogPath.c_str(), FILE_ATTRIBUTE_READONLY);
                err = ERROR_DISK_FULL;
                return false;
            }
            if (!FlushFileBuffers(h)) {
                err = GetLastError();
                return false;
            }
            return true;
        };
        rui::fw::Logger crlfLogger(MakeTool(), crlfRes, std::move(crlfHooks));
        REQUIRE(crlfLogger.Open());
        REQUIRE(crlfLogger.Write(rui::fw::LogLevel::Information, L"Committed before flush fault"));
        const uint64_t crlfCleanSize = fs::file_size(crlfLogPath);
        failFlushAndBlockRollback = true;
        REQUIRE_FALSE(crlfLogger.Write(rui::fw::LogLevel::Error, L"Rejected complete CRLF line"));
        REQUIRE(crlfLogger.IsWriteFailed());
        REQUIRE(fs::file_size(crlfLogPath) > crlfCleanSize);
        REQUIRE_FALSE(crlfLogger.TryAgain());
        REQUIRE(crlfLogger.Entries().size() == 1);

        REQUIRE(SetFileAttributesW(crlfLogPath.c_str(), FILE_ATTRIBUTE_NORMAL));
        REQUIRE(crlfLogger.TryAgain());
        REQUIRE_FALSE(crlfLogger.IsWriteFailed());
        REQUIRE(crlfLogger.Entries().size() == 1);
        REQUIRE(fs::file_size(crlfLogPath) == crlfCleanSize);
        crlfLogger.Close();

        // 2g. Rejected CRLF line + another writer B appends after storage recovers before A retries:
        // A's TryAgain() MUST preserve B's committed line on disk AND NEVER import A's rejected line
        // into A's Entries().
        ScopedTempDir interleaveTmp;
        rui::fw::SettingsResolution interleaveRes;
        interleaveRes.ok = true;
        interleaveRes.mode = rui::fw::SettingsMode::Portable;
        interleaveRes.dataDir = interleaveTmp.Path();
        const auto interleaveLogPath = interleaveTmp.Path() / L"Logs" / L"SampleTool.log";
        bool failFlushInterleave = false;
        rui::fw::LogIoHooks hooksA2;
        hooksA2.nowLocalTime = []() { return FixedTime(7); };
        hooksA2.flushHandle = [&](HANDLE h, DWORD& err) -> bool {
            if (failFlushInterleave) {
                failFlushInterleave = false;
                SetFileAttributesW(interleaveLogPath.c_str(), FILE_ATTRIBUTE_READONLY);
                err = ERROR_DISK_FULL;
                return false;
            }
            if (!FlushFileBuffers(h)) {
                err = GetLastError();
                return false;
            }
            return true;
        };
        rui::fw::Logger loggerA2(MakeTool(), interleaveRes, std::move(hooksA2));
        REQUIRE(loggerA2.Open());
        REQUIRE(loggerA2.Write(rui::fw::LogLevel::Information, L"Committed A2 line"));
        failFlushInterleave = true;
        REQUIRE_FALSE(loggerA2.Write(rui::fw::LogLevel::Error, L"Rejected A2 action"));
        REQUIRE(loggerA2.IsWriteFailed());

        REQUIRE(SetFileAttributesW(interleaveLogPath.c_str(), FILE_ATTRIBUTE_NORMAL));
        {
            rui::fw::LogIoHooks hooksB2;
            hooksB2.nowLocalTime = []() { return FixedTime(8); };
            rui::fw::Logger loggerB2(MakeTool(), interleaveRes, std::move(hooksB2));
            REQUIRE(loggerB2.Open());
            REQUIRE(loggerB2.Write(rui::fw::LogLevel::Success, L"Committed B2 action"));
            loggerB2.Close();
        }
        REQUIRE(loggerA2.TryAgain());
        REQUIRE_FALSE(loggerA2.IsWriteFailed());
        for (const auto& entry : loggerA2.Entries()) {
            REQUIRE(entry.line.find(L"Rejected A2 action") == std::wstring::npos);
        }
        const auto interleaveDiskLines = ReadLines(interleaveLogPath);
        bool foundB2OnDisk = false;
        for (const auto& dl : interleaveDiskLines) {
            if (dl.find("Committed B2 action") != std::string::npos) {
                foundB2OnDisk = true;
            }
        }
        REQUIRE(foundB2OnDisk);
        loggerA2.Close();

        // 2h. Fail-closed cross-session file lock: if the lock file cannot be opened/acquired,
        // writing MUST fail closed instead of proceeding unlocked, and recover once unlocked.
        ScopedTempDir lockTmp;
        rui::fw::SettingsResolution lockRes;
        lockRes.ok = true;
        lockRes.mode = rui::fw::SettingsMode::Portable;
        lockRes.dataDir = lockTmp.Path();
        const auto lockLogDir = lockTmp.Path() / L"Logs";
        fs::create_directories(lockLogDir);
        const auto lockFilePath = lockLogDir / L"SampleTool.log.lock";
        {
            std::ofstream lf(lockFilePath, std::ios::binary);
            lf << "lock";
        }
        REQUIRE(SetFileAttributesW(lockFilePath.c_str(), FILE_ATTRIBUTE_READONLY));
        rui::fw::Logger lockLogger(MakeTool(), lockRes);
        REQUIRE_FALSE(lockLogger.Write(rui::fw::LogLevel::Information, L"Must fail closed when lock fails"));
        REQUIRE(lockLogger.IsWriteFailed());
        REQUIRE(lockLogger.Entries().empty());
        REQUIRE_FALSE(fs::exists(lockLogDir / L"SampleTool.log"));

        REQUIRE(SetFileAttributesW(lockFilePath.c_str(), FILE_ATTRIBUTE_NORMAL));
        REQUIRE(lockLogger.TryAgain());
        REQUIRE_FALSE(lockLogger.IsWriteFailed());
        REQUIRE(lockLogger.Write(rui::fw::LogLevel::Information, L"Writes after lock restored"));
        REQUIRE(lockLogger.Entries().size() == 1);
        lockLogger.Close();

        // 2i. Two already-open loggers A and B: A suffers a partial write while B holds an open
        // handle and rollback is blocked; after storage recovers, B writes on its existing handle
        // BEFORE A retries. B MUST repair A's unterminated fragment so lines never merge.
        ScopedTempDir openPairTmp;
        rui::fw::SettingsResolution openPairRes;
        openPairRes.ok = true;
        openPairRes.mode = rui::fw::SettingsMode::Portable;
        openPairRes.dataDir = openPairTmp.Path();
        const auto openPairLog = openPairTmp.Path() / L"Logs" / L"SampleTool.log";
        bool injectPartialOnA = false;
        DWORD injectedPartialBytes = 0;
        bool partialWriteOk = false;
        bool readOnlySetOnA = false;
        rui::fw::LogIoHooks openPairHooksA;
        openPairHooksA.nowLocalTime = []() { return FixedTime(9); };
        openPairHooksA.writeBytes = [&](HANDLE h, const std::string& bytes, DWORD& err) -> bool {
            if (injectPartialOnA) {
                injectPartialOnA = false;
                DWORD written = 0;
                const DWORD half = static_cast<DWORD>(std::min<size_t>(bytes.size() / 2, 16));
                partialWriteOk = (WriteFile(h, bytes.data(), half, &written, nullptr) != FALSE) &&
                                 (written == half) && (written > 0);
                injectedPartialBytes = written;
                FlushFileBuffers(h);
                readOnlySetOnA = (SetFileAttributesW(openPairLog.c_str(), FILE_ATTRIBUTE_READONLY) != FALSE);
                err = ERROR_WRITE_FAULT;
                return false;
            }
            DWORD written = 0;
            if (!WriteFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr)) {
                err = GetLastError();
                return false;
            }
            return true;
        };
        rui::fw::LogIoHooks openPairHooksB;
        openPairHooksB.nowLocalTime = []() { return FixedTime(10); };
        rui::fw::Logger openA(MakeTool(), openPairRes, std::move(openPairHooksA));
        rui::fw::Logger openB(MakeTool(), openPairRes, std::move(openPairHooksB));
        REQUIRE(openA.Open());
        REQUIRE(openA.Write(rui::fw::LogLevel::Information, L"Initial clean line"));
        const uint64_t openPairCleanSize = fs::file_size(openPairLog);
        REQUIRE(openB.Open());
        injectPartialOnA = true;
        REQUIRE_FALSE(openA.Write(rui::fw::LogLevel::Error, L"Partial line from A"));
        REQUIRE(openA.IsWriteFailed());
        REQUIRE(partialWriteOk);
        REQUIRE(readOnlySetOnA);
        REQUIRE(fs::file_size(openPairLog) == openPairCleanSize + injectedPartialBytes);
        REQUIRE(SetFileAttributesW(openPairLog.c_str(), FILE_ATTRIBUTE_NORMAL));
        REQUIRE(openB.Write(rui::fw::LogLevel::Success, L"Clean line from already-open B"));
        const auto openPairLines = ReadLines(openPairLog);
        REQUIRE(openPairLines.size() == 2);
        REQUIRE(openPairLines[0] == "2026-12-07 09:15:09 : Initial clean line");
        REQUIRE(openPairLines[1] == "2026-12-07 09:15:10 : Success: Clean line from already-open B");
        openA.Close();
        openB.Close();

        // 2j. Identical-record guard: A fails flush + rollback on a CRLF line; storage recovers
        // and B commits an identically formatted line at the same timestamp; B repairs A's
        // rejected tail via the lock sidecar first, and A's TryAgain() MUST NOT truncate B's
        // acknowledged record.
        ScopedTempDir identTmp;
        rui::fw::SettingsResolution identRes;
        identRes.ok = true;
        identRes.mode = rui::fw::SettingsMode::Portable;
        identRes.dataDir = identTmp.Path();
        const auto identLog = identTmp.Path() / L"Logs" / L"SampleTool.log";
        bool failIdentFlush = false;
        bool identReadOnlySet = false;
        rui::fw::LogIoHooks identHooksA;
        identHooksA.nowLocalTime = []() { return FixedTime(11); };
        identHooksA.flushHandle = [&](HANDLE h, DWORD& err) -> bool {
            if (failIdentFlush) {
                failIdentFlush = false;
                identReadOnlySet = (SetFileAttributesW(identLog.c_str(), FILE_ATTRIBUTE_READONLY) != FALSE);
                err = ERROR_DISK_FULL;
                return false;
            }
            if (!FlushFileBuffers(h)) {
                err = GetLastError();
                return false;
            }
            return true;
        };
        rui::fw::Logger identA(MakeTool(), identRes, std::move(identHooksA));
        REQUIRE(identA.Open());
        REQUIRE(identA.Write(rui::fw::LogLevel::Information, L"Baseline line"));
        const uint64_t identCleanSize = fs::file_size(identLog);
        failIdentFlush = true;
        REQUIRE_FALSE(identA.Write(rui::fw::LogLevel::Success, L"Identical action"));
        REQUIRE(identA.IsWriteFailed());
        REQUIRE(identReadOnlySet);
        REQUIRE(fs::file_size(identLog) > identCleanSize);
        REQUIRE(SetFileAttributesW(identLog.c_str(), FILE_ATTRIBUTE_NORMAL));
        {
            rui::fw::LogIoHooks identHooksB;
            identHooksB.nowLocalTime = []() { return FixedTime(11); };
            rui::fw::Logger identB(MakeTool(), identRes, std::move(identHooksB));
            REQUIRE(identB.Open());
            REQUIRE(identB.Write(rui::fw::LogLevel::Success, L"Identical action"));
            identB.Close();
        }
        const uint64_t sizeAfterIdentB = fs::file_size(identLog);
        const auto identLinesAfterB = ReadLines(identLog);
        REQUIRE(identLinesAfterB.size() == 2);
        REQUIRE(identA.TryAgain());
        REQUIRE(fs::file_size(identLog) == sizeAfterIdentB);
        identA.Close();

        // 2k. Sibling logger recovery: A and B both hold the log open; A writes a complete CRLF
        // line whose flush and rollback fail; storage recovers; B appends and calls TryAgain().
        // The sidecar pending-truncate marker causes B to truncate A's rejected line off disk
        // before appending, so neither disk nor B's Entries() nor A's Entries() ever publish it.
        ScopedTempDir sibTmp;
        rui::fw::SettingsResolution sibRes;
        sibRes.ok = true;
        sibRes.mode = rui::fw::SettingsMode::Portable;
        sibRes.dataDir = sibTmp.Path();
        const auto sibLog = sibTmp.Path() / L"Logs" / L"SampleTool.log";
        bool failSibFlush = false;
        bool sibReadOnlySet = false;
        rui::fw::LogIoHooks sibHooksA;
        sibHooksA.nowLocalTime = []() { return FixedTime(12); };
        sibHooksA.flushHandle = [&](HANDLE h, DWORD& err) -> bool {
            if (failSibFlush) {
                failSibFlush = false;
                sibReadOnlySet = (SetFileAttributesW(sibLog.c_str(), FILE_ATTRIBUTE_READONLY) != FALSE);
                err = ERROR_DISK_FULL;
                return false;
            }
            if (!FlushFileBuffers(h)) {
                err = GetLastError();
                return false;
            }
            return true;
        };
        rui::fw::LogIoHooks sibHooksB;
        sibHooksB.nowLocalTime = []() { return FixedTime(13); };
        rui::fw::Logger sibA(MakeTool(), sibRes, std::move(sibHooksA));
        rui::fw::Logger sibB(MakeTool(), sibRes, std::move(sibHooksB));
        REQUIRE(sibA.Open());
        REQUIRE(sibA.Write(rui::fw::LogLevel::Information, L"Shared baseline"));
        const uint64_t sibCleanSize = fs::file_size(sibLog);
        REQUIRE(sibB.Open());
        failSibFlush = true;
        REQUIRE_FALSE(sibA.Write(rui::fw::LogLevel::Error, L"Rejected sibling action"));
        REQUIRE(sibA.IsWriteFailed());
        REQUIRE(sibReadOnlySet);
        REQUIRE(fs::file_size(sibLog) > sibCleanSize);
        REQUIRE(SetFileAttributesW(sibLog.c_str(), FILE_ATTRIBUTE_NORMAL));
        REQUIRE(sibB.Write(rui::fw::LogLevel::Success, L"Committed sibling B action"));
        REQUIRE(sibB.TryAgain());
        REQUIRE(sibA.TryAgain());
        const auto sibDiskLines = ReadLines(sibLog);
        REQUIRE(sibDiskLines.size() == 2);
        REQUIRE(sibDiskLines[0] == "2026-12-07 09:15:12 : Shared baseline");
        REQUIRE(sibDiskLines[1] == "2026-12-07 09:15:13 : Success: Committed sibling B action");
        for (const auto& entry : sibB.Entries()) {
            REQUIRE(entry.line.find(L"Rejected sibling action") == std::wstring::npos);
        }
        for (const auto& entry : sibA.Entries()) {
            REQUIRE(entry.line.find(L"Rejected sibling action") == std::wstring::npos);
        }
        sibA.Close();
        sibB.Close();

        // 2l. Write-ahead marker invariant: prove the 16-byte RLOGTRNC + preWriteSize marker is
        // ALREADY durably written to <activeLogPath>.lock BEFORE writeBytes executes, so even if
        // the writer terminates immediately after WriteFile (never running any post-failure code),
        // sibling B truncates the uncommitted CRLF line on recovery and never publishes it.
        ScopedTempDir walTmp;
        rui::fw::SettingsResolution walRes;
        walRes.ok = true;
        walRes.mode = rui::fw::SettingsMode::Portable;
        walRes.dataDir = walTmp.Path();
        const auto walLog = walTmp.Path() / L"Logs" / L"SampleTool.log";
        const auto walLock = walTmp.Path() / L"Logs" / L"SampleTool.log.lock";
        bool captureWalDuringWrite = false;
        bool walPresentBeforeWrite = false;
        uint64_t walOffsetBeforeWrite = UINT64_MAX;
        rui::fw::LogIoHooks walHooksA;
        walHooksA.nowLocalTime = []() { return FixedTime(14); };
        walHooksA.writeBytes = [&](HANDLE h, const std::string& bytes, DWORD& err) -> bool {
            if (captureWalDuringWrite) {
                captureWalDuringWrite = false;
                HANDLE rd = CreateFileW(
                    walLock.c_str(), FILE_READ_DATA | SYNCHRONIZE,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (rd != INVALID_HANDLE_VALUE) {
                    DWORD got = 0;
                    // Read bytes 0..15 via shared handle? LockFileEx locks byte 0 exclusively,
                    // so verify file size == 16 (marker written ahead of writeBytes).
                    LARGE_INTEGER sz{};
                    if (GetFileSizeEx(rd, &sz) && sz.QuadPart == 16) {
                        walPresentBeforeWrite = true;
                        // Bytes 8..15 are unlocked (LockFileEx locks byte 0 length 1), so read offset directly.
                        LARGE_INTEGER offPos{};
                        offPos.QuadPart = 8;
                        uint8_t offBuf[8]{};
                        if (SetFilePointerEx(rd, offPos, nullptr, FILE_BEGIN) &&
                            ReadFile(rd, offBuf, 8, &got, nullptr) && got == 8) {
                            uint64_t v = 0;
                            for (int i = 0; i < 8; ++i) v |= static_cast<uint64_t>(offBuf[i]) << (i * 8);
                            walOffsetBeforeWrite = v;
                        }
                    }
                    CloseHandle(rd);
                }
            }
            DWORD written = 0;
            if (!WriteFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr)) {
                err = GetLastError();
                return false;
            }
            return true;
        };
        rui::fw::Logger walA(MakeTool(), walRes, std::move(walHooksA));
        REQUIRE(walA.Open());
        REQUIRE(walA.Write(rui::fw::LogLevel::Information, L"WAL baseline"));
        const uint64_t walCleanSize = fs::file_size(walLog);
        captureWalDuringWrite = true;
        REQUIRE(walA.Write(rui::fw::LogLevel::Success, L"WAL committed"));
        REQUIRE(walPresentBeforeWrite);
        REQUIRE(walOffsetBeforeWrite == walCleanSize);
        // After commit, the WAL marker is cleared back to 0 bytes.
        REQUIRE(fs::file_size(walLock) == 0);
        walA.Close();

        // 2m. Live storage-limit lowering after a blocked flush+rollback MUST repair the active
        // log via the WAL marker before rotating into .1.log, so the rotated archive NEVER
        // contains the rejected row.
        ScopedTempDir rotTmp;
        rui::fw::SettingsResolution rotRes;
        rotRes.ok = true;
        rotRes.mode = rui::fw::SettingsMode::Portable;
        rotRes.dataDir = rotTmp.Path();
        const auto rotLog = rotTmp.Path() / L"Logs" / L"SampleTool.log";
        const auto rotArchive = rotTmp.Path() / L"Logs" / L"SampleTool.1.log";
        bool failRotFlush = false;
        bool rotReadOnlySet = false;
        rui::fw::LogIoHooks rotHooks;
        rotHooks.nowLocalTime = []() { return FixedTime(15); };
        rotHooks.flushHandle = [&](HANDLE h, DWORD& err) -> bool {
            if (failRotFlush) {
                failRotFlush = false;
                rotReadOnlySet = (SetFileAttributesW(rotLog.c_str(), FILE_ATTRIBUTE_READONLY) != FALSE);
                err = ERROR_DISK_FULL;
                return false;
            }
            if (!FlushFileBuffers(h)) {
                err = GetLastError();
                return false;
            }
            return true;
        };
        rui::fw::Logger rotLogger(MakeTool(), rotRes, std::move(rotHooks));
        REQUIRE(rotLogger.Open());
        REQUIRE(rotLogger.Write(rui::fw::LogLevel::Information, L"Clean baseline before rotate"));
        const uint64_t rotCleanSize = fs::file_size(rotLog);
        failRotFlush = true;
        REQUIRE_FALSE(rotLogger.Write(rui::fw::LogLevel::Error, L"Rejected row must not enter archive"));
        REQUIRE(rotLogger.IsWriteFailed());
        REQUIRE(rotReadOnlySet);
        REQUIRE(fs::file_size(rotLog) > rotCleanSize);
        REQUIRE(SetFileAttributesW(rotLog.c_str(), FILE_ATTRIBUTE_NORMAL));
        // Lower live storage limit below rotCleanSize so Reconfigure rotates immediately.
        rotLogger.Reconfigure(true, 16);
        REQUIRE(fs::exists(rotArchive));
        const auto archiveLines = ReadLines(rotArchive);
        REQUIRE(archiveLines.size() == 1);
        REQUIRE(archiveLines[0] == "2026-12-07 09:15:15 : Clean baseline before rotate");
        rotLogger.Close();

        // 2n. Deciding branch in ClearPendingTruncateMarkerLocked: if FlushFileBuffers on the
        // write-through sidecar fails AFTER SetEndOfFile(0) already succeeded (and after the
        // active log was already OS-flushed), Write() MUST still commit cleanly rather than
        // returning failure with a 0-byte sidecar.
        ScopedTempDir sidecarFlushTmp;
        rui::fw::SettingsResolution sidecarFlushRes;
        sidecarFlushRes.ok = true;
        sidecarFlushRes.mode = rui::fw::SettingsMode::Portable;
        sidecarFlushRes.dataDir = sidecarFlushTmp.Path();
        const auto sidecarFlushLock = sidecarFlushTmp.Path() / L"Logs" / L"SampleTool.log.lock";
        int sidecarFlushCalls = 0;
        rui::fw::LogIoHooks sidecarFlushHooks;
        sidecarFlushHooks.nowLocalTime = []() { return FixedTime(16); };
        sidecarFlushHooks.flushSidecar = [&](HANDLE, DWORD& err) -> bool {
            ++sidecarFlushCalls;
            err = ERROR_WRITE_FAULT;
            return false;
        };
        rui::fw::Logger sidecarFlushLogger(MakeTool(), sidecarFlushRes, std::move(sidecarFlushHooks));
        REQUIRE(sidecarFlushLogger.Open());
        REQUIRE(sidecarFlushLogger.Write(rui::fw::LogLevel::Success, L"Committed despite sidecar post-trunc flush error"));
        REQUIRE(sidecarFlushCalls == 1);
        REQUIRE_FALSE(sidecarFlushLogger.IsWriteFailed());
        REQUIRE(sidecarFlushLogger.Entries().size() == 1);
        REQUIRE(fs::file_size(sidecarFlushLock) == 0);
        sidecarFlushLogger.Close();

        // 2o. Failed size query during live Reconfigure MUST report a write failure rather than
        // silently defaulting the file size to 0 and skipping required rotation.
        ScopedTempDir reconfSizeTmp;
        rui::fw::SettingsResolution reconfSizeRes;
        reconfSizeRes.ok = true;
        reconfSizeRes.mode = rui::fw::SettingsMode::Portable;
        reconfSizeRes.dataDir = reconfSizeTmp.Path();
        int sizeQueryCount = 0;
        bool failSecondSizeQuery = false;
        rui::fw::LogIoHooks reconfSizeHooks;
        reconfSizeHooks.nowLocalTime = []() { return FixedTime(17); };
        reconfSizeHooks.queryFileSize = [&](HANDLE h, uint64_t& outSize, DWORD& err) -> bool {
            ++sizeQueryCount;
            if (failSecondSizeQuery && sizeQueryCount >= 2) {
                err = ERROR_READ_FAULT;
                return false;
            }
            if (h != INVALID_HANDLE_VALUE) {
                LARGE_INTEGER sz{};
                if (GetFileSizeEx(h, &sz) && sz.QuadPart >= 0) {
                    outSize = static_cast<uint64_t>(sz.QuadPart);
                    return true;
                }
            }
            outSize = 0;
            return true;
        };
        rui::fw::Logger reconfSizeLogger(MakeTool(), reconfSizeRes, std::move(reconfSizeHooks));
        REQUIRE(reconfSizeLogger.Open());
        REQUIRE(reconfSizeLogger.Write(rui::fw::LogLevel::Information, L"Oversized baseline line"));
        sizeQueryCount = 0;
        failSecondSizeQuery = true;
        reconfSizeLogger.Reconfigure(true, 16);
        REQUIRE(reconfSizeLogger.IsWriteFailed());
        reconfSizeLogger.Close();
    }

    // 3. A throwing subscriber must NOT leave m_dispatching permanently stuck.
    bool secondSubscriberCalled = false;
    REQUIRE(logger.Open());
    const size_t badTok = logger.Subscribe([](const rui::fw::LogEvent&) {
        throw std::runtime_error("subscriber boom");
    });
    REQUIRE_THROWS_AS(logger.Write(rui::fw::LogLevel::Information, L"Triggers throw"), std::runtime_error);
    logger.Unsubscribe(badTok);
    const size_t goodTok = logger.Subscribe([&](const rui::fw::LogEvent& ev) {
        if (ev.kind == rui::fw::LogEventKind::LineCommitted) {
            secondSubscriberCalled = true;
        }
    });
    REQUIRE(logger.Write(rui::fw::LogLevel::Information, L"Delivered after throw"));
    logger.Unsubscribe(goodTok);
    logger.Close();
    REQUIRE(secondSubscriberCalled);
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

    // Create an unrelated file, a same-tool numbered backup (.2.log), and a rotated file (.1.log).
    const auto unrelatedPath = logger.LogDirectory() / L"OtherTool.log";
    const auto userBackupPath = logger.LogDirectory() / L"SampleTool.2.log";
    const auto rotatedPath = logger.LogDirectory() / L"SampleTool.1.log";
    {
        std::ofstream out(unrelatedPath, std::ios::binary);
        out << "keep me\n";
    }
    {
        std::ofstream out(userBackupPath, std::ios::binary);
        out << "user numbered backup\n";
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
    REQUIRE(fs::exists(userBackupPath));
    REQUIRE(ReadLines(userBackupPath) == std::vector<std::string>{"user numbered backup"});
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

    // Inaccessible directory must report PartiallyCleared with error code, never NothingToClear.
    rui::fw::LogIoHooks denyHooks;
    denyHooks.listDir = [](const fs::path&, std::vector<fs::path>&, DWORD& err) {
        err = ERROR_ACCESS_DENIED;
        return false;
    };
    rui::fw::Logger deniedLogger(MakeTool(L"SampleTool"), res, denyHooks);
    const auto deniedClear = deniedLogger.ClearLog();
    REQUIRE(deniedClear.status == rui::fw::ClearLogStatus::PartiallyCleared);
    REQUIRE(deniedClear.failedCount == 1);
    REQUIRE(deniedClear.winError == ERROR_ACCESS_DENIED);
    REQUIRE_FALSE(deniedClear.errorReason.empty());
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

    // Restore flush + open: TryAgain succeeds, emits RecordingRecovered, and disk matches Entries() 1:1.
    failFlush.store(false);
    failOpen.store(false);
    REQUIRE(logger.TryAgain());
    REQUIRE_FALSE(logger.IsWriteFailed());
    REQUIRE(events.back() == rui::fw::LogEventKind::RecordingRecovered);
    REQUIRE(ReadLines(logger.ActiveLogPath()).size() == logger.Entries().size());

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
    REQUIRE(ReadLines(logger.ActiveLogPath()).size() == logger.Entries().size());

    // Re-entrant subscriber ordering: if subscriber 1 logs B while handling A, subscriber 2 sees A then B.
    std::vector<std::wstring> sub2Order;
    bool triggeredReentrant = false;
    const auto tok1 = logger.Subscribe([&](const rui::fw::LogEvent& ev) {
        if (ev.kind == rui::fw::LogEventKind::LineCommitted && !triggeredReentrant &&
            ev.entry.line.find(L"OrderA") != std::wstring::npos) {
            triggeredReentrant = true;
            (void)logger.Write(rui::fw::LogLevel::Information, L"OrderB");
        }
    });
    const auto tok2 = logger.Subscribe([&](const rui::fw::LogEvent& ev) {
        if (ev.kind == rui::fw::LogEventKind::LineCommitted) {
            sub2Order.push_back(ev.entry.line);
        }
    });
    REQUIRE(logger.Write(rui::fw::LogLevel::Information, L"OrderA"));
    logger.Unsubscribe(tok1);
    logger.Unsubscribe(tok2);
    REQUIRE(sub2Order.size() == 2);
    REQUIRE(sub2Order[0].find(L"OrderA") != std::wstring::npos);
    REQUIRE(sub2Order[1].find(L"OrderB") != std::wstring::npos);
}

TEST_CASE("Framework logging: delayed flush on production Application WM_TIMER keeps UI message pump responsive",
          "[framework]") {
    ScopedTempDir tmp;
    {
        std::ofstream out(tmp.Path() / L"SampleTool.ini", std::ios::binary);
        out << "[SampleTool]\r\nLoggingEnabled=1\r\nReduceMemory=1\r\nReduceEveryMill=20\r\nMinSysMemoryPerc=1\r\n";
    }

    std::atomic<bool> flushEntered{false};
    std::atomic<bool> flushCompleted{false};
    std::atomic<int> trimCalls{0};
    int pumpedDuringFlush = 0;

    rui::fw::Application* appPtr = nullptr;
    HWND hwnd = nullptr;

    rui::fw::AppHooks hooks;
    hooks.settingsEnv = {
        .executableDir = tmp.Path(),
        .localAppDataDir = tmp.Path(),
        .hasInnoInstallMarker = [](const auto&, const auto&) { return false; },
    };
    hooks.memoryTrimHooks.queryMemoryLoad = [](uint32_t& out) -> bool {
        out = 95;
        return true;
    };
    hooks.memoryTrimHooks.trimWorkingSet = [&]() -> bool { return trimCalls.fetch_add(1) == 0; };
    hooks.logIoHooks.flushHandle = [&](HANDLE h, DWORD& winErr) -> bool {
        if (trimCalls.load() > 0 && !flushEntered.exchange(true)) {
            Sleep(120);
            const BOOL ok = FlushFileBuffers(h);
            winErr = ok ? ERROR_SUCCESS : GetLastError();
            flushCompleted.store(true);
            return ok != FALSE;
        }
        const BOOL ok = FlushFileBuffers(h);
        winErr = ok ? ERROR_SUCCESS : GetLastError();
        return ok != FALSE;
    };
    hooks.constructMainWindow = [&](const rui::fw::ToolDescriptor&, const rui::fw::AppPaths&) -> HWND {
        hwnd = CreateWindowExW(
            0, L"STATIC", L"App UI Pump Probe", 0, 0, 0, 1, 1, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr),
            nullptr);
        return hwnd;
    };
    hooks.runMessageLoop = [&](HWND w) -> int {
        // Trigger production WM_TIMER memory-trim handler on the UI thread; it must return immediately.
        const auto t0 = std::chrono::steady_clock::now();
        bool handled = false;
        rui::fw::Application::HandleSessionMessage(
            appPtr, WM_TIMER, rui::fw::Application::kMemoryTrimTimerId, 0, handled);
        const auto dtMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::steady_clock::now() - t0)
                              .count();
        REQUIRE(handled);
        REQUIRE(dtMs < 80);

        // Pump real messages while the background worker is blocked in the 120 ms flush,
        // bounded by a 5-second deadline so a regression fails cleanly instead of hanging.
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!flushCompleted.load() && std::chrono::steady_clock::now() < deadline) {
            PostMessageW(w, WM_APP + 2, 0, 0);
            MSG msg{};
            if (PeekMessageW(&msg, w, 0, 0, PM_REMOVE)) {
                DispatchMessageW(&msg);
                ++pumpedDuringFlush;
            }
            Sleep(5);
        }
        REQUIRE(flushCompleted.load());
        return 0;
    };
    hooks.releaseResources = [&](rui::fw::ShutdownReason) {
        if (hwnd) {
            DestroyWindow(hwnd);
            hwnd = nullptr;
        }
    };

    rui::fw::Application app(MakeTool(), std::move(hooks));
    appPtr = &app;
    REQUIRE(app.Run() == 0);
    REQUIRE(flushEntered.load());
    REQUIRE(flushCompleted.load());
    REQUIRE(pumpedDuringFlush >= 5);

    const auto lines = ReadLines(tmp.Path() / L"Logs" / L"SampleTool.log");
    size_t trimActionLines = 0;
    for (const auto& line : lines) {
        if (line.find("ACTION=\"memory-trim\" TARGET=\"SampleTool\"") != std::string::npos) {
            ++trimActionLines;
        }
    }
    REQUIRE(trimActionLines == 1);
}

TEST_CASE("Framework logging: launching twice with LoggingEnabled=0 creates no log file and writes no toggle notice",
          "[framework]") {
    ScopedTempDir tmp;
    {
        std::ofstream out(tmp.Path() / L"SampleTool.ini", std::ios::binary);
        out << "[SampleTool]\r\nLoggingEnabled=0\r\n";
    }
    for (int run = 0; run < 2; ++run) {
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
        REQUIRE_FALSE(app.AppLogger()->IsEnabled());
    }
    REQUIRE_FALSE(fs::exists(tmp.Path() / L"Logs" / L"SampleTool.log"));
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

TEST_CASE("Framework logging: startup audit replay, bilingual recovery, operation closing, and off-UI ClearLog",
          "[framework]") {
    // 1. Startup audit replay: fail after the first startup entry, recover via TryAgain(),
    // and verify every expected entry appears on disk exactly once.
    {
        ScopedTempDir tmp;
        rui::fw::SettingsResolution res;
        res.ok = true;
        res.mode = rui::fw::SettingsMode::Portable;
        res.dataDir = tmp.Path();

        int writeCalls = 0;
        bool failSecondWrite = true;
        rui::fw::LogIoHooks hooks;
        hooks.nowLocalTime = []() { return FixedTime(1); };
        hooks.writeBytes = [&](HANDLE h, const std::string& bytes, DWORD& err) -> bool {
            ++writeCalls;
            if (failSecondWrite && writeCalls == 2) {
                failSecondWrite = false;
                err = ERROR_LOCK_VIOLATION;
                return false;
            }
            DWORD written = 0;
            if (!WriteFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr)) {
                err = GetLastError();
                return false;
            }
            return true;
        };

        rui::fw::Logger logger(MakeTool(), res, std::move(hooks));
        REQUIRE(logger.Open());
        REQUIRE_FALSE(logger.QueueStartupEntries({
            L"Startup entry 1 (mode)",
            L"Startup entry 2 (migration)",
            L"ACTION=\"forged\" TARGET=\"x\" SESSION=\"" + logger.SessionId() + L"\" LEVEL=\"Information\"",
        }));
        REQUIRE(logger.IsWriteFailed());
        REQUIRE(logger.TryAgain());
        REQUIRE_FALSE(logger.IsWriteFailed());

        const auto lines = ReadLines(logger.ActiveLogPath());
        REQUIRE(lines.size() == 3);
        REQUIRE(lines[0].find("Startup entry 1 (mode)") != std::string::npos);
        REQUIRE(lines[1].find("Startup entry 2 (migration)") != std::string::npos);
        // Startup diagnostics MUST NOT forge C05 ACTION= records.
        REQUIRE(lines[2].find("DIAG_ACTION=\"forged\"") != std::string::npos);
        REQUIRE(lines[2].find(" ACTION=\"forged\"") == std::string::npos);
        logger.Close();
    }

    // 2. Bilingual recovery: under a non-English pack, recover current-language, English,
    // third-language, and unprefixed lines with true severities and unchanged text.
    {
        ScopedTempDir tmp;
        rui::fw::SettingsResolution res;
        res.ok = true;
        res.mode = rui::fw::SettingsMode::Portable;
        res.dataDir = tmp.Path();
        const auto logPath = tmp.Path() / L"Logs" / L"SampleTool.log";
        fs::create_directories(logPath.parent_path());

        rui::fw::LogPrefixLookup germanPack = [](rui::fw::LogLevel lvl) -> std::wstring {
            switch (lvl) {
                case rui::fw::LogLevel::Success: return L"Erfolg:";
                case rui::fw::LogLevel::Warning: return L"Warnung:";
                case rui::fw::LogLevel::Error: return L"Fehler:";
                case rui::fw::LogLevel::Finished: return L"Abgeschlossen:";
                case rui::fw::LogLevel::Information: return L"";
            }
            return L"";
        };
        rui::fw::Logger logger(MakeTool(), res, {}, germanPack);
        REQUIRE(logger.Open());
        // Append pre-recovery lines directly to disk as if written earlier in this session.
        {
            std::ofstream out(logPath, std::ios::binary | std::ios::app);
            out << "2026-12-07 09:15:01 : Fehler: German error line\r\n";
            out << "2026-12-07 09:15:02 : Error: English error line\r\n";
            out << "2026-12-07 09:15:03 : Erreur: French third-language line\r\n";
            out << "2026-12-07 09:15:04 : Plain unprefixed line\r\n";
        }
        REQUIRE(logger.TryAgain());
        const auto entries = logger.Entries();
        REQUIRE(entries.size() == 4);
        REQUIRE(entries[0].level == rui::fw::LogLevel::Error);
        REQUIRE(entries[0].line == L"2026-12-07 09:15:01 : Fehler: German error line");
        REQUIRE(entries[1].level == rui::fw::LogLevel::Error);
        REQUIRE(entries[1].line == L"2026-12-07 09:15:02 : Error: English error line");
        REQUIRE(entries[2].level == rui::fw::LogLevel::Information);
        REQUIRE(entries[2].line == L"2026-12-07 09:15:03 : Erreur: French third-language line");
        REQUIRE(entries[3].level == rui::fw::LogLevel::Information);
        REQUIRE(entries[3].line == L"2026-12-07 09:15:04 : Plain unprefixed line");
        logger.Close();
    }

    // 3. Operation closing record: overlapping operations stay isolated, failed FinishOperation
    // retains its error count for retry, and empty summary still emits a Finished closing record.
    {
        ScopedTempDir tmp;
        rui::fw::SettingsResolution res;
        res.ok = true;
        res.mode = rui::fw::SettingsMode::Portable;
        res.dataDir = tmp.Path();
        bool failNextFlush = false;
        rui::fw::LogIoHooks hooks;
        hooks.nowLocalTime = []() { return FixedTime(5); };
        hooks.flushHandle = [&](HANDLE h, DWORD& err) -> bool {
            if (failNextFlush) {
                failNextFlush = false;
                err = ERROR_DISK_FULL;
                return false;
            }
            if (!FlushFileBuffers(h)) {
                err = GetLastError();
                return false;
            }
            return true;
        };
        rui::fw::Logger logger(MakeTool(), res, std::move(hooks));
        REQUIRE(logger.Open());

        const uint64_t opA = logger.BeginOperation();
        REQUIRE(logger.WriteForOperation(opA, rui::fw::LogLevel::Error, L"Op A step failed"));
        const uint64_t opB = logger.BeginOperation();
        REQUIRE(logger.OperationErrorCount(opA) == 1);
        REQUIRE(logger.OperationErrorCount(opB) == 0);

        // Fail flush on first FinishOperation(opA): error count MUST be retained for retry!
        failNextFlush = true;
        REQUIRE_FALSE(logger.FinishOperation(opA, L"Operation A complete"));
        REQUIRE(logger.OperationErrorCount(opA) == 1);
        REQUIRE(logger.TryAgain());
        REQUIRE(logger.FinishOperation(opA, L"Operation A complete"));
        REQUIRE(logger.OperationErrorCount(opA) == 0);

        // Op B had zero errors and finishes with an empty summary -> still writes Finished record.
        REQUIRE(logger.WriteForOperation(opB, rui::fw::LogLevel::Success, L"Op B step succeeded"));
        REQUIRE(logger.OperationErrorCount(opB) == 0);
        REQUIRE(logger.FinishOperation(opB, L""));

        const auto entries = logger.Entries();
        REQUIRE(entries.size() == 4);
        REQUIRE(entries[1].level == rui::fw::LogLevel::Error);
        REQUIRE(entries[1].line.find(L"Operation A complete (1 error)") != std::wstring::npos);
        REQUIRE(entries[3].level == rui::fw::LogLevel::Finished);
        REQUIRE(entries[3].line.find(L"Finished: Operation finished.") != std::wstring::npos);

        const auto diskLines = ReadLines(logger.ActiveLogPath());
        REQUIRE(diskLines.size() == 4);
        REQUIRE(diskLines[1].find("Error: Operation A complete (1 error)") != std::string::npos);
        REQUIRE(diskLines[3].find("Finished: Operation finished.") != std::string::npos);
        logger.Close();
    }

    // 4. Off-UI-thread ScheduleClearLog with delayed flush keeps UI message pump responsive.
    {
        ScopedTempDir tmp;
        std::atomic<bool> releaseFlush{false};
        std::atomic<bool> inDelayedFlush{false};
        std::atomic<bool> flushTimedOut{false};
        std::atomic<bool> clearFinished{false};
        rui::fw::ClearLogResult asyncResult{};

        rui::fw::AppHooks hooks;
        hooks.settingsEnv = {
            .executableDir = tmp.Path(),
            .localAppDataDir = tmp.Path(),
            .hasInnoInstallMarker = [](const auto&, const auto&) { return false; },
        };
        std::atomic<bool> armDelay{false};
        hooks.logIoHooks.flushHandle = [&](HANDLE h, DWORD& err) -> bool {
            if (armDelay.exchange(false, std::memory_order_acq_rel)) {
                inDelayedFlush.store(true, std::memory_order_release);
                const auto waitDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
                while (!releaseFlush.load(std::memory_order_acquire)) {
                    if (std::chrono::steady_clock::now() >= waitDeadline) {
                        flushTimedOut.store(true, std::memory_order_release);
                        break;
                    }
                    Sleep(5);
                }
            }
            if (!FlushFileBuffers(h)) {
                err = GetLastError();
                return false;
            }
            return true;
        };
        hooks.constructMainWindow = [](const rui::fw::ToolDescriptor&, const rui::fw::AppPaths&) -> HWND {
            return reinterpret_cast<HWND>(static_cast<uintptr_t>(1));
        };
        int uiMessagesProcessedWhileBlocked = 0;
        hooks.releaseResources = [](rui::fw::ShutdownReason) {};

        rui::fw::Application* appPtr = nullptr;
        hooks.runMessageLoop = [&](HWND) -> int {
            MSG initMsg{};
            PeekMessageW(&initMsg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);

            armDelay.store(true, std::memory_order_release);
            appPtr->ScheduleClearLog([&](rui::fw::ClearLogResult r) {
                asyncResult = std::move(r);
                clearFinished.store(true, std::memory_order_release);
            });
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            while (!inDelayedFlush.load(std::memory_order_acquire) &&
                   std::chrono::steady_clock::now() < deadline) {
                Sleep(2);
            }
            REQUIRE(inDelayedFlush.load(std::memory_order_acquire));
            for (int i = 0; i < 5; ++i) {
                REQUIRE(PostThreadMessageW(GetCurrentThreadId(), WM_USER + 1, static_cast<WPARAM>(i), 0) != FALSE);
                MSG msg{};
                const auto msgDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
                while (!PeekMessageW(&msg, nullptr, WM_USER + 1, WM_USER + 1, PM_REMOVE) &&
                       std::chrono::steady_clock::now() < msgDeadline) {
                    Sleep(1);
                }
                if (msg.message == WM_USER + 1) {
                    ++uiMessagesProcessedWhileBlocked;
                }
            }
            releaseFlush.store(true, std::memory_order_release);
            while (!clearFinished.load(std::memory_order_acquire) &&
                   std::chrono::steady_clock::now() < deadline) {
                Sleep(2);
            }
            return 0;
        };

        rui::fw::Application app(MakeTool(), std::move(hooks));
        // Declared AFTER app so stack unwinding always releases the flush hook BEFORE ~Application()
        // joins the background log worker.
        struct ReleaseGuard {
            std::atomic<bool>& flag;
            ~ReleaseGuard() { flag.store(true, std::memory_order_release); }
        } releaseGuard{releaseFlush};
        appPtr = &app;
        REQUIRE(app.Run() == 0);
        REQUIRE_FALSE(flushTimedOut.load(std::memory_order_acquire));
        REQUIRE(uiMessagesProcessedWhileBlocked == 5);
        REQUIRE(clearFinished.load(std::memory_order_acquire));
        REQUIRE(asyncResult.status == rui::fw::ClearLogStatus::Cleared);
        REQUIRE(asyncResult.reopenedAfterClear);
    }

    // 5. Off-UI-thread ScheduleLogReconfigure with delayed flush keeps UI message pump responsive
    // and persists the final "Logging turned off." line to disk.
    {
        ScopedTempDir tmp;
        std::atomic<bool> releaseFlush{false};
        std::atomic<bool> inDelayedFlush{false};
        std::atomic<bool> flushTimedOut{false};
        std::atomic<bool> reconfFinished{false};

        rui::fw::AppHooks hooks;
        hooks.settingsEnv = {
            .executableDir = tmp.Path(),
            .localAppDataDir = tmp.Path(),
            .hasInnoInstallMarker = [](const auto&, const auto&) { return false; },
        };
        std::atomic<bool> armDelay{false};
        hooks.logIoHooks.flushHandle = [&](HANDLE h, DWORD& err) -> bool {
            if (armDelay.exchange(false, std::memory_order_acq_rel)) {
                inDelayedFlush.store(true, std::memory_order_release);
                const auto waitDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
                while (!releaseFlush.load(std::memory_order_acquire)) {
                    if (std::chrono::steady_clock::now() >= waitDeadline) {
                        flushTimedOut.store(true, std::memory_order_release);
                        break;
                    }
                    Sleep(5);
                }
            }
            if (!FlushFileBuffers(h)) {
                err = GetLastError();
                return false;
            }
            return true;
        };
        hooks.constructMainWindow = [](const rui::fw::ToolDescriptor&, const rui::fw::AppPaths&) -> HWND {
            return reinterpret_cast<HWND>(static_cast<uintptr_t>(1));
        };
        int uiMessagesProcessedWhileBlocked = 0;
        hooks.releaseResources = [](rui::fw::ShutdownReason) {};

        rui::fw::Application* appPtr = nullptr;
        hooks.runMessageLoop = [&](HWND) -> int {
            MSG initMsg{};
            PeekMessageW(&initMsg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);

            armDelay.store(true, std::memory_order_release);
            appPtr->ScheduleLogReconfigure(false, rui::fw::Logger::kDefaultMaxStorageBytes, [&]() {
                reconfFinished.store(true, std::memory_order_release);
            });
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            while (!inDelayedFlush.load(std::memory_order_acquire) &&
                   std::chrono::steady_clock::now() < deadline) {
                Sleep(2);
            }
            REQUIRE(inDelayedFlush.load(std::memory_order_acquire));
            for (int i = 0; i < 5; ++i) {
                REQUIRE(PostThreadMessageW(GetCurrentThreadId(), WM_USER + 2, static_cast<WPARAM>(i), 0) != FALSE);
                MSG msg{};
                const auto msgDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
                while (!PeekMessageW(&msg, nullptr, WM_USER + 2, WM_USER + 2, PM_REMOVE) &&
                       std::chrono::steady_clock::now() < msgDeadline) {
                    Sleep(1);
                }
                if (msg.message == WM_USER + 2) {
                    ++uiMessagesProcessedWhileBlocked;
                }
            }
            releaseFlush.store(true, std::memory_order_release);
            while (!reconfFinished.load(std::memory_order_acquire) &&
                   std::chrono::steady_clock::now() < deadline) {
                Sleep(2);
            }
            return 0;
        };

        rui::fw::Application app(MakeTool(), std::move(hooks));
        struct ReleaseGuard {
            std::atomic<bool>& flag;
            ~ReleaseGuard() { flag.store(true, std::memory_order_release); }
        } releaseGuard{releaseFlush};
        appPtr = &app;
        REQUIRE(app.Run() == 0);
        REQUIRE_FALSE(flushTimedOut.load(std::memory_order_acquire));
        REQUIRE(uiMessagesProcessedWhileBlocked == 5);
        REQUIRE(reconfFinished.load(std::memory_order_acquire));
        REQUIRE_FALSE(app.AppLogger()->IsEnabled());
        const auto diskLines = ReadLines(tmp.Path() / L"Logs" / L"SampleTool.log");
        bool sawTurnedOff = false;
        for (const auto& l : diskLines) {
            if (l.find("Logging turned off.") != std::string::npos) {
                sawTurnedOff = true;
            }
        }
        REQUIRE(sawTurnedOff);
    }
}
