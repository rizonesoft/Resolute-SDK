#include <resolute/framework/logging.h>

#include <objbase.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cwctype>
#include <fstream>
#include <system_error>
#include <utility>

namespace rui::fw {

namespace {

std::string WideToUtf8(std::wstring_view w) {
    if (w.empty()) return {};
    const int needed = WideCharToMultiByte(
        CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

std::wstring FormatTimestamp(const SYSTEMTIME& st) {
    wchar_t buf[32]{};
    std::swprintf(
        buf, std::size(buf), L"%04u-%02u-%02u %02u:%02u:%02u",
        static_cast<unsigned>(st.wYear),
        static_cast<unsigned>(st.wMonth),
        static_cast<unsigned>(st.wDay),
        static_cast<unsigned>(st.wHour),
        static_cast<unsigned>(st.wMinute),
        static_cast<unsigned>(st.wSecond));
    return std::wstring(buf);
}

std::wstring SanitizeSingleLine(std::wstring_view text) {
    std::wstring out;
    out.reserve(text.size());
    for (wchar_t ch : text) {
        if (ch == L'\r' || ch == L'\n') {
            out.push_back(L' ');
        } else {
            out.push_back(ch);
        }
    }
    return out;
}

bool EqualsIgnoreCase(std::wstring_view a, std::wstring_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::towlower(a[i]) != std::towlower(b[i])) return false;
    }
    return true;
}

std::wstring Utf8ToWide(std::string_view s) {
    if (s.empty()) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}

std::wstring EscapeQuotedField(std::wstring_view text) {
    const std::wstring clean = SanitizeSingleLine(text);
    std::wstring out;
    out.reserve(clean.size() + 4);
    for (wchar_t ch : clean) {
        if (ch == L'\\' || ch == L'"') {
            out.push_back(L'\\');
        }
        out.push_back(ch);
    }
    return out;
}

std::wstring GenerateSessionId() {
    GUID guid{};
    if (SUCCEEDED(CoCreateGuid(&guid))) {
        wchar_t buf[40]{};
        std::swprintf(
            buf, std::size(buf),
            L"%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
            static_cast<unsigned long>(guid.Data1),
            static_cast<unsigned>(guid.Data2),
            static_cast<unsigned>(guid.Data3),
            static_cast<unsigned>(guid.Data4[0]),
            static_cast<unsigned>(guid.Data4[1]),
            static_cast<unsigned>(guid.Data4[2]),
            static_cast<unsigned>(guid.Data4[3]),
            static_cast<unsigned>(guid.Data4[4]),
            static_cast<unsigned>(guid.Data4[5]),
            static_cast<unsigned>(guid.Data4[6]),
            static_cast<unsigned>(guid.Data4[7]));
        return std::wstring(buf);
    }
    static std::atomic<uint64_t> seq{1};
    LARGE_INTEGER qpc{};
    QueryPerformanceCounter(&qpc);
    wchar_t buf[64]{};
    std::swprintf(
        buf, std::size(buf), L"%lu-%llx-%llu",
        static_cast<unsigned long>(GetCurrentProcessId()),
        static_cast<unsigned long long>(qpc.QuadPart),
        static_cast<unsigned long long>(seq.fetch_add(1, std::memory_order_relaxed)));
    return std::wstring(buf);
}

HANDLE DefaultOpenForAppend(const std::filesystem::path& path, DWORD& winErr) {
    winErr = ERROR_SUCCESS;
    HANDLE h = CreateFileW(
        path.c_str(), FILE_APPEND_DATA | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        winErr = GetLastError();
    }
    return h;
}

bool DefaultWriteBytes(HANDLE handle, const std::string& bytes, DWORD& winErr) {
    winErr = ERROR_SUCCESS;
    if (handle == INVALID_HANDLE_VALUE || handle == nullptr) {
        winErr = ERROR_INVALID_HANDLE;
        return false;
    }
    size_t writtenTotal = 0;
    while (writtenTotal < bytes.size()) {
        DWORD chunk = 0;
        const DWORD toWrite = static_cast<DWORD>(
            std::min<size_t>(bytes.size() - writtenTotal, static_cast<size_t>(1024 * 1024)));
        if (!WriteFile(handle, bytes.data() + writtenTotal, toWrite, &chunk, nullptr) || chunk == 0) {
            winErr = GetLastError();
            return false;
        }
        writtenTotal += chunk;
    }
    return true;
}

bool DefaultFlushHandle(HANDLE handle, DWORD& winErr) {
    winErr = ERROR_SUCCESS;
    if (handle == INVALID_HANDLE_VALUE || handle == nullptr) {
        winErr = ERROR_INVALID_HANDLE;
        return false;
    }
    if (!FlushFileBuffers(handle)) {
        winErr = GetLastError();
        return false;
    }
    return true;
}

void DefaultCloseHandle(HANDLE handle) {
    if (handle != INVALID_HANDLE_VALUE && handle != nullptr) {
        CloseHandle(handle);
    }
}

bool DefaultDeleteFile(const std::filesystem::path& path, DWORD& winErr) {
    winErr = ERROR_SUCCESS;
    if (!DeleteFileW(path.c_str())) {
        winErr = GetLastError();
        return false;
    }
    return true;
}

}  // namespace

std::wstring DefaultLogLevelPrefix(LogLevel level) {
    switch (level) {
        case LogLevel::Information:
            return L"";
        case LogLevel::Success:
            return L"Success:";
        case LogLevel::Warning:
            return L"Warning:";
        case LogLevel::Error:
            return L"Error:";
        case LogLevel::Finished:
            return L"Finished:";
    }
    return L"";
}

std::wstring FormatLogLine(
    const SYSTEMTIME& localTime,
    LogLevel level,
    std::wstring_view message,
    const LogPrefixLookup& prefixLookup) {
    std::wstring prefix;
    if (level != LogLevel::Information) {
        if (prefixLookup) {
            prefix = prefixLookup(level);
        }
        if (prefix.empty()) {
            prefix = DefaultLogLevelPrefix(level);
        }
    }
    std::wstring line = FormatTimestamp(localTime);
    line.append(L" : ");
    if (!prefix.empty()) {
        line.append(prefix);
        line.push_back(L' ');
    }
    line.append(SanitizeSingleLine(message));
    return line;
}

LogDirectoryResolution ResolveLogDirectory(
    const ToolDescriptor& desc, const SettingsResolution& settingsResolution) {
    LogDirectoryResolution res{};
    const auto valid = ValidateToolDescriptor(desc);
    if (!valid.ok) {
        res.ok = false;
        res.error = valid.error;
        return res;
    }
    if (!settingsResolution.ok || settingsResolution.dataDir.empty()) {
        res.ok = false;
        res.error = settingsResolution.error.empty() ? L"Settings resolution is not valid" : settingsResolution.error;
        return res;
    }
    res.ok = true;
    res.mode = settingsResolution.mode;
    res.logDir = settingsResolution.dataDir / L"Logs";
    res.activeLogPath = res.logDir / (desc.shortName + L".log");
    return res;
}

std::filesystem::path ResolveLogDirectory(const SettingsResolution& settingsResolution) {
    if (!settingsResolution.ok || settingsResolution.dataDir.empty()) {
        return {};
    }
    return settingsResolution.dataDir / L"Logs";
}

Logger::Logger(
    ToolDescriptor descriptor,
    SettingsResolution settingsResolution,
    LogIoHooks ioHooks,
    LogPrefixLookup prefixLookup)
    : m_descriptor(std::move(descriptor)),
      m_resolution(ResolveLogDirectory(m_descriptor, settingsResolution)),
      m_ioHooks(std::move(ioHooks)),
      m_prefixLookup(std::move(prefixLookup)),
      m_sessionId(m_ioHooks.sessionIdOverride.empty() ? GenerateSessionId() : m_ioHooks.sessionIdOverride) {}

Logger::~Logger() {
    Close();
}

SYSTEMTIME Logger::NowLocalTimeLocked() const {
    if (m_ioHooks.nowLocalTime) {
        return m_ioHooks.nowLocalTime();
    }
    SYSTEMTIME st{};
    GetLocalTime(&st);
    return st;
}

std::optional<uint64_t> Logger::QueryActiveFileSizeLocked(DWORD* outErr) const {
    if (outErr) *outErr = ERROR_SUCCESS;
    if (m_ioHooks.queryFileSize) {
        uint64_t hookedSize = 0;
        DWORD hookErr = ERROR_SUCCESS;
        if (m_ioHooks.queryFileSize(m_handle, hookedSize, hookErr)) {
            return hookedSize;
        }
        if (outErr) *outErr = (hookErr != ERROR_SUCCESS) ? hookErr : ERROR_READ_FAULT;
        return std::nullopt;
    }
    if (m_handle != INVALID_HANDLE_VALUE && !m_ioHooks.openForAppend) {
        LARGE_INTEGER sz{};
        if (GetFileSizeEx(m_handle, &sz) && sz.QuadPart >= 0) {
            return static_cast<uint64_t>(sz.QuadPart);
        }
        if (outErr) *outErr = GetLastError();
        return std::nullopt;
    }
    std::error_code ec;
    const auto sz = std::filesystem::file_size(m_resolution.activeLogPath, ec);
    if (!ec) {
        return static_cast<uint64_t>(sz);
    }
    const DWORD err = static_cast<DWORD>(ec.value());
    if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
        return 0ULL;
    }
    if (outErr) *outErr = err;
    return std::nullopt;
}

