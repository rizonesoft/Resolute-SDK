#pragma once

#include <resolute/framework/settings.h>
#include <resolute/framework/tool_descriptor.h>

#include <windows.h>

#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rui::fw {

// Five explicit log levels matching docs/framework/log-surface.md (D01 T03 s4).
// Levels are always passed explicitly by callers and never guessed from message text.
enum class LogLevel {
    Information,
    Success,
    Warning,
    Error,
    Finished,
};

using LogPrefixLookup = std::function<std::wstring(LogLevel)>;

[[nodiscard]] std::wstring DefaultLogLevelPrefix(LogLevel level);
[[nodiscard]] std::wstring FormatLogLine(
    const SYSTEMTIME& localTime,
    LogLevel level,
    std::wstring_view message,
    const LogPrefixLookup& prefixLookup = {});

// Shared log directory resolver based on D05 T01 s2's selected mode.
// Consumed by Logger (s3), crash reports (s7), restore records, and suite log viewers.
struct LogDirectoryResolution {
    bool ok = false;
    SettingsMode mode = SettingsMode::Portable;
    std::filesystem::path logDir;
    std::filesystem::path activeLogPath;
    std::wstring error;
};

[[nodiscard]] LogDirectoryResolution ResolveLogDirectory(
    const ToolDescriptor& desc, const SettingsResolution& settingsResolution);
[[nodiscard]] std::filesystem::path ResolveLogDirectory(const SettingsResolution& settingsResolution);

struct LogEntry {
    LogLevel level = LogLevel::Information;
    std::wstring timestamp;
    std::wstring line;
};

enum class LogEventKind {
    LineCommitted,
    Rotated,
    Cleared,
    RecordingStopped,
    RecordingRecovered,
};

struct LogEvent {
    LogEventKind kind = LogEventKind::LineCommitted;
    LogEntry entry;
    std::filesystem::path path;
    DWORD winError = 0;
    std::wstring detail;
};

using LogSubscriber = std::function<void(const LogEvent&)>;

enum class ClearLogStatus {
    Cleared,
    NothingToClear,
    PartiallyCleared,
};

struct ClearLogResult {
    ClearLogStatus status = ClearLogStatus::NothingToClear;
    uint64_t bytesFreed = 0;
    size_t deletedCount = 0;
    size_t failedCount = 0;
    std::wstring firstFailedFile;
    DWORD winError = 0;
    std::wstring errorReason;
    bool reopenedAfterClear = false;
};

struct LogIoHooks {
    std::function<HANDLE(const std::filesystem::path& path, DWORD& winErr)> openForAppend;
    std::function<bool(HANDLE handle, const std::string& bytes, DWORD& winErr)> writeBytes;
    std::function<bool(HANDLE handle, DWORD& winErr)> flushHandle;
    std::function<void(HANDLE handle)> closeHandle;
    std::function<bool(const std::filesystem::path& path, DWORD& winErr)> deleteFile;
    std::function<bool(const std::filesystem::path& dir, std::vector<std::filesystem::path>& outFiles, DWORD& winErr)>
        listDir;
    std::function<SYSTEMTIME()> nowLocalTime;
    // Optional caller/harness-supplied session ID (e.g. C05 live conformance challenge nonce).
    std::wstring sessionIdOverride;
    std::function<bool(HANDLE handle, uint64_t& outSize, DWORD& winErr)> queryFileSize;
    std::function<bool(HANDLE handle, DWORD& winErr)> flushSidecar;
};

class Logger {
public:
    static constexpr uint64_t kDefaultMaxStorageBytes = 5242880ULL;  // 5 MiB (AutoIt default)

    Logger(
        ToolDescriptor descriptor,
        SettingsResolution settingsResolution,
        LogIoHooks ioHooks = {},
        LogPrefixLookup prefixLookup = {});
    ~Logger();

    Logger(const Logger&) = delete;
    Logger& operator=(const Logger&) = delete;
    Logger(Logger&&) = delete;
    Logger& operator=(Logger&&) = delete;

    // Reads LoggingEnabled (default 1) and LoggingStorageSize (default 5,242,880) from s2
    // and applies them live: disabling writes one final notice then silences; enabling opens;
    // lowering maxBytes below current size triggers immediate rotation.
    void ApplySettings(const Settings& settings);
    void Reconfigure(bool enabled, uint64_t maxStorageBytes);

    // Opens the active log file (creating the log directory if needed) when logging is enabled.
    [[nodiscard]] bool Open();
    void Close();

    // Writes one or more explicit-level lines, calling FlushFileBuffers before returning true.
    // Returns false without adding to the committed feed if writing or flushing fails.
    [[nodiscard]] bool Write(LogLevel level, std::wstring_view message);

    // Single shared action audit entry point (C05): produces exactly one durable log line
    // naming action and target, flushed to OS storage before returning.
    [[nodiscard]] bool LogAction(
        std::wstring_view action,
        std::wstring_view target,
        LogLevel level = LogLevel::Information,
        std::wstring_view detail = {});

    // Flushes the active OS file handle if open.
    [[nodiscard]] bool Flush();

    // Shared Clear log operation (Preferences General page & log surface):
    // closes handle, deletes only this tool's own log files (never unrelated files or folder),
    // reports Cleared / NothingToClear / PartiallyCleared, and reopens with a first clear line
    // when logging is enabled.
    [[nodiscard]] ClearLogResult ClearLog();

