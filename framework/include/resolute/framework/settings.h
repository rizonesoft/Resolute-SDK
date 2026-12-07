#pragma once

#include <resolute/framework/tool_descriptor.h>

#include <windows.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace rui::fw {

enum class PersistStatus {
    Ok,
    WriteRefused,
    ReadBackFailed,
};

struct PersistResult {
    PersistStatus status = PersistStatus::Ok;
    std::wstring detail;

    [[nodiscard]] bool Ok() const noexcept { return status == PersistStatus::Ok; }
};

enum class SettingsMode {
    Installed,
    Portable,
};

enum class SettingsModeRule {
    AdjacentIniPortableZero,
    AdjacentIniPortableEnabled,
    InnoInstallMarker,
    DefaultPortable,
};

struct SettingsEnvironment {
    // Empty paths fall back to Win32 queries (GetModuleFileNameW / FOLDERID_LocalAppData).
    std::filesystem::path executableDir;
    std::filesystem::path localAppDataDir;
    // Empty hook falls back to checking <exeDir>\.installed and the Inno registry key.
    std::function<bool(const ToolDescriptor&, const std::filesystem::path& exeDir)> hasInnoInstallMarker;
};

struct SettingsResolution {
    bool ok = false;
    SettingsMode mode = SettingsMode::Portable;
    SettingsModeRule rule = SettingsModeRule::DefaultPortable;
    std::filesystem::path settingsPath;
    std::filesystem::path dataDir;
    std::wstring error;
    std::wstring startupLogLine;
};

struct SettingsIoHooks {
    std::function<bool(const std::filesystem::path& tmpPath, const std::string& bytes, DWORD& winErr)> writeTempFile;
    std::function<bool(const std::filesystem::path& tmpPath, const std::filesystem::path& targetPath, DWORD& winErr)>
        replaceFile;
    std::function<bool(const std::filesystem::path& targetPath, std::string& outBytes, DWORD& winErr)> readFile;
    std::function<bool(const std::filesystem::path& dir, DWORD& winErr)> probeDirectoryWritable;
};

struct SettingsSaveResult {
    PersistStatus status = PersistStatus::Ok;
    std::filesystem::path path;
    DWORD winError = 0;
    std::wstring detail;

    [[nodiscard]] bool Ok() const noexcept { return status == PersistStatus::Ok; }
    [[nodiscard]] PersistResult ToPersistResult() const { return PersistResult{status, detail}; }
};

struct SettingsMigrationResult {
    bool attempted = false;
    bool migrated = false;
    bool failed = false;
    std::filesystem::path sourcePath;
    std::filesystem::path targetPath;
    std::wstring logLine;
    std::wstring error;
};

enum class ProcessPriority : int {
    Low = 0,
    BelowNormal = 1,
    Normal = 2,
    AboveNormal = 3,
    High = 4,
    Realtime = 5,
};

enum class PriorityApplyStatus {
    Applied,
    CappedToHighNoOptIn,
    RefusedDowngraded,
    RefusedUnchanged,
};

struct PriorityState {
    ProcessPriority stored = ProcessPriority::Normal;
    bool saveRealtime = false;
    ProcessPriority requested = ProcessPriority::Normal;
    ProcessPriority effective = ProcessPriority::Normal;
    PriorityApplyStatus status = PriorityApplyStatus::Applied;
    DWORD winError = 0;
};

struct PriorityHooks {
    std::function<bool(DWORD priorityClass, DWORD& winErr)> setPriorityClass;
    std::function<DWORD()> getPriorityClass;
};

struct MemoryTrimConfig {
    bool reduceMemory = true;
    uint32_t reduceEveryMs = 300;
    uint32_t minSysMemoryPerc = 80;
};

struct MemoryTrimHooks {
    std::function<bool(uint32_t& outMemoryLoadPerc)> queryMemoryLoad;
    std::function<bool()> trimWorkingSet;
};

// Resolves the single authoritative settings file path (<Tool>.ini) and mode for a tool
// using the fixed four-rule precedence order. Tools never construct settings paths themselves.
[[nodiscard]] SettingsResolution ResolveSettings(const ToolDescriptor& desc, const SettingsEnvironment& env = {});

[[nodiscard]] std::wstring FormatWindowsError(DWORD winError);
[[nodiscard]] DWORD PriorityToWin32Class(ProcessPriority priority) noexcept;
[[nodiscard]] ProcessPriority Win32ClassToPriority(DWORD priorityClass) noexcept;