void Logger::CloseLocked() {
    if (m_handle != INVALID_HANDLE_VALUE) {
        if (m_ioHooks.closeHandle) {
            m_ioHooks.closeHandle(m_handle);
        } else {
            DefaultCloseHandle(m_handle);
        }
        m_handle = INVALID_HANDLE_VALUE;
    }
}

struct Logger::FileLockGuard {
    FileLockGuard(Logger& owner, DWORD* outErr = nullptr) : m_owner(owner) {
        m_acquired = m_owner.AcquireFileLockLocked(&m_err);
        if (outErr) *outErr = m_err;
    }
    ~FileLockGuard() {
        if (m_acquired) {
            m_owner.ReleaseFileLockLocked();
        }
    }
    FileLockGuard(const FileLockGuard&) = delete;
    FileLockGuard& operator=(const FileLockGuard&) = delete;

    [[nodiscard]] bool Acquired() const noexcept { return m_acquired; }
    [[nodiscard]] DWORD Error() const noexcept { return m_err; }

private:
    Logger& m_owner;
    bool m_acquired = false;
    DWORD m_err = ERROR_SUCCESS;
};

bool Logger::AcquireFileLockLocked(DWORD* outErr) {
    if (outErr) *outErr = ERROR_SUCCESS;
    if (m_fileLockDepth > 0) {
        ++m_fileLockDepth;
        return true;
    }
    if (!m_resolution.ok) {
        if (outErr) *outErr = ERROR_PATH_NOT_FOUND;
        return false;
    }
    std::error_code ec;
    std::filesystem::create_directories(m_resolution.logDir, ec);
    if (ec) {
        if (outErr) *outErr = static_cast<DWORD>(ec.value());
        return false;
    }
    std::filesystem::path lockPath = m_resolution.activeLogPath;
    lockPath += L".lock";
    // Session-independent, privilege-independent exclusive file lock using the same directory ACL
    // as the log file itself. Fails closed if the lock cannot be opened or acquired.
    HANDLE h = CreateFileW(
        lockPath.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH,
        nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD err = GetLastError();
        if (outErr) *outErr = (err != ERROR_SUCCESS) ? err : ERROR_ACCESS_DENIED;
        return false;
    }
    OVERLAPPED ov{};
    if (!LockFileEx(h, LOCKFILE_EXCLUSIVE_LOCK, 0, 1, 0, &ov)) {
        const DWORD err = GetLastError();
        CloseHandle(h);
        if (outErr) *outErr = (err != ERROR_SUCCESS) ? err : ERROR_LOCK_VIOLATION;
        return false;
    }
    m_fileLockHandle = h;
    m_fileLockDepth = 1;
    return true;
}

void Logger::ReleaseFileLockLocked() {
    if (m_fileLockDepth == 0) {
        return;
    }
    --m_fileLockDepth;
    if (m_fileLockDepth == 0 && m_fileLockHandle != INVALID_HANDLE_VALUE) {
        OVERLAPPED ov{};
        UnlockFileEx(m_fileLockHandle, 0, 1, 0, &ov);
        CloseHandle(m_fileLockHandle);
        m_fileLockHandle = INVALID_HANDLE_VALUE;
    }
}

bool Logger::ReadPendingTruncateMarkerLocked(std::optional<uint64_t>& outOffset, DWORD* outErr) {
    outOffset = std::nullopt;
    if (outErr) *outErr = ERROR_SUCCESS;
    if (m_fileLockHandle == INVALID_HANDLE_VALUE) {
        if (outErr) *outErr = ERROR_INVALID_HANDLE;
        return false;
    }
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(m_fileLockHandle, &sz) || sz.QuadPart < 0) {
        const DWORD err = GetLastError();
        if (outErr) *outErr = (err != ERROR_SUCCESS) ? err : ERROR_READ_FAULT;
        return false;
    }
    if (sz.QuadPart < 16) {
        return true;
    }
    LARGE_INTEGER zero{};
    uint8_t buf[16]{};
    DWORD got = 0;
    if (!SetFilePointerEx(m_fileLockHandle, zero, nullptr, FILE_BEGIN) ||
        !ReadFile(m_fileLockHandle, buf, 16, &got, nullptr) ||
        got != 16) {
        const DWORD err = GetLastError();
        if (outErr) *outErr = (err != ERROR_SUCCESS) ? err : ERROR_READ_FAULT;
        return false;
    }
    static constexpr uint8_t kMagic[8] = {'R', 'L', 'O', 'G', 'T', 'R', 'N', 'C'};
    if (std::memcmp(buf, kMagic, 8) != 0) {
        return true;
    }
    uint64_t val = 0;
    for (int i = 0; i < 8; ++i) {
        val |= static_cast<uint64_t>(buf[8 + i]) << (i * 8);
    }
    outOffset = val;
    return true;
}

bool Logger::WritePendingTruncateMarkerLocked(uint64_t offset, DWORD* outErr) {
    if (outErr) *outErr = ERROR_SUCCESS;
    if (m_fileLockHandle == INVALID_HANDLE_VALUE) {
        if (outErr) *outErr = ERROR_INVALID_HANDLE;
        return false;
    }
    uint8_t buf[16]{'R', 'L', 'O', 'G', 'T', 'R', 'N', 'C', 0, 0, 0, 0, 0, 0, 0, 0};
    for (int i = 0; i < 8; ++i) {
        buf[8 + i] = static_cast<uint8_t>((offset >> (i * 8)) & 0xFFU);
    }
    LARGE_INTEGER zero{};
    DWORD written = 0;
    if (!SetFilePointerEx(m_fileLockHandle, zero, nullptr, FILE_BEGIN) ||
        !WriteFile(m_fileLockHandle, buf, 16, &written, nullptr) ||
        written != 16 ||
        !SetEndOfFile(m_fileLockHandle) ||
        !FlushFileBuffers(m_fileLockHandle)) {
        const DWORD err = GetLastError();
        if (outErr) *outErr = (err != ERROR_SUCCESS) ? err : ERROR_WRITE_FAULT;
        return false;
    }
    return true;
}

bool Logger::ClearPendingTruncateMarkerLocked(DWORD* outErr) {
    if (outErr) *outErr = ERROR_SUCCESS;
    if (m_fileLockHandle == INVALID_HANDLE_VALUE) {
        return true;
    }
    // m_fileLockHandle is opened with FILE_FLAG_WRITE_THROUGH. Only fail if SetFilePointerEx or
    // SetEndOfFile fails (leaving the 16-byte RLOGTRNC marker intact); once SetEndOfFile succeeds
    // the active log is already OS-flushed and the sidecar is visibly 0 bytes, so flush is
    // best-effort and never creates a split-brain state where A reports failure with a clean sidecar.
    LARGE_INTEGER zero{};
    if (!SetFilePointerEx(m_fileLockHandle, zero, nullptr, FILE_BEGIN) ||
        !SetEndOfFile(m_fileLockHandle)) {
        const DWORD err = GetLastError();
        if (outErr) *outErr = (err != ERROR_SUCCESS) ? err : ERROR_WRITE_FAULT;
        return false;
    }
    DWORD flushErr = ERROR_SUCCESS;
    if (m_ioHooks.flushSidecar) {
        (void)m_ioHooks.flushSidecar(m_fileLockHandle, flushErr);
    } else {
        (void)DefaultFlushHandle(m_fileLockHandle, flushErr);
    }
    return true;
}