    // Queues startup audit records (such as SESSION_START and settings migration lines),
    // writing immediately if possible and retaining any uncommitted tail for replay on TryAgain()
    // or the next Write() so startup audit lines are neither lost nor duplicated.
    bool QueueStartupEntries(std::vector<std::wstring> entries);

    // Operation-scoped error tracking and closing record helper. Each BeginOperation() returns an
    // independent operation ID so overlapping operations never reset each other's error counts,
    // and FinishOperation() retains the count on write failure so retries close at the true level.
    [[nodiscard]] uint64_t BeginOperation();
    bool WriteForOperation(uint64_t operationId, LogLevel level, std::wstring_view message);
    bool FinishOperation(uint64_t operationId, std::wstring_view summary);
    [[nodiscard]] size_t OperationErrorCount(uint64_t operationId) const;

    // Attempts to recover from a write-failed state (log surface "Try again").
    [[nodiscard]] bool TryAgain();

    // Subscription management for the per-tool log surface (D05 T02 s1).
    size_t Subscribe(LogSubscriber subscriber);
    void Unsubscribe(size_t token);
    void SetPrefixLookup(LogPrefixLookup lookup);

    [[nodiscard]] const LogDirectoryResolution& Resolution() const noexcept { return m_resolution; }
    [[nodiscard]] const std::filesystem::path& ActiveLogPath() const noexcept { return m_resolution.activeLogPath; }
    [[nodiscard]] const std::filesystem::path& LogDirectory() const noexcept { return m_resolution.logDir; }
    [[nodiscard]] const std::wstring& SessionId() const noexcept { return m_sessionId; }
    [[nodiscard]] std::wstring SessionStartMessage() const;
    [[nodiscard]] bool IsEnabled() const;
    [[nodiscard]] uint64_t MaxStorageBytes() const;
    [[nodiscard]] bool IsWriteFailed() const;
    [[nodiscard]] DWORD LastWriteError() const;
    [[nodiscard]] std::wstring LastWriteErrorReason() const;
    [[nodiscard]] uint64_t CurrentFileSizeBytes() const;
    [[nodiscard]] size_t ErrorCount() const;
    void ResetErrorCount();
    [[nodiscard]] std::vector<LogEntry> Entries() const;

private:
    bool EnsureOpenLocked();
    void CloseLocked();
    bool RotateIfNeededLocked(size_t incomingBytes, std::vector<LogEvent>& outEvents, uint64_t* outPreWriteSize = nullptr);
    bool ForceRotateLocked(std::vector<LogEvent>& outEvents);
    bool WriteSingleLineLocked(
        LogLevel level,
        std::wstring_view message,
        bool countErrorLevel,
        std::vector<LogEvent>& outEvents,
        bool requireSessionHeader = false,
        uint64_t operationId = 0);
    bool IsOwnedLogFileName(std::wstring_view filename) const;
    void QueueEventsLocked(std::vector<LogEvent>&& events);
    void DrainNotifications();
    struct FileLockGuard;
    bool AcquireFileLockLocked(DWORD* outErr = nullptr);
    void ReleaseFileLockLocked();
    bool ReadPendingTruncateMarkerLocked(std::optional<uint64_t>& outOffset, DWORD* outErr = nullptr);
    bool WritePendingTruncateMarkerLocked(uint64_t offset, DWORD* outErr = nullptr);
    bool ClearPendingTruncateMarkerLocked(DWORD* outErr = nullptr);
    bool RollbackUnflushedWriteLocked(
        uint64_t preWriteSize, std::string_view expectedPayload, DWORD* outErr = nullptr);
    bool VerifyAndRepairTailLocked(DWORD* outErr = nullptr);
    void ReconcileEntriesFromDiskLocked(uint64_t maxBytes = UINT64_MAX);
    bool FlushPendingStartupEntriesLocked(std::vector<LogEvent>& outEvents);
    void RecordWriteFailureLocked(DWORD winErr, std::vector<LogEvent>& outEvents);
    void RecordRecoveryLocked(std::vector<LogEvent>& outEvents);
    SYSTEMTIME NowLocalTimeLocked() const;
    std::optional<uint64_t> QueryActiveFileSizeLocked(DWORD* outErr = nullptr) const;

    ToolDescriptor m_descriptor;
    LogDirectoryResolution m_resolution;
    LogIoHooks m_ioHooks;
    LogPrefixLookup m_prefixLookup;
    std::wstring m_sessionId;

    mutable std::mutex m_mutex;
    HANDLE m_handle = INVALID_HANDLE_VALUE;
    HANDLE m_fileLockHandle = INVALID_HANDLE_VALUE;
    size_t m_fileLockDepth = 0;
    bool m_initialized = false;
    bool m_enabled = true;
    bool m_sessionHeaderCommitted = false;
    bool m_sessionDiskStartCaptured = false;
    bool m_needsTailRepair = false;
    uint64_t m_sessionDiskStartOffset = 0;
    uint64_t m_maxStorageBytes = kDefaultMaxStorageBytes;
    bool m_writeFailed = false;
    DWORD m_lastWriteError = ERROR_SUCCESS;
    std::wstring m_lastWriteErrorReason;
    size_t m_errorCount = 0;
    uint64_t m_nextOperationId = 1;
    std::vector<std::pair<uint64_t, size_t>> m_operationErrors;
    std::deque<std::wstring> m_pendingStartupEntries;
    std::vector<LogEntry> m_entries;
    std::deque<LogEvent> m_pendingEvents;
    bool m_dispatching = false;
    size_t m_nextSubscriberToken = 1;
    std::vector<std::pair<size_t, LogSubscriber>> m_subscribers;
};

}  // namespace rui::fw