class Settings {
public:
    explicit Settings(ToolDescriptor descriptor, SettingsEnvironment env = {}, SettingsIoHooks ioHooks = {});

    // Resolves mode/path, validates portable directory writability (failing loud with path and
    // Windows reason if unwritable), migrates a legacy <Tool>.lng settings file when <Tool>.ini
    // does not yet exist, and loads persisted values from disk.
    [[nodiscard]] bool Load(std::wstring* outError = nullptr);

    // Atomically writes all settings via temp file + FlushFileBuffers + MoveFileExW replacement,
    // then reads the target file back from disk and verifies every key matches before confirming.
    [[nodiscard]] SettingsSaveResult Save();

    [[nodiscard]] bool HasKey(std::wstring_view section, std::wstring_view key) const;
    [[nodiscard]] std::wstring GetString(
        std::wstring_view section, std::wstring_view key, std::wstring_view defaultValue = {}) const;
    [[nodiscard]] int GetInt(std::wstring_view section, std::wstring_view key, int defaultValue = 0) const;
    [[nodiscard]] int64_t GetInt64(std::wstring_view section, std::wstring_view key, int64_t defaultValue = 0) const;
    [[nodiscard]] bool GetBool(std::wstring_view section, std::wstring_view key, bool defaultValue = false) const;

    void SetString(std::wstring_view section, std::wstring_view key, std::wstring_view value);
    void SetInt(std::wstring_view section, std::wstring_view key, int value);
    void SetInt64(std::wstring_view section, std::wstring_view key, int64_t value);
    void SetBool(std::wstring_view section, std::wstring_view key, bool value);
    void RemoveKey(std::wstring_view section, std::wstring_view key);

    [[nodiscard]] bool IsLoaded() const noexcept { return m_loaded; }
    [[nodiscard]] bool IsDirty() const noexcept { return m_dirty; }
    [[nodiscard]] bool HasUnconfirmedSave() const noexcept { return m_unconfirmedSave; }
    [[nodiscard]] const SettingsResolution& Resolution() const noexcept { return m_resolution; }
    [[nodiscard]] const SettingsMigrationResult& Migration() const noexcept { return m_migration; }
    [[nodiscard]] const std::filesystem::path& FilePath() const noexcept { return m_resolution.settingsPath; }
    [[nodiscard]] SettingsMode Mode() const noexcept { return m_resolution.mode; }
    [[nodiscard]] const ToolDescriptor& Descriptor() const noexcept { return m_descriptor; }

    // Default section name for this tool's settings (matches AutoIt's [<ShortName>]).
    [[nodiscard]] const std::wstring& DefaultSection() const noexcept { return m_descriptor.shortName; }

    void SetIoHooks(SettingsIoHooks hooks) { m_ioHooks = std::move(hooks); }

private:
    struct IniLine {
        enum class Kind { Raw, Section, KeyValue };
        Kind kind = Kind::Raw;
        std::wstring raw;
        std::wstring section;
        std::wstring key;
        std::wstring value;
    };

    static std::vector<IniLine> ParseIniBytes(std::string_view bytes);
    static std::string SerializeIniLines(const std::vector<IniLine>& lines);
    static bool VerifyReadBack(const std::vector<IniLine>& expected, const std::vector<IniLine>& actual);

    ToolDescriptor m_descriptor;
    SettingsEnvironment m_env;
    SettingsIoHooks m_ioHooks;
    SettingsResolution m_resolution;
    SettingsMigrationResult m_migration;
    std::vector<IniLine> m_lines;
    bool m_loaded = false;
    bool m_dirty = false;
    bool m_unconfirmedSave = false;
};

[[nodiscard]] PriorityState ApplyProcessPriority(
    ProcessPriority stored, bool saveRealtime, const PriorityHooks& hooks = {});
[[nodiscard]] PriorityState ApplyStartupPriority(const Settings& settings, const PriorityHooks& hooks = {});

[[nodiscard]] MemoryTrimConfig ReadMemoryTrimConfig(const Settings& settings);
[[nodiscard]] bool EvaluateMemoryTrimOnce(const MemoryTrimConfig& cfg, const MemoryTrimHooks& hooks = {});

}  // namespace rui::fw