void Logger::RecordWriteFailureLocked(DWORD winErr, std::vector<LogEvent>& outEvents) {
    m_writeFailed = true;
    m_lastWriteError = winErr;
    m_lastWriteErrorReason = FormatWindowsError(winErr);
    LogEvent ev{};
    ev.kind = LogEventKind::RecordingStopped;
    ev.path = m_resolution.activeLogPath;
    ev.winError = winErr;
    ev.detail = m_lastWriteErrorReason;
    outEvents.push_back(std::move(ev));
}

void Logger::RecordRecoveryLocked(std::vector<LogEvent>& outEvents) {
    if (m_writeFailed) {
        m_writeFailed = false;
        m_lastWriteError = ERROR_SUCCESS;
        m_lastWriteErrorReason.clear();
        LogEvent ev{};
        ev.kind = LogEventKind::RecordingRecovered;
        ev.path = m_resolution.activeLogPath;
        outEvents.push_back(std::move(ev));
    }
}

bool Logger::EnsureOpenLocked() {
    if (m_handle != INVALID_HANDLE_VALUE) return true;
    if (!m_resolution.ok) return false;

    std::error_code ec;
    std::filesystem::create_directories(m_resolution.logDir, ec);
    if (ec) {
        m_lastWriteError = static_cast<DWORD>(ec.value());
        m_lastWriteErrorReason = FormatWindowsError(m_lastWriteError);
        return false;
    }

    DWORD openErr = ERROR_SUCCESS;
    HANDLE h = m_ioHooks.openForAppend ? m_ioHooks.openForAppend(m_resolution.activeLogPath, openErr)
                                       : DefaultOpenForAppend(m_resolution.activeLogPath, openErr);
    if (h == INVALID_HANDLE_VALUE) {
        m_lastWriteError = openErr;
        m_lastWriteErrorReason = FormatWindowsError(openErr);
        return false;
    }
    m_handle = h;
    if (!m_sessionDiskStartCaptured || m_needsTailRepair) {
        DWORD repairErr = ERROR_SUCCESS;
        if (!VerifyAndRepairTailLocked(&repairErr)) {
            m_lastWriteError = (repairErr != ERROR_SUCCESS) ? repairErr : ERROR_WRITE_FAULT;
            m_lastWriteErrorReason = FormatWindowsError(m_lastWriteError);
            return false;
        }
        m_needsTailRepair = false;
        if (!m_sessionDiskStartCaptured) {
            DWORD postSizeErr = ERROR_SUCCESS;
            const auto postSizeOpt = QueryActiveFileSizeLocked(&postSizeErr);
            if (!postSizeOpt.has_value()) {
                CloseLocked();
                m_lastWriteError = (postSizeErr != ERROR_SUCCESS) ? postSizeErr : ERROR_READ_FAULT;
                m_lastWriteErrorReason = FormatWindowsError(m_lastWriteError);
                return false;
            }
            m_sessionDiskStartOffset = *postSizeOpt;
            m_sessionDiskStartCaptured = true;
        }
    }
    return true;
}

