#include <catch2/catch_test_macros.hpp>

#include <resolute/framework/app.h>
#include <resolute/framework/settings.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

struct ScopedTempDir {
    std::filesystem::path path;

    explicit ScopedTempDir(const std::wstring& tag) {
        const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() /
               (L"resolute_fw_settings_" + tag + L"_" + std::to_wstring(GetCurrentProcessId()) + L"_" +
                std::to_wstring(ticks));
        std::filesystem::create_directories(path);
    }

    ~ScopedTempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

struct ScopedPriorityRestore {
    DWORD original = NORMAL_PRIORITY_CLASS;

    ScopedPriorityRestore() : original(GetPriorityClass(GetCurrentProcess())) {}
    ~ScopedPriorityRestore() {
        if (original != 0) {
            SetPriorityClass(GetCurrentProcess(), original);
        }
    }
};

rui::fw::ToolDescriptor MakeSampleDescriptor() {
    return rui::fw::ToolDescriptor{
        .displayName = L"Sample Tool",
        .shortName = L"SampleTool",
        .version = L"2.1.0",
        .productUrl = L"https://rizonesoft.com/downloads/sample-tool/",
        .updateShortName = L"sampletool",
        .iconId = L"wrench",
        .purpose = L"Settings contract test fixture",
    };
}

std::filesystem::path FixtureDir() {
    return std::filesystem::path(RESOLUTE_SOURCE_ROOT) / L"tests" / L"fixtures" / L"framework";
}

std::string ReadAllBytes(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

void WriteAllBytes(const std::filesystem::path& p, std::string_view data) {
    std::filesystem::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
}

}  // namespace

TEST_CASE("ResolveSettings enforces all four mode-detection rules and exact paths", "[framework][settings]") {
    ScopedTempDir tmp(L"modes");
    const auto exeDir = tmp.path / L"exe";
    const auto localAppData = tmp.path / L"localappdata";
    std::filesystem::create_directories(exeDir);
    std::filesystem::create_directories(localAppData);

    const auto desc = MakeSampleDescriptor();
    const auto expectedInstalled = localAppData / L"Rizonesoft" / L"SampleTool" / L"SampleTool.ini";
    const auto expectedPortable = exeDir / L"SampleTool.ini";

    // Rule 4: no adjacent INI and no Inno install marker -> Portable, created on first write.
    {
        rui::fw::SettingsEnvironment env{
            .executableDir = exeDir,
            .localAppDataDir = localAppData,
            .hasInnoInstallMarker = [](const auto&, const auto&) { return false; },
        };
        const auto res = rui::fw::ResolveSettings(desc, env);
        REQUIRE(res.ok);
        REQUIRE(res.mode == rui::fw::SettingsMode::Portable);
        REQUIRE(res.rule == rui::fw::SettingsModeRule::DefaultPortable);
        REQUIRE(res.settingsPath == expectedPortable);
        REQUIRE(res.startupLogLine.find(L"mode=portable") != std::wstring::npos);
        REQUIRE(res.startupLogLine.find(expectedPortable.wstring()) != std::wstring::npos);
        REQUIRE(res.startupLogLine.find(L"default-portable") != std::wstring::npos);

        // First write lands at the exact portable path.
        rui::fw::Settings store(desc, env);
        REQUIRE(store.Load());
        REQUIRE_FALSE(std::filesystem::exists(expectedPortable));
        store.SetString(store.DefaultSection(), L"Theme", L"Dark");
        REQUIRE(store.Save().Ok());
        REQUIRE(std::filesystem::exists(expectedPortable));
        std::filesystem::remove(expectedPortable);
    }

    // Rule 3: no adjacent INI, Inno install marker present -> Installed under %LOCALAPPDATA%\Rizonesoft\<Tool>\.
    {
        WriteAllBytes(exeDir / L".installed", "1\r\n");
        rui::fw::SettingsEnvironment env{
            .executableDir = exeDir,
            .localAppDataDir = localAppData,
            .hasInnoInstallMarker = {},
        };
        const auto res = rui::fw::ResolveSettings(desc, env);
        REQUIRE(res.ok);
        REQUIRE(res.mode == rui::fw::SettingsMode::Installed);
        REQUIRE(res.rule == rui::fw::SettingsModeRule::InnoInstallMarker);
        REQUIRE(res.settingsPath == expectedInstalled);
        REQUIRE(res.startupLogLine.find(L"mode=installed") != std::wstring::npos);
        REQUIRE(res.startupLogLine.find(L"inno-install-marker") != std::wstring::npos);

        rui::fw::Settings store(desc, env);
        REQUIRE(store.Load());
        store.SetString(store.DefaultSection(), L"Theme", L"Light");
        REQUIRE(store.Save().Ok());
        REQUIRE(std::filesystem::exists(expectedInstalled));
        std::filesystem::remove(exeDir / L".installed");
    }

    // Rule 2a & 2b: adjacent INI with Portable absent or Portable=1 -> Portable (beats Inno marker).
    for (const char* body : {"[SampleTool]\r\nTheme=Dark\r\n", "[SampleTool]\r\nPortable=1\r\nTheme=Dark\r\n"}) {
        WriteAllBytes(expectedPortable, body);
        rui::fw::SettingsEnvironment env{
            .executableDir = exeDir,
            .localAppDataDir = localAppData,
            .hasInnoInstallMarker = [](const auto&, const auto&) { return true; },
        };
        const auto res = rui::fw::ResolveSettings(desc, env);
        REQUIRE(res.ok);
        REQUIRE(res.mode == rui::fw::SettingsMode::Portable);
        REQUIRE(res.rule == rui::fw::SettingsModeRule::AdjacentIniPortableEnabled);
        REQUIRE(res.settingsPath == expectedPortable);
    }

    // Rule 1: adjacent INI with Portable=0 -> Installed, and other keys in the adjacent INI are ignored.
    {
        WriteAllBytes(expectedPortable, "[SampleTool]\r\nPortable=0\r\nTheme=ShouldBeIgnored\r\nLocalOnly=999\r\n");
        WriteAllBytes(expectedInstalled, "[SampleTool]\r\nTheme=InstalledTheme\r\n");
        rui::fw::SettingsEnvironment env{
            .executableDir = exeDir,
            .localAppDataDir = localAppData,
            .hasInnoInstallMarker = [](const auto&, const auto&) { return false; },
        };
        const auto res = rui::fw::ResolveSettings(desc, env);
        REQUIRE(res.ok);
        REQUIRE(res.mode == rui::fw::SettingsMode::Installed);
        REQUIRE(res.rule == rui::fw::SettingsModeRule::AdjacentIniPortableZero);
        REQUIRE(res.settingsPath == expectedInstalled);

        rui::fw::Settings store(desc, env);
        REQUIRE(store.Load());
        REQUIRE(store.GetString(L"SampleTool", L"Theme", L"System") == L"InstalledTheme");
        REQUIRE_FALSE(store.HasKey(L"SampleTool", L"LocalOnly"));
    }
}

TEST_CASE("Settings reads committed AutoIt-format INI fixture identically and preserves unedited keys", "[framework][settings]") {
    ScopedTempDir tmp(L"autoit_fixture");
    const auto exeDir = tmp.path / L"exe";
    std::filesystem::create_directories(exeDir);
    const auto iniTarget = exeDir / L"SampleTool.ini";
    std::filesystem::copy_file(FixtureDir() / L"autoit_sample.ini", iniTarget);

    const auto desc = MakeSampleDescriptor();
    rui::fw::SettingsEnvironment env{
        .executableDir = exeDir,
        .localAppDataDir = tmp.path / L"localappdata",
        .hasInnoInstallMarker = [](const auto&, const auto&) { return false; },
    };

    rui::fw::Settings store(desc, env);
    REQUIRE(store.Load());
    REQUIRE(store.Mode() == rui::fw::SettingsMode::Portable);
    REQUIRE(store.GetBool(L"SampleTool", L"Portable", false) == true);
    REQUIRE(store.GetBool(L"SampleTool", L"LoggingEnabled", false) == true);
    REQUIRE(store.GetInt64(L"SampleTool", L"LoggingStorageSize", 0) == 5242880);
    REQUIRE(store.GetInt(L"SampleTool", L"ProcessPriority", 2) == 3);
    REQUIRE(store.GetBool(L"SampleTool", L"SaveRealtime", true) == false);
    REQUIRE(store.GetBool(L"SampleTool", L"ReduceMemory", false) == true);
    REQUIRE(store.GetInt(L"SampleTool", L"ReduceEveryMill", 300) == 450);
    REQUIRE(store.GetInt(L"SampleTool", L"MinSysMemoryPerc", 80) == 75);
    REQUIRE(store.GetInt(L"SampleTool", L"CheckForUpdates", 0) == 4);
    REQUIRE(store.GetString(L"SampleTool", L"Language", L"") == L"en");
    // Case-insensitive lookup and defaults.
    REQUIRE(store.GetString(L"toolextra", L"customvalue", L"") == L"hello-world");
    REQUIRE(store.GetInt(L"SampleTool", L"MissingKey", 77) == 77);

    // Edit one key, save, reload in a fresh instance, and verify unedited keys/comments survive.
    store.SetString(L"SampleTool", L"Theme", L"Dark");
    REQUIRE(store.IsDirty());
    REQUIRE(store.Save().Ok());
    REQUIRE_FALSE(store.IsDirty());

    const std::string savedBytes = ReadAllBytes(iniTarget);
    REQUIRE(savedBytes.find("; Rizonesoft AutoIt-format settings fixture") != std::string::npos);

    rui::fw::Settings reloaded(desc, env);
    REQUIRE(reloaded.Load());
    REQUIRE(reloaded.GetString(L"SampleTool", L"Theme") == L"Dark");
    REQUIRE(reloaded.GetInt(L"ToolExtra", L"KeepUntouched", 0) == 42);
    REQUIRE(reloaded.GetInt64(L"SampleTool", L"LoggingStorageSize", 0) == 5242880);
}

TEST_CASE("Atomic save preserves previous INI on write/replace failure and handles unconfirmed read-back with retry", "[framework][settings]") {
    ScopedTempDir tmp(L"atomic");
    const auto exeDir = tmp.path / L"exe";
    std::filesystem::create_directories(exeDir);
    const auto iniTarget = exeDir / L"SampleTool.ini";
    const std::string originalContent = "[SampleTool]\r\nPortable=1\r\nTheme=Light\r\n";
    WriteAllBytes(iniTarget, originalContent);

    const auto desc = MakeSampleDescriptor();
    rui::fw::SettingsEnvironment env{
        .executableDir = exeDir,
        .localAppDataDir = tmp.path / L"localappdata",
        .hasInnoInstallMarker = [](const auto&, const auto&) { return false; },
    };

    // 1. Failed temp-file write leaves original INI byte-for-byte intact.
    {
        rui::fw::SettingsIoHooks io{};
        io.writeTempFile = [](const std::filesystem::path&, const std::string&, DWORD& err) {
            err = ERROR_DISK_FULL;
            return false;
        };
        rui::fw::Settings store(desc, env, io);
        REQUIRE(store.Load());
        store.SetString(L"SampleTool", L"Theme", L"Dark");
        const auto res = store.Save();
        REQUIRE(res.status == rui::fw::PersistStatus::WriteRefused);
        REQUIRE(res.winError == ERROR_DISK_FULL);
        REQUIRE(res.detail.find(exeDir.wstring()) != std::wstring::npos);
        REQUIRE(ReadAllBytes(iniTarget) == originalContent);
    }

    // 2. Failed MoveFileExW replacement leaves original INI byte-for-byte intact.
    {
        rui::fw::SettingsIoHooks io{};
        io.replaceFile = [](const std::filesystem::path& tmpPath, const std::filesystem::path&, DWORD& err) {
            DeleteFileW(tmpPath.c_str());
            err = ERROR_SHARING_VIOLATION;
            return false;
        };
        rui::fw::Settings store(desc, env, io);
        REQUIRE(store.Load());
        store.SetString(L"SampleTool", L"Theme", L"Dark");
        const auto res = store.Save();
        REQUIRE(res.status == rui::fw::PersistStatus::WriteRefused);
        REQUIRE(res.winError == ERROR_SHARING_VIOLATION);
        REQUIRE(ReadAllBytes(iniTarget) == originalContent);
    }

    // 3. Forced read-back I/O failure AFTER successful replacement -> unconfirmed, retry confirms.
    {
        bool failReadBack = true;
        rui::fw::SettingsIoHooks io{};
        io.readFile = [&](const std::filesystem::path& p, std::string& out, DWORD& err) {
            if (failReadBack && p == iniTarget && ReadAllBytes(p).find("Dark") != std::string::npos) {
                err = ERROR_ACCESS_DENIED;
                return false;
            }
            out = ReadAllBytes(p);
            err = ERROR_SUCCESS;
            return true;
        };
        rui::fw::Settings store(desc, env, io);
        REQUIRE(store.Load());
        store.SetString(L"SampleTool", L"Theme", L"Dark");
        const auto res1 = store.Save();
        REQUIRE(res1.status == rui::fw::PersistStatus::ReadBackFailed);
        REQUIRE(res1.detail.find(iniTarget.wstring()) != std::wstring::npos);
        REQUIRE(store.HasUnconfirmedSave());
        REQUIRE(store.IsDirty());

        // Retry after read-back recovers writes and confirms cleanly.
        failReadBack = false;
        const auto res2 = store.Save();
        REQUIRE(res2.Ok());
        REQUIRE_FALSE(store.HasUnconfirmedSave());
        REQUIRE_FALSE(store.IsDirty());
    }

    // 4. Forced read-back content mismatch AFTER successful replacement -> unconfirmed, retry confirms.
    {
        WriteAllBytes(iniTarget, originalContent);
        bool corruptReadBack = true;
        rui::fw::SettingsIoHooks io{};
        io.readFile = [&](const std::filesystem::path& p, std::string& out, DWORD& err) {
            out = ReadAllBytes(p);
            if (corruptReadBack && out.find("Compact") != std::string::npos) {
                out = "[SampleTool]\r\nPortable=1\r\nTheme=Light\r\nDensity=WrongValue\r\n";
            }
            err = ERROR_SUCCESS;
            return true;
        };
        rui::fw::Settings store(desc, env, io);
        REQUIRE(store.Load());
        store.SetString(L"SampleTool", L"Density", L"Compact");
        const auto res1 = store.Save();
        REQUIRE(res1.status == rui::fw::PersistStatus::ReadBackFailed);
        REQUIRE(res1.detail.find(L"mismatch") != std::wstring::npos);
        REQUIRE(store.HasUnconfirmedSave());

        corruptReadBack = false;
        const auto res2 = store.Save();
        REQUIRE(res2.Ok());
        REQUIRE_FALSE(store.HasUnconfirmedSave());
    }
}

TEST_CASE("Portable mode fails loud at startup when directory is unwritable", "[framework][settings]") {
    ScopedTempDir tmp(L"ro_portable");
    const auto exeDir = tmp.path / L"readonly_exe";
    std::filesystem::create_directories(exeDir);

    const auto desc = MakeSampleDescriptor();
    rui::fw::SettingsEnvironment env{
        .executableDir = exeDir,
        .localAppDataDir = tmp.path / L"localappdata",
        .hasInnoInstallMarker = [](const auto&, const auto&) { return false; },
    };
    rui::fw::SettingsIoHooks io{};
    io.probeDirectoryWritable = [](const std::filesystem::path&, DWORD& err) {
        err = ERROR_ACCESS_DENIED;
        return false;
    };

    std::wstring errMsg;
    rui::fw::Settings store(desc, env, io);
    REQUIRE_FALSE(store.Load(&errMsg));
    REQUIRE(errMsg.find(exeDir.wstring()) != std::wstring::npos);
    REQUIRE_FALSE(std::filesystem::exists(tmp.path / L"localappdata" / L"Rizonesoft" / L"SampleTool" / L"SampleTool.ini"));
}

TEST_CASE("Legacy .lng fixture migrates safely once, preserves source on failure, and preserves newer INI edits", "[framework][settings]") {
    ScopedTempDir tmp(L"migrate");
    const auto exeDir = tmp.path / L"exe";
    std::filesystem::create_directories(exeDir);
    const auto lngPath = exeDir / L"SampleTool.lng";
    const auto iniPath = exeDir / L"SampleTool.ini";
    std::filesystem::copy_file(FixtureDir() / L"legacy_settings.lng", lngPath);
    const std::string originalLngBytes = ReadAllBytes(lngPath);

    const auto desc = MakeSampleDescriptor();
    rui::fw::SettingsEnvironment env{
        .executableDir = exeDir,
        .localAppDataDir = tmp.path / L"localappdata",
        .hasInnoInstallMarker = [](const auto&, const auto&) { return false; },
    };

    // 1. Failed migration preserves source .lng untouched and does not leave a partial INI.
    {
        rui::fw::SettingsIoHooks failIo{};
        failIo.writeTempFile = [](const std::filesystem::path&, const std::string&, DWORD& err) {
            err = ERROR_DISK_FULL;
            return false;
        };
        std::wstring err;
        rui::fw::Settings store(desc, env, failIo);
        REQUIRE_FALSE(store.Load(&err));
        REQUIRE(store.Migration().attempted);
        REQUIRE(store.Migration().failed);
        REQUIRE(ReadAllBytes(lngPath) == originalLngBytes);
        REQUIRE_FALSE(std::filesystem::exists(iniPath));
    }

    // 2. Successful first-start migration writes SampleTool.ini, keeps source .lng, emits one log line.
    {
        rui::fw::Settings store(desc, env);
        REQUIRE(store.Load());
        REQUIRE(store.Migration().migrated);
        REQUIRE(store.Migration().logLine.find(lngPath.wstring()) != std::wstring::npos);
        REQUIRE(store.Migration().logLine.find(iniPath.wstring()) != std::wstring::npos);
        REQUIRE(std::filesystem::exists(iniPath));
        REQUIRE(ReadAllBytes(lngPath) == originalLngBytes);
        REQUIRE(store.GetInt64(L"SampleTool", L"LoggingStorageSize", 0) == 10485760);
        REQUIRE(store.GetInt(L"SampleTool", L"ProcessPriority", 2) == 4);
        REQUIRE(store.GetString(L"SampleTool", L"CustomLegacyFlag") == L"migrated-ok");

        // User edits INI after migration.
        store.SetString(L"SampleTool", L"Language", L"fr");
        REQUIRE(store.Save().Ok());
    }

    // 3. Second start preserves newer INI edits and emits NO second migration entry.
    {
        rui::fw::Settings store(desc, env);
        REQUIRE(store.Load());
        REQUIRE_FALSE(store.Migration().attempted);
        REQUIRE_FALSE(store.Migration().migrated);
        REQUIRE(store.Migration().logLine.empty());
        REQUIRE(store.GetString(L"SampleTool", L"Language") == L"fr");
    }
}

TEST_CASE("Process priority enforces Normal default, SaveRealtime ceiling, refusal read-back, and real Win32 class", "[framework][settings]") {
    // 1. Six-class mapping.
    REQUIRE(rui::fw::PriorityToWin32Class(rui::fw::ProcessPriority::Low) == IDLE_PRIORITY_CLASS);
    REQUIRE(rui::fw::PriorityToWin32Class(rui::fw::ProcessPriority::BelowNormal) == BELOW_NORMAL_PRIORITY_CLASS);
    REQUIRE(rui::fw::PriorityToWin32Class(rui::fw::ProcessPriority::Normal) == NORMAL_PRIORITY_CLASS);
    REQUIRE(rui::fw::PriorityToWin32Class(rui::fw::ProcessPriority::AboveNormal) == ABOVE_NORMAL_PRIORITY_CLASS);
    REQUIRE(rui::fw::PriorityToWin32Class(rui::fw::ProcessPriority::High) == HIGH_PRIORITY_CLASS);
    REQUIRE(rui::fw::PriorityToWin32Class(rui::fw::ProcessPriority::Realtime) == REALTIME_PRIORITY_CLASS);

    // 2. ProcessPriority=5 with SaveRealtime=0 MUST cap at High and never request REALTIME_PRIORITY_CLASS.
    {
        DWORD seenClass = 0;
        rui::fw::PriorityHooks hooks{
            .setPriorityClass = [&](DWORD cls, DWORD& err) {
                seenClass = cls;
                err = ERROR_SUCCESS;
                return true;
            },
            .getPriorityClass = [&]() { return seenClass; },
        };
        const auto state = rui::fw::ApplyProcessPriority(rui::fw::ProcessPriority::Realtime, false, hooks);
        REQUIRE(seenClass == HIGH_PRIORITY_CLASS);
        REQUIRE(state.stored == rui::fw::ProcessPriority::Realtime);
        REQUIRE(state.saveRealtime == false);
        REQUIRE(state.requested == rui::fw::ProcessPriority::High);
        REQUIRE(state.effective == rui::fw::ProcessPriority::High);
        REQUIRE(state.status == rui::fw::PriorityApplyStatus::CappedToHighNoOptIn);
    }

    // 3. ProcessPriority=5 with SaveRealtime=1 when Windows silently downgrades to High:
    // retains stored/requested Realtime and exposes effective High to Preferences.
    {
        DWORD seenClass = 0;
        rui::fw::PriorityHooks hooks{
            .setPriorityClass = [&](DWORD cls, DWORD& err) {
                seenClass = cls;
                err = ERROR_SUCCESS;
                return true;
            },
            .getPriorityClass = []() -> DWORD { return HIGH_PRIORITY_CLASS; },
        };
        const auto state = rui::fw::ApplyProcessPriority(rui::fw::ProcessPriority::Realtime, true, hooks);
        REQUIRE(seenClass == REALTIME_PRIORITY_CLASS);
        REQUIRE(state.stored == rui::fw::ProcessPriority::Realtime);
        REQUIRE(state.requested == rui::fw::ProcessPriority::Realtime);
        REQUIRE(state.effective == rui::fw::ProcessPriority::High);
        REQUIRE(state.status == rui::fw::PriorityApplyStatus::RefusedDowngraded);
    }

    // 4. Real Win32 SetPriorityClass + GetPriorityClass round-trip (with RAII restore).
    {
        ScopedPriorityRestore guard;
        const auto state = rui::fw::ApplyProcessPriority(rui::fw::ProcessPriority::BelowNormal, false);
        REQUIRE(state.status == rui::fw::PriorityApplyStatus::Applied);
        REQUIRE(state.effective == rui::fw::ProcessPriority::BelowNormal);
        REQUIRE(GetPriorityClass(GetCurrentProcess()) == BELOW_NORMAL_PRIORITY_CLASS);
    }
}

TEST_CASE("Application default lifecycle loads/saves settings, hands off startup logs, and drives memory-trim timer", "[framework][settings]") {
    ScopedTempDir tmp(L"app_lifecycle");
    const auto exeDir = tmp.path / L"exe";
    std::filesystem::create_directories(exeDir);
    std::filesystem::copy_file(FixtureDir() / L"legacy_settings.lng", exeDir / L"SampleTool.lng");

    const auto desc = MakeSampleDescriptor();
    const wchar_t* kClassName = L"ResoluteSettingsTimerTestWnd";
    WNDCLASSW wc{};
    wc.lpfnWndProc = [](HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) -> LRESULT {
        auto* app = reinterpret_cast<rui::fw::Application*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        bool handled = false;
        const LRESULT res = rui::fw::Application::HandleSessionMessage(app, msg, wp, lp, handled);
        if (handled) return res;
        return DefWindowProcW(hwnd, msg, wp, lp);
    };
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kClassName;
    RegisterClassW(&wc);

    // 1. First run: migrates .lng, delivers mode/path/rule + migration logs AFTER InitLogging,
    // drives memory-trim timer above threshold (not at/below), stops after disable/shutdown, and persists edit.
    {
        std::vector<std::wstring> startupLogs;
        bool initLoggingDone = false;
        bool logsDeliveredAfterInitLogging = true;
        uint32_t simulatedLoad = 80;  // at threshold -> must NOT trim
        int trimCount = 0;

        rui::fw::AppHooks hooks{};
        hooks.settingsEnv = {
            .executableDir = exeDir,
            .localAppDataDir = tmp.path / L"localappdata",
            .hasInnoInstallMarker = [](const auto&, const auto&) { return false; },
        };
        hooks.priorityHooks = {
            .setPriorityClass = [](DWORD, DWORD& err) {
                err = ERROR_SUCCESS;
                return true;
            },
            .getPriorityClass = []() -> DWORD { return HIGH_PRIORITY_CLASS; },
        };
        hooks.memoryTrimHooks = {
            .queryMemoryLoad = [&](uint32_t& out) {
                out = simulatedLoad;
                return true;
            },
            .trimWorkingSet = [&]() {
                ++trimCount;
                return true;
            },
        };
        hooks.initLogging = [&](const auto&, const auto&) {
            initLoggingDone = true;
            return true;
        };
        hooks.onStartupLog = [&](const std::wstring& line) {
            if (!initLoggingDone) logsDeliveredAfterInitLogging = false;
            startupLogs.push_back(line);
        };

        rui::fw::Application* appPtr = nullptr;
        HWND createdHwnd = nullptr;
        hooks.constructMainWindow = [&](const auto&, const auto&) -> HWND {
            createdHwnd = CreateWindowExW(
                0, kClassName, L"Test", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, nullptr, nullptr, wc.hInstance, nullptr);
            SetWindowLongPtrW(createdHwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(appPtr));
            return createdHwnd;
        };
        hooks.runMessageLoop = [&](HWND hwnd) -> int {
            // Enable memory trim with short interval (legacy fixture had ReduceMemory=0).
            REQUIRE(appPtr->AppSettings() != nullptr);
            REQUIRE(appPtr->CurrentMemoryTrimConfig().reduceEveryMs == 300);
            REQUIRE(appPtr->CurrentMemoryTrimConfig().minSysMemoryPerc == 80);
            appPtr->ApplyMemoryTrimConfig({true, 20, 80});
            REQUIRE(appPtr->IsMemoryTrimTimerActive());

            // At threshold (80%): timer tick must NOT trim.
            SendMessageW(hwnd, WM_TIMER, rui::fw::Application::kMemoryTrimTimerId, 0);
            REQUIRE(trimCount == 0);

            // Above threshold (81%): timer tick trims working set.
            simulatedLoad = 81;
            SendMessageW(hwnd, WM_TIMER, rui::fw::Application::kMemoryTrimTimerId, 0);
            REQUIRE(trimCount == 1);

            // Disable memory trim -> no further callbacks.
            appPtr->ApplyMemoryTrimConfig({false, 20, 80});
            REQUIRE_FALSE(appPtr->IsMemoryTrimTimerActive());
            SendMessageW(hwnd, WM_TIMER, rui::fw::Application::kMemoryTrimTimerId, 0);
            REQUIRE(trimCount == 1);

            // Mutate setting so normal close persists it.
            appPtr->AppSettings()->SetString(L"SampleTool", L"Theme", L"Dark");
            return 0;
        };
        hooks.releaseResources = [&](rui::fw::ShutdownReason) {
            if (createdHwnd && IsWindow(createdHwnd)) {
                DestroyWindow(createdHwnd);
                createdHwnd = nullptr;
            }
        };

        rui::fw::Application app(desc, std::move(hooks));
        appPtr = &app;
        REQUIRE(app.Run() == 0);
        REQUIRE(logsDeliveredAfterInitLogging);
        REQUIRE(startupLogs.size() == 2);
        REQUIRE(startupLogs[0].find(L"mode=portable") != std::wstring::npos);
        REQUIRE(startupLogs[1].find(L"Migrated legacy settings") != std::wstring::npos);
        REQUIRE_FALSE(app.IsMemoryTrimTimerActive());
    }

    // 2. Fresh Application start reads back persisted Theme=Dark and persists forced-close edit.
    {
        std::wstring readBackTheme;
        rui::fw::AppHooks hooks{};
        hooks.settingsEnv = {
            .executableDir = exeDir,
            .localAppDataDir = tmp.path / L"localappdata",
            .hasInnoInstallMarker = [](const auto&, const auto&) { return false; },
        };
        hooks.priorityHooks = {
            .setPriorityClass = [](DWORD, DWORD& err) {
                err = ERROR_SUCCESS;
                return true;
            },
            .getPriorityClass = []() -> DWORD { return HIGH_PRIORITY_CLASS; },
        };
        rui::fw::Application* appPtr = nullptr;
        hooks.constructMainWindow = [&](const auto&, const auto&) -> HWND {
            readBackTheme = appPtr->AppSettings()->GetString(L"SampleTool", L"Theme", L"");
            return reinterpret_cast<HWND>(static_cast<uintptr_t>(0x1001));
        };
        hooks.runMessageLoop = [&](HWND) -> int {
            appPtr->AppSettings()->SetString(L"SampleTool", L"ForcedKey", L"SavedOnForce");
            appPtr->RequestForcedClose();
            return 0;
        };

        rui::fw::Application app(desc, std::move(hooks));
        appPtr = &app;
        REQUIRE(app.Run() == 0);
        REQUIRE(readBackTheme == L"Dark");
    }

    // 3. Verify forced-close edit landed on disk.
    {
        rui::fw::Settings verify(desc, {
            .executableDir = exeDir,
            .localAppDataDir = tmp.path / L"localappdata",
            .hasInnoInstallMarker = [](const auto&, const auto&) { return false; },
        });
        REQUIRE(verify.Load());
        REQUIRE(verify.GetString(L"SampleTool", L"ForcedKey") == L"SavedOnForce");
    }

    // 4. Unwritable portable dir aborts Application::Run() cleanly and reports directory via onStartupError.
    {
        std::wstring startupErr;
        rui::fw::AppHooks hooks{};
        hooks.settingsEnv = {
            .executableDir = exeDir,
            .localAppDataDir = tmp.path / L"localappdata",
            .hasInnoInstallMarker = [](const auto&, const auto&) { return false; },
        };
        hooks.settingsIoHooks.probeDirectoryWritable = [](const std::filesystem::path&, DWORD& err) {
            err = ERROR_ACCESS_DENIED;
            return false;
        };
        hooks.onStartupError = [&](const std::wstring& msg) { startupErr = msg; };
        hooks.constructMainWindow = [](const auto&, const auto&) -> HWND {
            return reinterpret_cast<HWND>(static_cast<uintptr_t>(0x1002));
        };
        rui::fw::Application app(desc, std::move(hooks));
        REQUIRE(app.Run() == 1);
        REQUIRE(startupErr.find(exeDir.wstring()) != std::wstring::npos);
    }

    UnregisterClassW(kClassName, wc.hInstance);
}