bool Logger::VerifyAndRepairTailLocked(DWORD* outErr) {
    if (outErr) *outErr = ERROR_SUCCESS;
    DWORD markerErr = ERROR_SUCCESS;
    std::optional<uint64_t> pendingMarkerOffset;
    if (!ReadPendingTruncateMarkerLocked(pendingMarkerOffset, &markerErr)) {
        CloseLocked();
        if (outErr) *outErr = (markerErr != ERROR_SUCCESS) ? markerErr : ERROR_READ_FAULT;
        return false;
    }
    DWORD sizeErr = ERROR_SUCCESS;
    const auto initialSizeOpt = QueryActiveFileSizeLocked(&sizeErr);
    if (!initialSizeOpt.has_value()) {
        CloseLocked();
        if (outErr) *outErr = (sizeErr != ERROR_SUCCESS) ? sizeErr : ERROR_READ_FAULT;
        return false;
    }
    if (*initialSizeOpt == 0) {
        if (pendingMarkerOffset.has_value()) {
            (void)ClearPendingTruncateMarkerLocked();
        }
        return true;
    }
    // Fast shared-read tail check first so a healthy nonempty log can be opened
    // concurrently by multiple loggers without rewriting anything.
    bool needsRepair = pendingMarkerOffset.has_value();
    if (!needsRepair) {
        HANDLE peekHandle = CreateFileW(
            m_resolution.activeLogPath.c_str(),
            FILE_READ_DATA | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL,
            nullptr);
        if (peekHandle == INVALID_HANDLE_VALUE) {
            const DWORD openErr = GetLastError();
            CloseLocked();
            if (outErr) *outErr = (openErr != ERROR_SUCCESS) ? openErr : ERROR_ACCESS_DENIED;
            return false;
        }
        LARGE_INTEGER peekSz{};
        if (!GetFileSizeEx(peekHandle, &peekSz) || peekSz.QuadPart < 0) {
            const DWORD szErr = GetLastError();
            CloseHandle(peekHandle);
            CloseLocked();
            if (outErr) *outErr = (szErr != ERROR_SUCCESS) ? szErr : ERROR_READ_FAULT;
            return false;
        }
        if (peekSz.QuadPart > 0) {
            LARGE_INTEGER lastPos{};
            lastPos.QuadPart = peekSz.QuadPart - 1;
            char lastCh = '\0';
            DWORD gotLast = 0;
            if (!SetFilePointerEx(peekHandle, lastPos, nullptr, FILE_BEGIN) ||
                !ReadFile(peekHandle, &lastCh, 1, &gotLast, nullptr) ||
                gotLast != 1) {
                const DWORD readErr = GetLastError();
                CloseHandle(peekHandle);
                CloseLocked();
                if (outErr) *outErr = (readErr != ERROR_SUCCESS) ? readErr : ERROR_READ_FAULT;
                return false;
            }
            needsRepair = (lastCh != '\n');
        }
        CloseHandle(peekHandle);
    }

    if (!needsRepair) {
        return true;
    }

    // Hold FileLockGuard across re-verification, backward scan / rejected-payload tail check,
    // truncation, and flush. FILE_SHARE_READ | FILE_SHARE_WRITE allows repair even when another
    // Logger instance holds an idle open append handle, while FileLockGuard serializes all writers.
    CloseLocked();
    HANDLE repairHandle = CreateFileW(
        m_resolution.activeLogPath.c_str(),
        FILE_READ_DATA | FILE_WRITE_DATA | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (repairHandle == INVALID_HANDLE_VALUE) {
        const DWORD openErr = GetLastError();
        if (outErr) *outErr = (openErr != ERROR_SUCCESS) ? openErr : ERROR_SHARING_VIOLATION;
        return false;
    }
    LARGE_INTEGER liveSz{};
    if (!GetFileSizeEx(repairHandle, &liveSz) || liveSz.QuadPart < 0) {
        const DWORD szErr = GetLastError();
        CloseHandle(repairHandle);
        if (outErr) *outErr = (szErr != ERROR_SUCCESS) ? szErr : ERROR_READ_FAULT;
        return false;
    }
    uint64_t totalBytes = static_cast<uint64_t>(liveSz.QuadPart);
    if (totalBytes > 0) {
        LARGE_INTEGER lastPos{};
        lastPos.QuadPart = static_cast<LONGLONG>(totalBytes - 1);
        char lastCh = '\0';
        DWORD gotLast = 0;
        if (!SetFilePointerEx(repairHandle, lastPos, nullptr, FILE_BEGIN) ||
            !ReadFile(repairHandle, &lastCh, 1, &gotLast, nullptr) ||
            gotLast != 1) {
            const DWORD readErr = GetLastError();
            CloseHandle(repairHandle);
            if (outErr) *outErr = (readErr != ERROR_SUCCESS) ? readErr : ERROR_READ_FAULT;
            return false;
        }
        std::optional<uint64_t> truncTarget;
        if (pendingMarkerOffset.has_value()) {
            // Cross-process authoritative marker recorded in the lock sidecar after a blocked
            // rollback: every byte past *pendingMarkerOffset is uncommitted and must be truncated
            // before any writer (same or sibling Logger) appends or reconciles.
            if (totalBytes > *pendingMarkerOffset) {
                truncTarget = *pendingMarkerOffset;
            }
        } else if (lastCh != '\n') {
            uint64_t cleanEnd = 0;
            uint64_t remaining = totalBytes;
            constexpr size_t kChunk = 4096;
            std::string buf(kChunk, '\0');
            while (remaining > 0) {
                const size_t step = static_cast<size_t>(std::min<uint64_t>(remaining, kChunk));
                remaining -= step;
                LARGE_INTEGER chunkPos{};
                chunkPos.QuadPart = static_cast<LONGLONG>(remaining);
                DWORD gotChunk = 0;
                if (!SetFilePointerEx(repairHandle, chunkPos, nullptr, FILE_BEGIN) ||
                    !ReadFile(repairHandle, buf.data(), static_cast<DWORD>(step), &gotChunk, nullptr) ||
                    gotChunk != step) {
                    const DWORD readErr = GetLastError();
                    CloseHandle(repairHandle);
                    if (outErr) *outErr = (readErr != ERROR_SUCCESS) ? readErr : ERROR_READ_FAULT;
                    return false;
                }
                const size_t nl = buf.rfind('\n', static_cast<size_t>(gotChunk) - 1);
                if (nl != std::string::npos) {
                    cleanEnd = remaining + nl + 1;
                    break;
                }
            }
            truncTarget = cleanEnd;
        }
        if (truncTarget.has_value()) {
            LARGE_INTEGER truncPos{};
            truncPos.QuadPart = static_cast<LONGLONG>(*truncTarget);
            if (!SetFilePointerEx(repairHandle, truncPos, nullptr, FILE_BEGIN) ||
                !SetEndOfFile(repairHandle) ||
                !FlushFileBuffers(repairHandle)) {
                const DWORD truncErr = GetLastError();
                CloseHandle(repairHandle);
                if (outErr) *outErr = (truncErr != ERROR_SUCCESS) ? truncErr : ERROR_WRITE_FAULT;
                return false;
            }
        }
    }
    if (pendingMarkerOffset.has_value()) {
        DWORD clearErr = ERROR_SUCCESS;
        if (!ClearPendingTruncateMarkerLocked(&clearErr)) {
            CloseHandle(repairHandle);
            if (outErr) *outErr = (clearErr != ERROR_SUCCESS) ? clearErr : ERROR_WRITE_FAULT;
            return false;
        }
    }
    CloseHandle(repairHandle);
    DWORD reopenErr = ERROR_SUCCESS;
    HANDLE rh = m_ioHooks.openForAppend
                    ? m_ioHooks.openForAppend(m_resolution.activeLogPath, reopenErr)
                    : DefaultOpenForAppend(m_resolution.activeLogPath, reopenErr);
    if (rh == INVALID_HANDLE_VALUE) {
        if (outErr) *outErr = reopenErr;
        return false;
    }
    m_handle = rh;
    return true;
}

bool Logger::ForceRotateLocked(std::vector<LogEvent>& outEvents) {
    // Never archive an unrepaired active log containing a pending write-ahead marker or
    // unterminated partial tail into .1.log.
    DWORD repairErr = ERROR_SUCCESS;
    if (!VerifyAndRepairTailLocked(&repairErr)) {
        RecordWriteFailureLocked(repairErr != ERROR_SUCCESS ? repairErr : ERROR_WRITE_FAULT, outEvents);
        return false;
    }
    CloseLocked();
    const std::filesystem::path rotatedPath = m_resolution.logDir / (m_descriptor.shortName + L".1.log");
    std::error_code ec;
    if (std::filesystem::exists(m_resolution.activeLogPath, ec)) {
        if (!MoveFileExW(
                m_resolution.activeLogPath.c_str(), rotatedPath.c_str(),
                MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            const DWORD err = GetLastError();
            RecordWriteFailureLocked(err, outEvents);
            return false;
        }
    }
    m_entries.clear();
    m_sessionHeaderCommitted = false;
    m_sessionDiskStartOffset = 0;
    m_needsTailRepair = false;
    (void)ClearPendingTruncateMarkerLocked();
    if (!EnsureOpenLocked()) {
        RecordWriteFailureLocked(m_lastWriteError, outEvents);
        return false;
    }
    LogEvent rotEv{};
    rotEv.kind = LogEventKind::Rotated;
    rotEv.path = m_resolution.activeLogPath;
    rotEv.detail = rotatedPath.wstring();
    outEvents.push_back(std::move(rotEv));
    return true;
}

bool Logger::RotateIfNeededLocked(
    size_t incomingBytes, std::vector<LogEvent>& outEvents, uint64_t* outPreWriteSize) {
    DWORD sizeErr = ERROR_SUCCESS;
    const auto currentSizeOpt = QueryActiveFileSizeLocked(&sizeErr);
    if (!currentSizeOpt.has_value()) {
        CloseLocked();
        RecordWriteFailureLocked(sizeErr != ERROR_SUCCESS ? sizeErr : ERROR_READ_FAULT, outEvents);
        return false;
    }
    const uint64_t currentSize = *currentSizeOpt;
    if (m_maxStorageBytes > 0 && currentSize > 0 && currentSize + incomingBytes > m_maxStorageBytes) {
        if (!ForceRotateLocked(outEvents)) {
            return false;
        }
        if (outPreWriteSize) *outPreWriteSize = 0ULL;
        return true;
    }
    if (outPreWriteSize) *outPreWriteSize = currentSize;
    return true;
}

bool Logger::RollbackUnflushedWriteLocked(
    uint64_t preWriteSize, std::string_view expectedPayload, DWORD* outErr) {
    if (outErr) *outErr = ERROR_SUCCESS;
    CloseLocked();
    HANDLE truncHandle = CreateFileW(
        m_resolution.activeLogPath.c_str(),
        FILE_READ_DATA | FILE_WRITE_DATA | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (truncHandle == INVALID_HANDLE_VALUE) {
        if (outErr) *outErr = GetLastError();
        m_needsTailRepair = true;
        return false;
    }
    LARGE_INTEGER curSz{};
    if (!GetFileSizeEx(truncHandle, &curSz) || curSz.QuadPart < 0) {
        const DWORD err = GetLastError();
        CloseHandle(truncHandle);
        if (outErr) *outErr = (err != ERROR_SUCCESS) ? err : ERROR_READ_FAULT;
        m_needsTailRepair = true;
        return false;
    }
    const uint64_t currentSize = static_cast<uint64_t>(curSz.QuadPart);
    if (currentSize == preWriteSize) {
        CloseHandle(truncHandle);
        m_needsTailRepair = false;
        return true;
    }
    // Never truncate bytes unless they match a prefix of this call's own unflushed payload.
    if (currentSize < preWriteSize || (currentSize - preWriteSize) > expectedPayload.size()) {
        CloseHandle(truncHandle);
        if (outErr) *outErr = ERROR_INVALID_DATA;
        m_needsTailRepair = true;
        return false;
    }
    const size_t delta = static_cast<size_t>(currentSize - preWriteSize);
    std::string writtenBuf(delta, '\0');
    LARGE_INTEGER pos{};
    pos.QuadPart = static_cast<LONGLONG>(preWriteSize);
    DWORD got = 0;
    if (!SetFilePointerEx(truncHandle, pos, nullptr, FILE_BEGIN) ||
        !ReadFile(truncHandle, writtenBuf.data(), static_cast<DWORD>(delta), &got, nullptr) ||
        got != delta) {
        const DWORD err = GetLastError();
        CloseHandle(truncHandle);
        if (outErr) *outErr = (err != ERROR_SUCCESS) ? err : ERROR_READ_FAULT;
        m_needsTailRepair = true;
        return false;
    }
    if (std::string_view(writtenBuf) != expectedPayload.substr(0, delta)) {
        CloseHandle(truncHandle);
        if (outErr) *outErr = ERROR_INVALID_DATA;
        m_needsTailRepair = true;
        return false;
    }
    const bool ok = SetFilePointerEx(truncHandle, pos, nullptr, FILE_BEGIN) &&
                    SetEndOfFile(truncHandle) &&
                    FlushFileBuffers(truncHandle);
    const DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(truncHandle);
    if (ok) {
        m_needsTailRepair = false;
        return true;
    }
    if (outErr) *outErr = err;
    m_needsTailRepair = true;
    return false;
}

static LogLevel InferRecoveredLogLevel(std::wstring_view line, const LogPrefixLookup& lookup) {
    if (line.find(L"LEVEL=\"Error\"") != std::wstring_view::npos) return LogLevel::Error;
    if (line.find(L"LEVEL=\"Warning\"") != std::wstring_view::npos) return LogLevel::Warning;
    if (line.find(L"LEVEL=\"Success\"") != std::wstring_view::npos) return LogLevel::Success;
    if (line.find(L"LEVEL=\"Finished\"") != std::wstring_view::npos) return LogLevel::Finished;
    if (line.find(L"LEVEL=\"Information\"") != std::wstring_view::npos) return LogLevel::Information;
    if (line.size() <= 22) return LogLevel::Information;
    const std::wstring_view body = line.substr(22);
    auto matchesPrefix = [&](std::wstring_view pref) -> bool {
        return !pref.empty() && body.starts_with(pref) &&
               (body.size() == pref.size() || body[pref.size()] == L' ');
    };
    // Accept both the active translated prefix and the built-in English prefix so recovery
    // under a non-English pack still classifies English log lines at their true severity.
    for (LogLevel lvl : {LogLevel::Error, LogLevel::Warning, LogLevel::Success, LogLevel::Finished}) {
        if (lookup) {
            const std::wstring translated = lookup(lvl);
            if (matchesPrefix(translated)) {
                return lvl;
            }
        }
        if (matchesPrefix(DefaultLogLevelPrefix(lvl))) {
            return lvl;
        }
    }
    return LogLevel::Information;
}

void Logger::ReconcileEntriesFromDiskLocked(uint64_t maxBytes) {
    std::ifstream in(m_resolution.activeLogPath, std::ios::binary);
    if (!in.is_open()) return;
    in.seekg(0, std::ios::end);
    const auto fileEnd = static_cast<uint64_t>(in.tellg());
    const uint64_t endPos = (maxBytes == UINT64_MAX) ? fileEnd : std::min<uint64_t>(maxBytes, fileEnd);
    const uint64_t startPos = std::min<uint64_t>(m_sessionDiskStartOffset, endPos);
    in.seekg(static_cast<std::streamoff>(startPos), std::ios::beg);
    const size_t toRead = static_cast<size_t>(endPos - startPos);
    std::string content(toRead, '\0');
    if (toRead > 0) {
        in.read(content.data(), static_cast<std::streamsize>(toRead));
        content.resize(static_cast<size_t>(in.gcount()));
    }
    std::vector<std::wstring> diskLines;
    size_t pos = 0;
    while (pos < content.size()) {
        const size_t eol = content.find('\n', pos);
        if (eol == std::string::npos) {
            // Never publish an unterminated trailing fragment as a committed row.
            break;
        }
        std::string raw = content.substr(pos, eol - pos);
        if (!raw.empty() && raw.back() == '\r') raw.pop_back();
        if (!raw.empty()) {
            diskLines.push_back(Utf8ToWide(raw));
        }
        pos = eol + 1;
    }
    if (diskLines.size() <= m_entries.size()) return;
    for (size_t i = m_entries.size(); i < diskLines.size(); ++i) {
        const auto& line = diskLines[i];
        std::wstring ts = (line.size() >= 19) ? line.substr(0, 19) : std::wstring{};
        const LogLevel lvl = InferRecoveredLogLevel(line, m_prefixLookup);
        m_entries.push_back(LogEntry{lvl, std::move(ts), line});
    }
}

bool Logger::WriteSingleLineLocked(
    LogLevel level,
    std::wstring_view message,
    bool countErrorLevel,
    std::vector<LogEvent>& outEvents,
    bool requireSessionHeader,
    uint64_t operationId) {
    FileLockGuard fileLock(*this);
    if (!fileLock.Acquired()) {
        RecordWriteFailureLocked(fileLock.Error(), outEvents);
        return false;
    }
    const bool isSessionStart = message.starts_with(L"SESSION_START=\"");
    if (requireSessionHeader && !m_sessionHeaderCommitted && !isSessionStart) {
        if (!WriteSingleLineLocked(LogLevel::Information, SessionStartMessage(), false, outEvents, false)) {
            return false;
        }
    }

    const SYSTEMTIME st = NowLocalTimeLocked();
    const std::wstring formatted = FormatLogLine(st, level, message, m_prefixLookup);
    const std::string payload = WideToUtf8(formatted) + "\r\n";

    if (!EnsureOpenLocked()) {
        RecordWriteFailureLocked(m_lastWriteError, outEvents);
        return false;
    }
    DWORD tailErr = ERROR_SUCCESS;
    if (!VerifyAndRepairTailLocked(&tailErr)) {
        RecordWriteFailureLocked(tailErr != ERROR_SUCCESS ? tailErr : ERROR_WRITE_FAULT, outEvents);
        return false;
    }
    uint64_t preWriteSize = 0;
    if (!RotateIfNeededLocked(payload.size(), outEvents, &preWriteSize)) {
        return false;
    }
    if (requireSessionHeader && !m_sessionHeaderCommitted && !isSessionStart) {
        // Rotation above opened a fresh active file and reset m_sessionHeaderCommitted; commit the
        // session header first so the new active file always carries its localized prefix map.
        if (!WriteSingleLineLocked(LogLevel::Information, SessionStartMessage(), false, outEvents, false)) {
            return false;
        }
        DWORD postHdrErr = ERROR_SUCCESS;
        const auto postHdrSize = QueryActiveFileSizeLocked(&postHdrErr);
        if (!postHdrSize.has_value()) {
            CloseLocked();
            RecordWriteFailureLocked(postHdrErr != ERROR_SUCCESS ? postHdrErr : ERROR_READ_FAULT, outEvents);
            return false;
        }
        preWriteSize = *postHdrSize;
    }
    // Write-ahead durability protocol: persist preWriteSize in the lock sidecar BEFORE writing
    // a single byte to the active log. If the write fails, flush fails, rollback fails, storage
    // dies, or the process terminates before commit, the sidecar marker is already durably on
    // disk so the next opener or writer truncates the uncommitted tail before appending.
    DWORD walErr = ERROR_SUCCESS;
    if (!WritePendingTruncateMarkerLocked(preWriteSize, &walErr)) {
        CloseLocked();
        RecordWriteFailureLocked(walErr != ERROR_SUCCESS ? walErr : ERROR_WRITE_FAULT, outEvents);
        return false;
    }

    DWORD writeErr = ERROR_SUCCESS;
    const bool wrote = m_ioHooks.writeBytes ? m_ioHooks.writeBytes(m_handle, payload, writeErr)
                                            : DefaultWriteBytes(m_handle, payload, writeErr);
    if (!wrote) {
        // Attempt immediate rollback; if it succeeds, clear the write-ahead marker. Otherwise
        // the write-ahead marker stays durably in the lock sidecar for recovery.
        if (RollbackUnflushedWriteLocked(preWriteSize, payload)) {
            (void)ClearPendingTruncateMarkerLocked();
        }
        CloseLocked();
        RecordWriteFailureLocked(writeErr, outEvents);
        return false;
    }

    // Mandatory OS flush before confirming durability or notifying subscribers.
    DWORD flushErr = ERROR_SUCCESS;
    const bool flushed = m_ioHooks.flushHandle ? m_ioHooks.flushHandle(m_handle, flushErr)
                                               : DefaultFlushHandle(m_handle, flushErr);
    if (!flushed) {
        // Attempt immediate rollback; if it succeeds, clear the write-ahead marker. Otherwise
        // the write-ahead marker already persisted in the lock sidecar guarantees that any
        // subsequent writer (this Logger or a sibling) truncates the rejected bytes off disk
        // before appending or reconciling.
        if (RollbackUnflushedWriteLocked(preWriteSize, payload)) {
            (void)ClearPendingTruncateMarkerLocked();
        }
        CloseLocked();
        RecordWriteFailureLocked(flushErr, outEvents);
        return false;
    }

    // Commit: clear the write-ahead marker only after FlushFileBuffers succeeded. If clearing
    // fails (SetFilePointerEx / SetEndOfFile failed, so the 16-byte marker is still intact),
    // attempt immediate rollback and fail closed so disk recovery and Entries() stay consistent.
    DWORD clearWalErr = ERROR_SUCCESS;
    if (!ClearPendingTruncateMarkerLocked(&clearWalErr)) {
        if (RollbackUnflushedWriteLocked(preWriteSize, payload)) {
            (void)ClearPendingTruncateMarkerLocked();
        }
        CloseLocked();
        RecordWriteFailureLocked(clearWalErr != ERROR_SUCCESS ? clearWalErr : ERROR_WRITE_FAULT, outEvents);
        return false;
    }

    if (isSessionStart) {
        m_sessionHeaderCommitted = true;
    }
    if (m_writeFailed) {
        ReconcileEntriesFromDiskLocked(preWriteSize);
    }
    RecordRecoveryLocked(outEvents);

    if (countErrorLevel && level == LogLevel::Error) {
        ++m_errorCount;
        if (operationId != 0) {
            for (auto& [id, count] : m_operationErrors) {
                if (id == operationId) {
                    ++count;
                    break;
                }
            }
        } else {
            for (auto& [id, count] : m_operationErrors) {
                (void)id;
                ++count;
            }
        }
    }
    LogEntry entry{level, FormatTimestamp(st), formatted};
    m_entries.push_back(entry);

    LogEvent lineEv{};
    lineEv.kind = LogEventKind::LineCommitted;
    lineEv.entry = std::move(entry);
    lineEv.path = m_resolution.activeLogPath;
    outEvents.push_back(std::move(lineEv));
    return true;
}

void Logger::QueueEventsLocked(std::vector<LogEvent>&& events) {
    for (auto& ev : events) {
        m_pendingEvents.push_back(std::move(ev));
    }
    events.clear();
}

void Logger::DrainNotifications() {
    std::unique_lock<std::mutex> lock(m_mutex);
    if (m_dispatching) {
        return;
    }
    m_dispatching = true;
    struct DispatchGuard {
        std::unique_lock<std::mutex>& lk;
        bool& flag;
        ~DispatchGuard() {
            if (!lk.owns_lock()) {
                lk.lock();
            }
            flag = false;
        }
    } guard{lock, m_dispatching};
    while (!m_pendingEvents.empty()) {
        LogEvent ev = std::move(m_pendingEvents.front());
        m_pendingEvents.pop_front();
        std::vector<LogSubscriber> subs;
        subs.reserve(m_subscribers.size());
        for (const auto& [tok, fn] : m_subscribers) {
            if (fn) subs.push_back(fn);
        }
        lock.unlock();
        for (const auto& fn : subs) {
            fn(ev);
        }
        lock.lock();
    }
}

void Logger::ApplySettings(const Settings& settings) {
    const auto& sec = settings.DefaultSection();
    const bool enabled = settings.GetBool(sec, L"LoggingEnabled", true);
    const int64_t rawLimit = settings.GetInt64(sec, L"LoggingStorageSize", static_cast<int64_t>(kDefaultMaxStorageBytes));
    const uint64_t maxBytes = (rawLimit > 0) ? static_cast<uint64_t>(rawLimit) : kDefaultMaxStorageBytes;
    Reconfigure(enabled, maxBytes);
}

void Logger::Reconfigure(bool enabled, uint64_t maxStorageBytes) {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        std::vector<LogEvent> events;
        const bool wasInitialized = m_initialized;
        const bool wasEnabled = m_enabled;
        m_initialized = true;
        m_maxStorageBytes = (maxStorageBytes > 0) ? maxStorageBytes : kDefaultMaxStorageBytes;

        if (!wasInitialized) {
            // Startup configuration load: apply saved state without writing a live-toggle notice.
            m_enabled = enabled;
            if (!m_enabled) {
                CloseLocked();
            } else if (m_handle != INVALID_HANDLE_VALUE) {
                FileLockGuard fileLock(*this);
                DWORD repairErr = ERROR_SUCCESS;
                DWORD sizeErr = ERROR_SUCCESS;
                if (!fileLock.Acquired()) {
                    RecordWriteFailureLocked(fileLock.Error(), events);
                } else if (!VerifyAndRepairTailLocked(&repairErr)) {
                    RecordWriteFailureLocked(repairErr != ERROR_SUCCESS ? repairErr : ERROR_WRITE_FAULT, events);
                } else if (const auto szOpt = QueryActiveFileSizeLocked(&sizeErr); !szOpt.has_value()) {
                    CloseLocked();
                    RecordWriteFailureLocked(sizeErr != ERROR_SUCCESS ? sizeErr : ERROR_READ_FAULT, events);
                } else if (*szOpt > m_maxStorageBytes) {
                    (void)ForceRotateLocked(events);
                }
            }
        } else if (wasEnabled && !enabled) {
            // Live toggle off writes one final line saying logging was turned off, then stops.
            (void)WriteSingleLineLocked(LogLevel::Information, L"Logging turned off.", false, events);
            CloseLocked();
            m_enabled = false;
        } else if (!wasEnabled && enabled) {
            m_enabled = true;
            FileLockGuard fileLock(*this);
            DWORD sizeErr = ERROR_SUCCESS;
            if (!fileLock.Acquired()) {
                RecordWriteFailureLocked(fileLock.Error(), events);
            } else if (!EnsureOpenLocked()) {
                RecordWriteFailureLocked(m_lastWriteError, events);
            } else if (const auto szOpt = QueryActiveFileSizeLocked(&sizeErr); !szOpt.has_value()) {
                CloseLocked();
                RecordWriteFailureLocked(sizeErr != ERROR_SUCCESS ? sizeErr : ERROR_READ_FAULT, events);
            } else {
                RecordRecoveryLocked(events);
                if (*szOpt > m_maxStorageBytes) {
                    (void)ForceRotateLocked(events);
                }
            }
        } else {
            m_enabled = enabled;
            if (m_enabled) {
                FileLockGuard fileLock(*this);
                DWORD repairErr = ERROR_SUCCESS;
                DWORD sizeErr = ERROR_SUCCESS;
                if (!fileLock.Acquired()) {
                    RecordWriteFailureLocked(fileLock.Error(), events);
                } else if (!VerifyAndRepairTailLocked(&repairErr)) {
                    RecordWriteFailureLocked(repairErr != ERROR_SUCCESS ? repairErr : ERROR_WRITE_FAULT, events);
                } else if (const auto szOpt = QueryActiveFileSizeLocked(&sizeErr); !szOpt.has_value()) {
                    CloseLocked();
                    RecordWriteFailureLocked(sizeErr != ERROR_SUCCESS ? sizeErr : ERROR_READ_FAULT, events);
                } else if (*szOpt > m_maxStorageBytes) {
                    (void)ForceRotateLocked(events);
                }
            }
        }
        QueueEventsLocked(std::move(events));
    }
    DrainNotifications();
}

bool Logger::Open() {
    bool ok = true;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        std::vector<LogEvent> events;
        m_initialized = true;
        if (!m_enabled) return true;
        FileLockGuard fileLock(*this);
        if (!fileLock.Acquired()) {
            RecordWriteFailureLocked(fileLock.Error(), events);
            ok = false;
        } else if (!EnsureOpenLocked()) {
            RecordWriteFailureLocked(m_lastWriteError, events);
            ok = false;
        } else {
            RecordRecoveryLocked(events);
        }
        QueueEventsLocked(std::move(events));
    }
    DrainNotifications();
    return ok;
}

void Logger::Close() {
    std::lock_guard<std::mutex> lock(m_mutex);
    CloseLocked();
}

static std::wstring SanitizeDiagnosticActionTokens(std::wstring_view seg) {
    if (seg.find(L"ACTION=\"") == std::wstring_view::npos ||
        seg.find(L"TARGET=\"") == std::wstring_view::npos ||
        seg.find(L"SESSION=\"") == std::wstring_view::npos) {
        return std::wstring(seg);
    }
    std::wstring out;
    out.reserve(seg.size() + 10);
    size_t pos = 0;
    constexpr std::wstring_view kNeedle = L"ACTION=\"";
    while (pos < seg.size()) {
        const size_t hit = seg.find(kNeedle, pos);
        if (hit == std::wstring_view::npos) {
            out.append(seg.substr(pos));
            break;
        }
        out.append(seg.substr(pos, hit - pos));
        out.append(L"DIAG_ACTION=\"");
        pos = hit + kNeedle.size();
    }
    return out;
}

bool Logger::FlushPendingStartupEntriesLocked(std::vector<LogEvent>& outEvents) {
    while (!m_pendingStartupEntries.empty()) {
        const std::wstring nextEntry = m_pendingStartupEntries.front();
        const std::wstring safeEntry = nextEntry.starts_with(L"SESSION_START=\"")
                                           ? nextEntry
                                           : SanitizeDiagnosticActionTokens(nextEntry);
        if (!WriteSingleLineLocked(LogLevel::Information, safeEntry, false, outEvents)) {
            return false;
        }
        m_pendingStartupEntries.pop_front();
    }
    return true;
}

bool Logger::QueueStartupEntries(std::vector<std::wstring> entries) {
    bool allOk = true;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (auto& entry : entries) {
            if (!entry.empty()) {
                m_pendingStartupEntries.push_back(std::move(entry));
            }
        }
        if (!m_enabled) {
            m_pendingStartupEntries.clear();
            return true;
        }
        std::vector<LogEvent> events;
        allOk = FlushPendingStartupEntriesLocked(events);
        QueueEventsLocked(std::move(events));
    }
    DrainNotifications();
    return allOk;
}

uint64_t Logger::BeginOperation() {
    std::lock_guard<std::mutex> lock(m_mutex);
    const uint64_t opId = m_nextOperationId++;
    m_operationErrors.emplace_back(opId, 0u);
    return opId;
}

bool Logger::WriteForOperation(uint64_t operationId, LogLevel level, std::wstring_view message) {
    bool allOk = true;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_enabled) return true;
        std::vector<LogEvent> events;
        if (!FlushPendingStartupEntriesLocked(events)) {
            QueueEventsLocked(std::move(events));
            allOk = false;
        } else {
            size_t pos = 0;
            bool wroteAny = false;
            while (pos <= message.size()) {
                size_t eol = message.find(L'\n', pos);
                const bool hasNl = (eol != std::wstring_view::npos);
                if (!hasNl) eol = message.size();
                std::wstring_view seg = message.substr(pos, eol - pos);
                if (!seg.empty() && seg.back() == L'\r') seg.remove_suffix(1);
                pos = hasNl ? (eol + 1) : (message.size() + 1);
                if (seg.empty()) continue;
                wroteAny = true;
                const std::wstring safeSeg = SanitizeDiagnosticActionTokens(seg);
                if (!WriteSingleLineLocked(level, safeSeg, true, events, false, operationId)) {
                    allOk = false;
                    break;
                }
            }
            if (!wroteAny && !message.empty()) {
                const std::wstring safeMsg = SanitizeDiagnosticActionTokens(message);
                allOk = WriteSingleLineLocked(level, safeMsg, true, events, false, operationId);
            }
            QueueEventsLocked(std::move(events));
        }
    }
    DrainNotifications();
    return allOk;
}

bool Logger::FinishOperation(uint64_t operationId, std::wstring_view summary) {
    bool ok = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        size_t opErrors = 0;
        for (const auto& [id, count] : m_operationErrors) {
            if (id == operationId) {
                opErrors = count;
                break;
            }
        }
        if (!m_enabled) {
            m_operationErrors.erase(
                std::remove_if(
                    m_operationErrors.begin(), m_operationErrors.end(),
                    [operationId](const auto& pair) { return pair.first == operationId; }),
                m_operationErrors.end());
            return true;
        }
        const std::wstring_view effectiveSummary = summary.empty() ? L"Operation finished." : summary;
        std::vector<LogEvent> events;
        if (!FlushPendingStartupEntriesLocked(events)) {
            QueueEventsLocked(std::move(events));
            ok = false;
        } else if (opErrors > 0) {
            std::wstring msg(effectiveSummary);
            msg.append(L" (");
            msg.append(std::to_wstring(opErrors));
            msg.append(opErrors == 1 ? L" error)" : L" errors)");
            ok = WriteSingleLineLocked(LogLevel::Error, SanitizeDiagnosticActionTokens(msg), false, events);
            QueueEventsLocked(std::move(events));
        } else {
            ok = WriteSingleLineLocked(
                LogLevel::Finished, SanitizeDiagnosticActionTokens(effectiveSummary), false, events);
            QueueEventsLocked(std::move(events));
        }
        // Only discard the operation's error counter once the closing record has durably committed.
        if (ok) {
            m_operationErrors.erase(
                std::remove_if(
                    m_operationErrors.begin(), m_operationErrors.end(),
                    [operationId](const auto& pair) { return pair.first == operationId; }),
                m_operationErrors.end());
        }
    }
    DrainNotifications();
    return ok;
}

size_t Logger::OperationErrorCount(uint64_t operationId) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& [id, count] : m_operationErrors) {
        if (id == operationId) return count;
    }
    return 0;
}

bool Logger::Write(LogLevel level, std::wstring_view message) {
    bool allOk = true;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_enabled) return true;
        std::vector<LogEvent> events;
        if (!FlushPendingStartupEntriesLocked(events)) {
            QueueEventsLocked(std::move(events));
            allOk = false;
        } else {
            // Split multiline messages into non-empty lines (matching AutoIt _Logging_EditWrite).
            size_t pos = 0;
            bool wroteAny = false;
            while (pos <= message.size()) {
                size_t eol = message.find(L'\n', pos);
                const bool hasNl = (eol != std::wstring_view::npos);
                if (!hasNl) eol = message.size();
                std::wstring_view seg = message.substr(pos, eol - pos);
                if (!seg.empty() && seg.back() == L'\r') seg.remove_suffix(1);
                pos = hasNl ? (eol + 1) : (message.size() + 1);
                if (seg.empty()) continue;
                wroteAny = true;
                const std::wstring safeSeg = SanitizeDiagnosticActionTokens(seg);
                if (!WriteSingleLineLocked(level, safeSeg, true, events)) {
                    allOk = false;
                    break;
                }
            }
            if (!wroteAny && !message.empty()) {
                const std::wstring safeMsg = SanitizeDiagnosticActionTokens(message);
                allOk = WriteSingleLineLocked(level, safeMsg, true, events);
            }
            QueueEventsLocked(std::move(events));
        }
    }
    DrainNotifications();
    return allOk;
}

static std::wstring_view CanonicalLogLevelName(LogLevel level) noexcept {
    switch (level) {
        case LogLevel::Information: return L"Information";
        case LogLevel::Success: return L"Success";
        case LogLevel::Warning: return L"Warning";
        case LogLevel::Error: return L"Error";
        case LogLevel::Finished: return L"Finished";
    }
    return L"Information";
}

std::wstring Logger::SessionStartMessage() const {
    auto resolvePrefix = [this](LogLevel lvl) -> std::wstring {
        std::wstring p;
        if (m_prefixLookup) {
            p = m_prefixLookup(lvl);
        }
        if (p.empty()) {
            p = DefaultLogLevelPrefix(lvl);
        }
        return p;
    };
    return L"SESSION_START=\"" + EscapeQuotedField(m_sessionId) + L"\" tool=" + m_descriptor.shortName +
           L" P_SUCCESS=\"" + EscapeQuotedField(resolvePrefix(LogLevel::Success)) +
           L"\" P_WARNING=\"" + EscapeQuotedField(resolvePrefix(LogLevel::Warning)) +
           L"\" P_ERROR=\"" + EscapeQuotedField(resolvePrefix(LogLevel::Error)) +
           L"\" P_FINISHED=\"" + EscapeQuotedField(resolvePrefix(LogLevel::Finished)) + L"\"";
}

bool Logger::LogAction(
    std::wstring_view action,
    std::wstring_view target,
    LogLevel level,
    std::wstring_view detail) {
    std::wstring msg = L"ACTION=\"" + EscapeQuotedField(action) + L"\" TARGET=\"" + EscapeQuotedField(target) +
                       L"\" SESSION=\"" + EscapeQuotedField(m_sessionId) + L"\" LEVEL=\"" +
                       std::wstring(CanonicalLogLevelName(level)) + L"\"";
    if (!detail.empty()) {
        msg.append(L" | ");
        msg.append(SanitizeSingleLine(detail));
    }
    bool ok = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_enabled) return true;
        std::vector<LogEvent> events;
        if (FlushPendingStartupEntriesLocked(events)) {
            ok = WriteSingleLineLocked(level, msg, true, events, true);
        }
        QueueEventsLocked(std::move(events));
    }
    DrainNotifications();
    return ok;
}

bool Logger::Flush() {
    bool ok = true;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_handle == INVALID_HANDLE_VALUE) return true;
        std::vector<LogEvent> events;
        DWORD err = ERROR_SUCCESS;
        ok = m_ioHooks.flushHandle ? m_ioHooks.flushHandle(m_handle, err) : DefaultFlushHandle(m_handle, err);
        if (!ok) {
            CloseLocked();
            RecordWriteFailureLocked(err, events);
        }
        QueueEventsLocked(std::move(events));
    }
    DrainNotifications();
    return ok;
}

bool Logger::IsOwnedLogFileName(std::wstring_view filename) const {
    // Only delete files this writer actually creates: the active log and its single rotated archive.
    const std::wstring activeName = m_descriptor.shortName + L".log";
    const std::wstring rotatedName = m_descriptor.shortName + L".1.log";
    return EqualsIgnoreCase(filename, activeName) || EqualsIgnoreCase(filename, rotatedName);
}

ClearLogResult Logger::ClearLog() {
    ClearLogResult res{};
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        std::vector<LogEvent> events;
        FileLockGuard fileLock(*this);
        if (!fileLock.Acquired()) {
            res.status = ClearLogStatus::PartiallyCleared;
            res.failedCount = 1;
            res.firstFailedFile = m_descriptor.shortName + L".log.lock";
            res.winError = fileLock.Error();
            res.errorReason = FormatWindowsError(fileLock.Error());
            LogEvent clearEv{};
            clearEv.kind = LogEventKind::Cleared;
            clearEv.path = m_resolution.activeLogPath;
            clearEv.winError = res.winError;
            clearEv.detail = res.errorReason;
            events.push_back(std::move(clearEv));
            QueueEventsLocked(std::move(events));
        } else {
            CloseLocked();

        std::vector<std::filesystem::path> ownedFiles;
        DWORD listErr = ERROR_SUCCESS;
        bool listFailed = false;
        if (m_ioHooks.listDir) {
            std::vector<std::filesystem::path> allFiles;
            if (!m_ioHooks.listDir(m_resolution.logDir, allFiles, listErr)) {
                if (listErr != ERROR_FILE_NOT_FOUND && listErr != ERROR_PATH_NOT_FOUND) {
                    listFailed = true;
                }
            } else {
                for (const auto& p : allFiles) {
                    if (IsOwnedLogFileName(p.filename().wstring())) {
                        ownedFiles.push_back(p);
                    }
                }
            }
        } else {
            std::error_code dirEc;
            const bool isDir = std::filesystem::is_directory(m_resolution.logDir, dirEc);
            if (dirEc) {
                const DWORD errCode = static_cast<DWORD>(dirEc.value());
                if (errCode != ERROR_FILE_NOT_FOUND && errCode != ERROR_PATH_NOT_FOUND) {
                    listFailed = true;
                    listErr = errCode;
                }
            } else if (isDir) {
                std::error_code itEc;
                std::filesystem::directory_iterator it(m_resolution.logDir, itEc);
                if (itEc) {
                    listFailed = true;
                    listErr = static_cast<DWORD>(itEc.value());
                } else {
                    for (; !itEc && it != std::filesystem::directory_iterator(); it.increment(itEc)) {
                        std::error_code regEc;
                        if (!it->is_regular_file(regEc) || regEc) continue;
                        const auto name = it->path().filename().wstring();
                        if (IsOwnedLogFileName(name)) {
                            ownedFiles.push_back(it->path());
                        }
                    }
                    if (itEc) {
                        listFailed = true;
                        listErr = static_cast<DWORD>(itEc.value());
                    }
                }
            }
        }

        if (listFailed) {
            res.status = ClearLogStatus::PartiallyCleared;
            res.failedCount = 1;
            res.firstFailedFile = m_resolution.logDir.filename().wstring();
            res.winError = listErr;
            res.errorReason = FormatWindowsError(listErr);
        } else if (ownedFiles.empty()) {
            res.status = ClearLogStatus::NothingToClear;
        } else {
            bool activeFileDeleted = false;
            for (const auto& f : ownedFiles) {
                std::error_code szEc;
                const auto sz = std::filesystem::file_size(f, szEc);
                DWORD delErr = ERROR_SUCCESS;
                const bool deleted = m_ioHooks.deleteFile ? m_ioHooks.deleteFile(f, delErr)
                                                          : DefaultDeleteFile(f, delErr);
                if (deleted) {
                    ++res.deletedCount;
                    if (!szEc) res.bytesFreed += static_cast<uint64_t>(sz);
                    if (EqualsIgnoreCase(f.filename().wstring(), m_descriptor.shortName + L".log")) {
                        activeFileDeleted = true;
                    }
                } else {
                    ++res.failedCount;
                    if (res.firstFailedFile.empty()) {
                        res.firstFailedFile = f.filename().wstring();
                        res.winError = delErr;
                        res.errorReason = FormatWindowsError(delErr);
                    }
                }
            }
            if (res.failedCount == 0) {
                res.status = ClearLogStatus::Cleared;
            } else {
                res.status = ClearLogStatus::PartiallyCleared;
            }
            if (activeFileDeleted) {
                m_entries.clear();
                m_sessionHeaderCommitted = false;
                m_sessionDiskStartOffset = 0;
                m_needsTailRepair = false;
                (void)ClearPendingTruncateMarkerLocked();
            }
        }

        LogEvent clearEv{};
        clearEv.kind = LogEventKind::Cleared;
        clearEv.path = m_resolution.activeLogPath;
        clearEv.winError = res.winError;
        clearEv.detail = res.errorReason;
        events.push_back(std::move(clearEv));

        if (m_enabled && !listFailed && res.status != ClearLogStatus::NothingToClear) {
            if (EnsureOpenLocked()) {
                res.reopenedAfterClear = WriteSingleLineLocked(
                    LogLevel::Information, L"Log cleared.", false, events);
            } else {
                res.reopenedAfterClear = false;
                RecordWriteFailureLocked(m_lastWriteError, events);
            }
        }
        QueueEventsLocked(std::move(events));
        }
    }
    DrainNotifications();
    return res;
}

bool Logger::TryAgain() {
    bool ok = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_enabled) return true;
        std::vector<LogEvent> events;
        FileLockGuard fileLock(*this);
        if (!fileLock.Acquired()) {
            RecordWriteFailureLocked(fileLock.Error(), events);
            ok = false;
        } else {
            CloseLocked();
            if (!EnsureOpenLocked()) {
                RecordWriteFailureLocked(m_lastWriteError, events);
                ok = false;
            } else {
                DWORD flushErr = ERROR_SUCCESS;
                const bool flushed = m_ioHooks.flushHandle ? m_ioHooks.flushHandle(m_handle, flushErr)
                                                           : DefaultFlushHandle(m_handle, flushErr);
                if (!flushed) {
                    CloseLocked();
                    RecordWriteFailureLocked(flushErr, events);
                    ok = false;
                } else {
                    ReconcileEntriesFromDiskLocked();
                    if (FlushPendingStartupEntriesLocked(events)) {
                        RecordRecoveryLocked(events);
                        ok = true;
                    } else {
                        ok = false;
                    }
                }
            }
        }
        QueueEventsLocked(std::move(events));
    }
    DrainNotifications();
    return ok;
}

size_t Logger::Subscribe(LogSubscriber subscriber) {
    std::lock_guard<std::mutex> lock(m_mutex);
    const size_t tok = m_nextSubscriberToken++;
    m_subscribers.emplace_back(tok, std::move(subscriber));
    return tok;
}

void Logger::Unsubscribe(size_t token) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_subscribers.erase(
        std::remove_if(
            m_subscribers.begin(), m_subscribers.end(),
            [token](const auto& pair) { return pair.first == token; }),
        m_subscribers.end());
}

void Logger::SetPrefixLookup(LogPrefixLookup lookup) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_prefixLookup = std::move(lookup);
}

bool Logger::IsEnabled() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_enabled;
}

uint64_t Logger::MaxStorageBytes() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_maxStorageBytes;
}

bool Logger::IsWriteFailed() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_writeFailed;
}

DWORD Logger::LastWriteError() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_lastWriteError;
}

std::wstring Logger::LastWriteErrorReason() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_lastWriteErrorReason;
}

uint64_t Logger::CurrentFileSizeBytes() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return QueryActiveFileSizeLocked().value_or(0ULL);
}

size_t Logger::ErrorCount() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_errorCount;
}

void Logger::ResetErrorCount() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_errorCount = 0;
}

std::vector<LogEntry> Logger::Entries() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_entries;
}

}  // namespace rui::fw
