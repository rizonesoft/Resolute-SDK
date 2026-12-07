#include <resolute/framework/settings.h>

#include <psapi.h>
#include <shlobj.h>

#include <algorithm>
#include <cwctype>
#include <limits>
#include <map>
#include <system_error>
#include <utility>

namespace rui::fw {

namespace {

std::wstring ToLowerAscii(std::wstring_view value) {
    std::wstring out;
    out.reserve(value.size());
    for (wchar_t ch : value) {
        if (ch >= L'A' && ch <= L'Z') {
            out.push_back(static_cast<wchar_t>(ch - L'A' + L'a'));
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

std::wstring_view TrimWhitespace(std::wstring_view s) {
    size_t start = 0;
    while (start < s.size() && (s[start] == L' ' || s[start] == L'\t' || s[start] == L'\r' || s[start] == L'\n')) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && (s[end - 1] == L' ' || s[end - 1] == L'\t' || s[end - 1] == L'\r' || s[end - 1] == L'\n')) {
        --end;
    }
    return s.substr(start, end - start);
}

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

std::wstring DecodeTextBytes(std::string_view bytes) {
    if (bytes.empty()) return {};
    // UTF-16 LE BOM (used by AutoIt Unicode INI / .lng files).
    if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFF &&
        static_cast<unsigned char>(bytes[1]) == 0xFE) {
        const size_t wcharCount = (bytes.size() - 2) / 2;
        std::wstring out(wcharCount, L'\0');
        for (size_t i = 0; i < wcharCount; ++i) {
            const auto lo = static_cast<unsigned char>(bytes[2 + i * 2]);
            const auto hi = static_cast<unsigned char>(bytes[2 + i * 2 + 1]);
            out[i] = static_cast<wchar_t>(lo | (static_cast<uint16_t>(hi) << 8));
        }
        return out;
    }
    // UTF-8 BOM.
    if (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xEF &&
        static_cast<unsigned char>(bytes[1]) == 0xBB && static_cast<unsigned char>(bytes[2]) == 0xBF) {
        bytes.remove_prefix(3);
    }
    if (bytes.empty()) return {};
    const int needed = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
    if (needed > 0) {
        std::wstring out(static_cast<size_t>(needed), L'\0');
        MultiByteToWideChar(
            CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), static_cast<int>(bytes.size()), out.data(), needed);
        return out;
    }
    // Fallback to Windows ANSI code page for legacy AutoIt ANSI .ini/.lng files.
    const int ansiNeeded = MultiByteToWideChar(
        CP_ACP, 0, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
    if (ansiNeeded <= 0) return {};
    std::wstring out(static_cast<size_t>(ansiNeeded), L'\0');
    MultiByteToWideChar(CP_ACP, 0, bytes.data(), static_cast<int>(bytes.size()), out.data(), ansiNeeded);
    return out;
}

std::filesystem::path QueryExeDir() {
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

std::filesystem::path QueryLocalAppDataDir() {
    PWSTR knownPath = nullptr;
    const HRESULT hr = SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &knownPath);
    if (SUCCEEDED(hr) && knownPath != nullptr) {
        std::filesystem::path result(knownPath);
        CoTaskMemFree(knownPath);
        return result;
    }
    if (knownPath != nullptr) {
        CoTaskMemFree(knownPath);
    }
    std::wstring envBuf(MAX_PATH, L'\0');
    const DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", envBuf.data(), static_cast<DWORD>(envBuf.size()));
    if (len > 0 && len < envBuf.size()) {
        envBuf.resize(len);
        return std::filesystem::path(envBuf);
    }
    return {};
}

bool DefaultHasInnoInstallMarker(const ToolDescriptor& desc, const std::filesystem::path& exeDir) {
    std::error_code ec;
    if (std::filesystem::is_regular_file(exeDir / L".installed", ec)) {
        return true;
    }
    const std::wstring subKey = L"Software\\Rizonesoft\\" + desc.shortName;
    for (HKEY root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER}) {
        DWORD value = 0;
        DWORD size = sizeof(value);
        const LONG rc = RegGetValueW(root, subKey.c_str(), L"Installed", RRF_RT_REG_DWORD, nullptr, &value, &size);
        if (rc == ERROR_SUCCESS && value != 0) {
            return true;
        }
    }
    return false;
}

constexpr size_t kMaxSettingsFileBytes = 16u * 1024u * 1024u;

bool DefaultReadFileBytes(const std::filesystem::path& targetPath, std::string& outBytes, DWORD& winErr) {
    outBytes.clear();
    winErr = ERROR_SUCCESS;
    HANDLE h = CreateFileW(
        targetPath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        winErr = GetLastError();
        return false;
    }
    LARGE_INTEGER fileSize{};
    if (!GetFileSizeEx(h, &fileSize) || fileSize.QuadPart < 0 ||
        static_cast<uint64_t>(fileSize.QuadPart) > kMaxSettingsFileBytes) {
        winErr = (static_cast<uint64_t>(fileSize.QuadPart) > kMaxSettingsFileBytes) ? ERROR_FILE_TOO_LARGE
                                                                                    : GetLastError();
        CloseHandle(h);
        return false;
    }
    outBytes.resize(static_cast<size_t>(fileSize.QuadPart));
    size_t totalRead = 0;
    while (totalRead < outBytes.size()) {
        DWORD chunk = 0;
        const DWORD toRead = static_cast<DWORD>(
            std::min<size_t>(outBytes.size() - totalRead, static_cast<size_t>(1024 * 1024)));
        if (!ReadFile(h, outBytes.data() + totalRead, toRead, &chunk, nullptr)) {
            winErr = GetLastError();
            CloseHandle(h);
            outBytes.clear();
            return false;
        }
        if (chunk == 0) break;
        totalRead += chunk;
    }
    outBytes.resize(totalRead);
    CloseHandle(h);
    return true;
}

bool DefaultWriteTempFileBytes(const std::filesystem::path& tmpPath, const std::string& bytes, DWORD& winErr) {
    winErr = ERROR_SUCCESS;
    HANDLE h = CreateFileW(
        tmpPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        winErr = GetLastError();
        return false;
    }
    size_t totalWritten = 0;
    while (totalWritten < bytes.size()) {
        DWORD chunk = 0;
        const DWORD toWrite = static_cast<DWORD>(
            std::min<size_t>(bytes.size() - totalWritten, static_cast<size_t>(1024 * 1024)));
        if (!WriteFile(h, bytes.data() + totalWritten, toWrite, &chunk, nullptr) || chunk == 0) {
            winErr = GetLastError();
            CloseHandle(h);
            DeleteFileW(tmpPath.c_str());
            return false;
        }
        totalWritten += chunk;
    }
    if (!FlushFileBuffers(h)) {
        winErr = GetLastError();
        CloseHandle(h);
        DeleteFileW(tmpPath.c_str());
        return false;
    }
    CloseHandle(h);
    return true;
}

bool DefaultReplaceFile(
    const std::filesystem::path& tmpPath, const std::filesystem::path& targetPath, DWORD& winErr) {
    winErr = ERROR_SUCCESS;
    if (!MoveFileExW(tmpPath.c_str(), targetPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        winErr = GetLastError();
        DeleteFileW(tmpPath.c_str());
        return false;
    }
    return true;
}

bool DefaultProbeDirectoryWritable(const std::filesystem::path& dir, DWORD& winErr) {
    winErr = ERROR_SUCCESS;
    const std::wstring probeName =
        L".resolute_write_probe_" + std::to_wstring(GetCurrentProcessId()) + L"_" +
        std::to_wstring(GetCurrentThreadId()) + L".tmp";
    const std::filesystem::path probePath = dir / probeName;
    HANDLE h = CreateFileW(
        probePath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
        FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        winErr = GetLastError();
        return false;
    }
    CloseHandle(h);
    return true;
}

std::wstring RuleName(SettingsModeRule rule) {
    switch (rule) {
        case SettingsModeRule::AdjacentIniPortableZero:
            return L"adjacent-ini-portable-0";
        case SettingsModeRule::AdjacentIniPortableEnabled:
            return L"adjacent-ini-portable-enabled";
        case SettingsModeRule::InnoInstallMarker:
            return L"inno-install-marker";
        case SettingsModeRule::DefaultPortable:
            return L"default-portable";
    }
    return L"unknown";
}

bool ParseInt64Strict(std::wstring_view raw, int64_t& out) {
    const auto trimmed = TrimWhitespace(raw);
    if (trimmed.empty()) return false;
    size_t idx = 0;
    bool neg = false;
    if (trimmed[0] == L'-') {
        neg = true;
        idx = 1;
    } else if (trimmed[0] == L'+') {
        idx = 1;
    }
    if (idx >= trimmed.size()) return false;
    uint64_t acc = 0;
    const uint64_t limit = neg ? (static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) + 1ULL)
                               : static_cast<uint64_t>(std::numeric_limits<int64_t>::max());
    for (; idx < trimmed.size(); ++idx) {
        const wchar_t ch = trimmed[idx];
        if (ch < L'0' || ch > L'9') return false;
        const uint64_t digit = static_cast<uint64_t>(ch - L'0');
        if (acc > (limit - digit) / 10ULL) return false;
        acc = acc * 10ULL + digit;
    }
    if (neg) {
        if (acc == static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) + 1ULL) {
            out = std::numeric_limits<int64_t>::min();
        } else {
            out = -static_cast<int64_t>(acc);
        }
    } else {
        out = static_cast<int64_t>(acc);
    }
    return true;
}

bool ReadAdjacentPortableZero(
    const std::filesystem::path& iniPath, std::wstring_view shortName, bool& outIsZero, DWORD& outWinErr) {
    outIsZero = false;
    outWinErr = ERROR_SUCCESS;
    std::string bytes;
    if (!DefaultReadFileBytes(iniPath, bytes, outWinErr)) {
        return false;
    }
    const std::wstring text = DecodeTextBytes(bytes);
    std::wstring currentSection;
    bool foundToolSectionPortable = false;
    bool toolSectionZero = false;
    bool foundAnyPortable = false;
    bool anyZero = false;

    size_t pos = 0;
    while (pos <= text.size()) {
        size_t eol = text.find(L'\n', pos);
        if (eol == std::wstring::npos) eol = text.size();
        std::wstring_view line(text.data() + pos, eol - pos);
        pos = (eol < text.size()) ? (eol + 1) : (text.size() + 1);
        const auto trimmed = TrimWhitespace(line);
        if (trimmed.empty() || trimmed[0] == L';' || trimmed[0] == L'#') continue;
        if (trimmed.front() == L'[' && trimmed.back() == L']') {
            currentSection = std::wstring(TrimWhitespace(trimmed.substr(1, trimmed.size() - 2)));
            continue;
        }
        const size_t eq = trimmed.find(L'=');
        if (eq == std::wstring_view::npos) continue;
        const auto key = TrimWhitespace(trimmed.substr(0, eq));
        const auto val = TrimWhitespace(trimmed.substr(eq + 1));
        if (EqualsIgnoreCase(key, L"Portable")) {
            int64_t num = 1;
            const bool isZero = ParseInt64Strict(val, num) && num == 0;
            // Match GetString / Win32 GetPrivateProfileString first-occurrence semantics.
            if (EqualsIgnoreCase(currentSection, shortName)) {
                if (!foundToolSectionPortable) {
                    foundToolSectionPortable = true;
                    toolSectionZero = isZero;
                }
            }
            if (!foundAnyPortable) {
                foundAnyPortable = true;
                anyZero = isZero;
            }
        }
    }
    outIsZero = foundToolSectionPortable ? toolSectionZero : (foundAnyPortable && anyZero);
    return true;
}

}  // namespace

std::wstring FormatWindowsError(DWORD winError) {
    if (winError == ERROR_SUCCESS) return L"Success";
    LPWSTR buffer = nullptr;
    const DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS;
    const DWORD len = FormatMessageW(
        flags, nullptr, winError, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
    std::wstring msg;
    if (len > 0 && buffer != nullptr) {
        msg.assign(buffer, len);
        LocalFree(buffer);
        msg = std::wstring(TrimWhitespace(msg));
    } else {
        if (buffer != nullptr) LocalFree(buffer);
        msg = L"Windows error " + std::to_wstring(winError);
    }
    return msg;
}

SettingsResolution ResolveSettings(const ToolDescriptor& desc, const SettingsEnvironment& env) {
    SettingsResolution res{};
    const auto valid = ValidateToolDescriptor(desc);
    if (!valid.ok) {
        res.ok = false;
        res.error = valid.error;
        return res;
    }

    const std::filesystem::path exeDir = env.executableDir.empty() ? QueryExeDir() : env.executableDir;
    if (exeDir.empty()) {
        res.ok = false;
        res.error = L"Could not resolve executable directory";
        return res;
    }

    const std::wstring iniFilename = desc.shortName + L".ini";
    const std::filesystem::path adjacentIni = exeDir / iniFilename;
    const DWORD adjAttrs = GetFileAttributesW(adjacentIni.c_str());
    bool hasAdjacentIni = false;
    if (adjAttrs == INVALID_FILE_ATTRIBUTES) {
        const DWORD attrErr = GetLastError();
        if (attrErr != ERROR_FILE_NOT_FOUND && attrErr != ERROR_PATH_NOT_FOUND) {
            res.ok = false;
            res.error = L"Could not inspect adjacent settings file (" + adjacentIni.wstring() + L"): " +
                        FormatWindowsError(attrErr);
            return res;
        }
        hasAdjacentIni = false;
    } else {
        hasAdjacentIni = (adjAttrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
    }

    if (hasAdjacentIni) {
        bool isPortableZero = false;
        DWORD readErr = ERROR_SUCCESS;
        if (!ReadAdjacentPortableZero(adjacentIni, desc.shortName, isPortableZero, readErr)) {
            res.ok = false;
            res.error = L"Could not inspect adjacent settings file (" + adjacentIni.wstring() + L"): " +
                        FormatWindowsError(readErr);
            return res;
        }
        if (isPortableZero) {
            res.mode = SettingsMode::Installed;
            res.rule = SettingsModeRule::AdjacentIniPortableZero;
        } else {
            res.mode = SettingsMode::Portable;
            res.rule = SettingsModeRule::AdjacentIniPortableEnabled;
        }
    } else {
        const bool installed = env.hasInnoInstallMarker
                                   ? env.hasInnoInstallMarker(desc, exeDir)
                                   : DefaultHasInnoInstallMarker(desc, exeDir);
        if (installed) {
            res.mode = SettingsMode::Installed;
            res.rule = SettingsModeRule::InnoInstallMarker;
        } else {
            res.mode = SettingsMode::Portable;
            res.rule = SettingsModeRule::DefaultPortable;
        }
    }

    if (res.mode == SettingsMode::Installed) {
        const std::filesystem::path localAppData =
            env.localAppDataDir.empty() ? QueryLocalAppDataDir() : env.localAppDataDir;
        if (localAppData.empty()) {
            res.ok = false;
            res.error = L"Could not resolve %LOCALAPPDATA% directory";
            return res;
        }
        res.dataDir = localAppData / L"Rizonesoft" / desc.shortName;
        res.settingsPath = res.dataDir / iniFilename;
    } else {
        res.dataDir = exeDir;
        res.settingsPath = adjacentIni;
    }

    res.ok = true;
    res.startupLogLine = L"Settings mode=" +
                         std::wstring(res.mode == SettingsMode::Installed ? L"installed" : L"portable") +
                         L" path=" + res.settingsPath.wstring() + L" rule=" + RuleName(res.rule);
    return res;
}

Settings::Settings(ToolDescriptor descriptor, SettingsEnvironment env, SettingsIoHooks ioHooks)
    : m_descriptor(std::move(descriptor)), m_env(std::move(env)), m_ioHooks(std::move(ioHooks)) {}

std::vector<Settings::IniLine> Settings::ParseIniBytes(std::string_view bytes) {
    std::vector<IniLine> result;
    const std::wstring text = DecodeTextBytes(bytes);
    if (text.empty()) return result;

    std::wstring currentSection;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t eol = text.find(L'\n', pos);
        const bool hasNewline = (eol != std::wstring::npos);
        if (!hasNewline) eol = text.size();
        std::wstring_view rawLine(text.data() + pos, eol - pos);
        if (!rawLine.empty() && rawLine.back() == L'\r') {
            rawLine.remove_suffix(1);
        }
        pos = hasNewline ? (eol + 1) : (text.size() + 1);
        if (!hasNewline && rawLine.empty() && !result.empty()) {
            break;
        }

        const auto trimmed = TrimWhitespace(rawLine);
        if (trimmed.empty() || trimmed[0] == L';' || trimmed[0] == L'#') {
            IniLine entry;
            entry.kind = IniLine::Kind::Raw;
            entry.raw = std::wstring(rawLine);
            entry.section = currentSection;
            result.push_back(std::move(entry));
            continue;
        }
        if (trimmed.front() == L'[' && trimmed.back() == L']') {
            currentSection = std::wstring(TrimWhitespace(trimmed.substr(1, trimmed.size() - 2)));
            IniLine entry;
            entry.kind = IniLine::Kind::Section;
            entry.raw = std::wstring(rawLine);
            entry.section = currentSection;
            result.push_back(std::move(entry));
            continue;
        }
        const size_t eq = rawLine.find(L'=');
        if (eq != std::wstring_view::npos) {
            const auto key = TrimWhitespace(rawLine.substr(0, eq));
            if (!key.empty()) {
                // Preserve value text after '=' (trimming leading/trailing spaces to match AutoIt IniRead).
                const auto val = TrimWhitespace(rawLine.substr(eq + 1));
                IniLine entry;
                entry.kind = IniLine::Kind::KeyValue;
                entry.raw = std::wstring(rawLine);
                entry.section = currentSection;
                entry.key = std::wstring(key);
                entry.value = std::wstring(val);
                result.push_back(std::move(entry));
                continue;
            }
        }
        IniLine entry;
        entry.kind = IniLine::Kind::Raw;
        entry.raw = std::wstring(rawLine);
        entry.section = currentSection;
        result.push_back(std::move(entry));
    }
    return result;
}

std::string Settings::SerializeIniLines(const std::vector<IniLine>& lines) {
    std::wstring out;
    for (const auto& line : lines) {
        switch (line.kind) {
            case IniLine::Kind::Raw:
                out.append(line.raw);
                break;
            case IniLine::Kind::Section:
                out.push_back(L'[');
                out.append(line.section);
                out.push_back(L']');
                break;
            case IniLine::Kind::KeyValue:
                out.append(line.key);
                out.push_back(L'=');
                out.append(line.value);
                break;
        }
        out.append(L"\r\n");
    }
    return WideToUtf8(out);
}

bool Settings::VerifyReadBack(const std::vector<IniLine>& expected, const std::vector<IniLine>& actual) {
    using KeyPair = std::pair<std::wstring, std::wstring>;
    auto toMap = [](const std::vector<IniLine>& lines) {
        std::map<KeyPair, std::wstring> m;
        for (const auto& ln : lines) {
            if (ln.kind == IniLine::Kind::KeyValue) {
                m[{ToLowerAscii(ln.section), ToLowerAscii(ln.key)}] = ln.value;
            }
        }
        return m;
    };
    return toMap(expected) == toMap(actual);
}

bool Settings::Load(std::wstring* outError) {
    m_loaded = false;
    m_dirty = false;
    m_unconfirmedSave = false;
    m_lines.clear();
    m_migration = {};

    m_resolution = ResolveSettings(m_descriptor, m_env);
    if (!m_resolution.ok) {
        if (outError) *outError = m_resolution.error;
        return false;
    }

    // Fail loud at startup if portable mode resolves to a directory the tool cannot write.
    if (m_resolution.mode == SettingsMode::Portable) {
        DWORD probeErr = ERROR_SUCCESS;
        const bool writable = m_ioHooks.probeDirectoryWritable
                                  ? m_ioHooks.probeDirectoryWritable(m_resolution.dataDir, probeErr)
                                  : DefaultProbeDirectoryWritable(m_resolution.dataDir, probeErr);
        if (!writable) {
            const std::wstring errMsg = L"Portable settings directory is not writable (" +
                                        m_resolution.dataDir.wstring() + L"): " + FormatWindowsError(probeErr);
            m_resolution.ok = false;
            m_resolution.error = errMsg;
            if (outError) *outError = errMsg;
            return false;
        }
    }

    std::error_code ec;
    const bool iniExists = std::filesystem::is_regular_file(m_resolution.settingsPath, ec);
    if (!iniExists) {
        // Legacy AutoIt D1 migration: if <Tool>.ini does not exist yet and a legacy <Tool>.lng
        // settings file sits in the resolved settings directory, migrate it atomically once
        // while preserving the source .lng file untouched.
        const std::filesystem::path legacyLng = m_resolution.dataDir / (m_descriptor.shortName + L".lng");
        if (std::filesystem::is_regular_file(legacyLng, ec)) {
            std::string lngBytes;
            DWORD readErr = ERROR_SUCCESS;
            const bool readOk = m_ioHooks.readFile ? m_ioHooks.readFile(legacyLng, lngBytes, readErr)
                                                   : DefaultReadFileBytes(legacyLng, lngBytes, readErr);
            if (!readOk) {
                // Fail loud on unreadable legacy .lng so a temporary lock never silently
                // skips migration and lets a subsequent save create an unmigrated .ini.
                m_migration.attempted = true;
                m_migration.failed = true;
                m_migration.sourcePath = legacyLng;
                m_migration.targetPath = m_resolution.settingsPath;
                m_migration.error = L"Could not read legacy settings file (" + legacyLng.wstring() + L"): " +
                                    FormatWindowsError(readErr);
                if (outError) *outError = m_migration.error;
                return false;
            }
            auto parsedLng = ParseIniBytes(lngBytes);
            bool hasSettingsSection = false;
            for (auto& ln : parsedLng) {
                if (ln.kind == IniLine::Kind::Section) {
                    if (EqualsIgnoreCase(ln.section, m_descriptor.shortName)) {
                        hasSettingsSection = true;
                    } else if (EqualsIgnoreCase(ln.section, L"Settings") ||
                               EqualsIgnoreCase(ln.section, L"Preferences")) {
                        // Normalize legacy [Settings]/[Preferences] sections into [<ShortName>]
                        // so framework consumers reading DefaultSection() receive migrated keys.
                        hasSettingsSection = true;
                        ln.section = m_descriptor.shortName;
                    }
                } else if (ln.kind == IniLine::Kind::KeyValue &&
                           (EqualsIgnoreCase(ln.section, L"Settings") ||
                            EqualsIgnoreCase(ln.section, L"Preferences"))) {
                    ln.section = m_descriptor.shortName;
                }
            }
            if (hasSettingsSection) {
                m_migration.attempted = true;
                m_migration.sourcePath = legacyLng;
                m_migration.targetPath = m_resolution.settingsPath;
                m_lines = std::move(parsedLng);
                m_dirty = true;
                const SettingsSaveResult saveRes = Save();
                if (saveRes.Ok()) {
                    m_migration.migrated = true;
                    m_migration.logLine = L"Migrated legacy settings from " + legacyLng.wstring() + L" to " +
                                          m_resolution.settingsPath.wstring();
                    m_loaded = true;
                    return true;
                }
                // Migration failed: preserve source .lng untouched and clear in-memory state.
                m_migration.failed = true;
                m_migration.error = saveRes.detail;
                m_lines.clear();
                m_dirty = false;
                if (outError) *outError = L"Legacy settings migration failed: " + saveRes.detail;
                return false;
            }
        }
        // Fresh start with no existing INI: loaded cleanly with defaults (created on first write).
        m_loaded = true;
        return true;
    }

    std::string iniBytes;
    DWORD readErr = ERROR_SUCCESS;
    const bool readOk = m_ioHooks.readFile ? m_ioHooks.readFile(m_resolution.settingsPath, iniBytes, readErr)
                                           : DefaultReadFileBytes(m_resolution.settingsPath, iniBytes, readErr);
    if (!readOk) {
        const std::wstring errMsg = L"Could not read settings file (" + m_resolution.settingsPath.wstring() +
                                    L"): " + FormatWindowsError(readErr);
        if (outError) *outError = errMsg;
        return false;
    }
    m_lines = ParseIniBytes(iniBytes);
    m_loaded = true;
    return true;
}

SettingsSaveResult Settings::Save() {
    SettingsSaveResult result{};
    result.path = m_resolution.settingsPath;
    if (!m_resolution.ok || m_resolution.settingsPath.empty()) {
        result.status = PersistStatus::WriteRefused;
        result.detail = m_resolution.error.empty() ? L"Settings path is not resolved" : m_resolution.error;
        return result;
    }

    if (m_resolution.mode == SettingsMode::Installed) {
        std::error_code ec;
        std::filesystem::create_directories(m_resolution.dataDir, ec);
        if (ec) {
            result.status = PersistStatus::WriteRefused;
            result.winError = static_cast<DWORD>(ec.value());
            result.detail = L"Could not create settings directory (" + m_resolution.dataDir.wstring() + L"): " +
                            FormatWindowsError(result.winError);
            return result;
        }
    }

    const std::string payload = SerializeIniLines(m_lines);
    if (payload.size() > kMaxSettingsFileBytes) {
        result.status = PersistStatus::WriteRefused;
        result.winError = ERROR_FILE_TOO_LARGE;
        result.detail = L"Settings payload exceeds maximum supported size of 16 MiB (" +
                        m_resolution.settingsPath.wstring() + L")";
        return result;
    }
    const std::filesystem::path tmpPath =
        m_resolution.settingsPath.wstring() + L".tmp." + std::to_wstring(GetCurrentProcessId()) + L"." +
        std::to_wstring(GetCurrentThreadId());

    DWORD writeErr = ERROR_SUCCESS;
    const bool wroteTmp = m_ioHooks.writeTempFile ? m_ioHooks.writeTempFile(tmpPath, payload, writeErr)
                                                  : DefaultWriteTempFileBytes(tmpPath, payload, writeErr);
    if (!wroteTmp) {
        result.status = PersistStatus::WriteRefused;
        result.winError = writeErr;
        result.detail = L"Could not write temporary settings file in (" + m_resolution.dataDir.wstring() + L"): " +
                        FormatWindowsError(writeErr);
        return result;
    }

    DWORD replaceErr = ERROR_SUCCESS;
    const bool replaced = m_ioHooks.replaceFile
                              ? m_ioHooks.replaceFile(tmpPath, m_resolution.settingsPath, replaceErr)
                              : DefaultReplaceFile(tmpPath, m_resolution.settingsPath, replaceErr);
    if (!replaced) {
        result.status = PersistStatus::WriteRefused;
        result.winError = replaceErr;
        result.detail = L"Could not replace settings file (" + m_resolution.settingsPath.wstring() + L"): " +
                        FormatWindowsError(replaceErr);
        return result;
    }

    // Mandatory post-replacement disk read-back verification before confirming the save.
    std::string readBackBytes;
    DWORD readErr = ERROR_SUCCESS;
    const bool readOk = m_ioHooks.readFile ? m_ioHooks.readFile(m_resolution.settingsPath, readBackBytes, readErr)
                                           : DefaultReadFileBytes(m_resolution.settingsPath, readBackBytes, readErr);
    if (!readOk) {
        m_unconfirmedSave = true;
        result.status = PersistStatus::ReadBackFailed;
        result.winError = readErr;
        result.detail = L"Settings saved but could not be read back (" + m_resolution.settingsPath.wstring() +
                        L"): " + FormatWindowsError(readErr);
        return result;
    }

    const auto readBackLines = ParseIniBytes(readBackBytes);
    if (!VerifyReadBack(m_lines, readBackLines)) {
        m_unconfirmedSave = true;
        result.status = PersistStatus::ReadBackFailed;
        result.winError = ERROR_DATA_CHECKSUM_ERROR;
        result.detail = L"Settings read-back mismatch (" + m_resolution.settingsPath.wstring() +
                        L"): disk contents differ from written values";
        return result;
    }

    m_dirty = false;
    m_unconfirmedSave = false;
    result.status = PersistStatus::Ok;
    return result;
}

bool Settings::HasKey(std::wstring_view section, std::wstring_view key) const {
    for (const auto& ln : m_lines) {
        if (ln.kind == IniLine::Kind::KeyValue && EqualsIgnoreCase(ln.section, section) &&
            EqualsIgnoreCase(ln.key, key)) {
            return true;
        }
    }
    return false;
}

std::wstring Settings::GetString(
    std::wstring_view section, std::wstring_view key, std::wstring_view defaultValue) const {
    for (const auto& ln : m_lines) {
        if (ln.kind == IniLine::Kind::KeyValue && EqualsIgnoreCase(ln.section, section) &&
            EqualsIgnoreCase(ln.key, key)) {
            return ln.value;
        }
    }
    return std::wstring(defaultValue);
}

int Settings::GetInt(std::wstring_view section, std::wstring_view key, int defaultValue) const {
    if (!HasKey(section, key)) return defaultValue;
    int64_t val = 0;
    if (!ParseInt64Strict(GetString(section, key), val)) return defaultValue;
    if (val < std::numeric_limits<int>::min() || val > std::numeric_limits<int>::max()) return defaultValue;
    return static_cast<int>(val);
}

int64_t Settings::GetInt64(std::wstring_view section, std::wstring_view key, int64_t defaultValue) const {
    if (!HasKey(section, key)) return defaultValue;
    int64_t val = 0;
    if (!ParseInt64Strict(GetString(section, key), val)) return defaultValue;
    return val;
}

bool Settings::GetBool(std::wstring_view section, std::wstring_view key, bool defaultValue) const {
    if (!HasKey(section, key)) return defaultValue;
    const auto raw = GetString(section, key);
    const auto trimmed = TrimWhitespace(raw);
    if (trimmed == L"1" || EqualsIgnoreCase(trimmed, L"true") || EqualsIgnoreCase(trimmed, L"yes")) return true;
    if (trimmed == L"0" || EqualsIgnoreCase(trimmed, L"false") || EqualsIgnoreCase(trimmed, L"no")) return false;
    int64_t num = 0;
    if (ParseInt64Strict(trimmed, num)) return num != 0;
    return defaultValue;
}

void Settings::SetString(std::wstring_view section, std::wstring_view key, std::wstring_view value) {
    // Reject CR/LF in INI values so a single key cannot inject lines or sections.
    std::wstring clean;
    clean.reserve(value.size());
    for (wchar_t ch : value) {
        if (ch == L'\r' || ch == L'\n') continue;
        clean.push_back(ch);
    }
    const auto cleanTrimmed = std::wstring(TrimWhitespace(clean));

    bool updated = false;
    for (size_t i = 0; i < m_lines.size();) {
        auto& ln = m_lines[i];
        if (ln.kind == IniLine::Kind::KeyValue && EqualsIgnoreCase(ln.section, section) &&
            EqualsIgnoreCase(ln.key, key)) {
            if (!updated) {
                if (ln.value != cleanTrimmed) {
                    ln.value = cleanTrimmed;
                    m_dirty = true;
                }
                updated = true;
                ++i;
            } else {
                // Remove duplicate occurrences of the same (section, key) so stale values
                // cannot survive alongside the updated key.
                m_lines.erase(m_lines.begin() + static_cast<ptrdiff_t>(i));
                m_dirty = true;
            }
        } else {
            ++i;
        }
    }
    if (updated) {
        return;
    }

    // Insert at the end of an existing matching section if present.
    size_t insertPos = m_lines.size();
    bool inSection = false;
    bool foundSection = false;
    for (size_t i = 0; i < m_lines.size(); ++i) {
        if (m_lines[i].kind == IniLine::Kind::Section) {
            if (inSection) {
                insertPos = i;
                break;
            }
            if (EqualsIgnoreCase(m_lines[i].section, section)) {
                inSection = true;
                foundSection = true;
            }
        }
    }

    if (!foundSection) {
        if (!m_lines.empty() && !(m_lines.back().kind == IniLine::Kind::Raw && m_lines.back().raw.empty())) {
            IniLine blank;
            blank.kind = IniLine::Kind::Raw;
            m_lines.push_back(std::move(blank));
        }
        IniLine secLine;
        secLine.kind = IniLine::Kind::Section;
        secLine.section = std::wstring(section);
        m_lines.push_back(std::move(secLine));
        insertPos = m_lines.size();
    }

    IniLine kv;
    kv.kind = IniLine::Kind::KeyValue;
    kv.section = std::wstring(section);
    kv.key = std::wstring(key);
    kv.value = cleanTrimmed;
    m_lines.insert(m_lines.begin() + static_cast<ptrdiff_t>(insertPos), std::move(kv));
    m_dirty = true;
}

void Settings::SetInt(std::wstring_view section, std::wstring_view key, int value) {
    SetString(section, key, std::to_wstring(value));
}

void Settings::SetInt64(std::wstring_view section, std::wstring_view key, int64_t value) {
    SetString(section, key, std::to_wstring(value));
}

void Settings::SetBool(std::wstring_view section, std::wstring_view key, bool value) {
    SetString(section, key, value ? L"1" : L"0");
}

void Settings::RemoveKey(std::wstring_view section, std::wstring_view key) {
    const auto before = m_lines.size();
    m_lines.erase(
        std::remove_if(
            m_lines.begin(), m_lines.end(),
            [&](const IniLine& ln) {
                return ln.kind == IniLine::Kind::KeyValue && EqualsIgnoreCase(ln.section, section) &&
                       EqualsIgnoreCase(ln.key, key);
            }),
        m_lines.end());
    if (m_lines.size() != before) {
        m_dirty = true;
    }
}

DWORD PriorityToWin32Class(ProcessPriority priority) noexcept {
    switch (priority) {
        case ProcessPriority::Low:
            return IDLE_PRIORITY_CLASS;
        case ProcessPriority::BelowNormal:
            return BELOW_NORMAL_PRIORITY_CLASS;
        case ProcessPriority::Normal:
            return NORMAL_PRIORITY_CLASS;
        case ProcessPriority::AboveNormal:
            return ABOVE_NORMAL_PRIORITY_CLASS;
        case ProcessPriority::High:
            return HIGH_PRIORITY_CLASS;
        case ProcessPriority::Realtime:
            return REALTIME_PRIORITY_CLASS;
    }
    return NORMAL_PRIORITY_CLASS;
}

ProcessPriority Win32ClassToPriority(DWORD priorityClass) noexcept {
    switch (priorityClass) {
        case IDLE_PRIORITY_CLASS:
            return ProcessPriority::Low;
        case BELOW_NORMAL_PRIORITY_CLASS:
            return ProcessPriority::BelowNormal;
        case NORMAL_PRIORITY_CLASS:
            return ProcessPriority::Normal;
        case ABOVE_NORMAL_PRIORITY_CLASS:
            return ProcessPriority::AboveNormal;
        case HIGH_PRIORITY_CLASS:
            return ProcessPriority::High;
        case REALTIME_PRIORITY_CLASS:
            return ProcessPriority::Realtime;
        default:
            return ProcessPriority::Normal;
    }
}

PriorityState ApplyProcessPriority(ProcessPriority stored, bool saveRealtime, const PriorityHooks& hooks) {
    PriorityState state{};
    state.stored = stored;
    state.saveRealtime = saveRealtime;

    const bool cappedNoOptIn = (stored == ProcessPriority::Realtime && !saveRealtime);
    state.requested = cappedNoOptIn ? ProcessPriority::High : stored;

    auto setFn = [&](DWORD cls, DWORD& err) -> bool {
        if (hooks.setPriorityClass) return hooks.setPriorityClass(cls, err);
        err = ERROR_SUCCESS;
        if (!SetPriorityClass(GetCurrentProcess(), cls)) {
            err = GetLastError();
            return false;
        }
        return true;
    };
    auto getFn = [&]() -> DWORD {
        if (hooks.getPriorityClass) return hooks.getPriorityClass();
        return GetPriorityClass(GetCurrentProcess());
    };

    DWORD winErr = ERROR_SUCCESS;
    const DWORD desiredCls = PriorityToWin32Class(state.requested);
    const bool setOk = setFn(desiredCls, winErr);
    const DWORD actualCls = getFn();
    state.effective = Win32ClassToPriority(actualCls);
    state.winError = winErr;

    if (!setOk) {
        state.status = PriorityApplyStatus::RefusedUnchanged;
    } else if (actualCls != desiredCls) {
        state.status = PriorityApplyStatus::RefusedDowngraded;
    } else if (cappedNoOptIn) {
        state.status = PriorityApplyStatus::CappedToHighNoOptIn;
    } else {
        state.status = PriorityApplyStatus::Applied;
    }
    return state;
}

PriorityState ApplyStartupPriority(const Settings& settings, const PriorityHooks& hooks) {
    const auto& sec = settings.DefaultSection();
    int rawPriority = settings.GetInt(sec, L"ProcessPriority", static_cast<int>(ProcessPriority::Normal));
    if (rawPriority < static_cast<int>(ProcessPriority::Low) ||
        rawPriority > static_cast<int>(ProcessPriority::Realtime)) {
        rawPriority = static_cast<int>(ProcessPriority::Normal);
    }
    // Strict opt-in: only exact SaveRealtime=1 enables Realtime; any invalid/non-1 value
    // (such as 2) is rejected so a malformed INI never silently requests Realtime.
    const bool saveRealtime = (TrimWhitespace(settings.GetString(sec, L"SaveRealtime", L"0")) == L"1");
    return ApplyProcessPriority(static_cast<ProcessPriority>(rawPriority), saveRealtime, hooks);
}

MemoryTrimConfig ReadMemoryTrimConfig(const Settings& settings) {
    const auto& sec = settings.DefaultSection();
    MemoryTrimConfig cfg{};
    cfg.reduceMemory = settings.GetBool(sec, L"ReduceMemory", true);
    const int everyMs = settings.GetInt(sec, L"ReduceEveryMill", 300);
    cfg.reduceEveryMs = (everyMs > 0) ? static_cast<uint32_t>(everyMs) : 300U;
    const int minPerc = settings.GetInt(sec, L"MinSysMemoryPerc", 80);
    cfg.minSysMemoryPerc = (minPerc >= 1 && minPerc <= 100) ? static_cast<uint32_t>(minPerc) : 80U;
    return cfg;
}

bool EvaluateMemoryTrimOnce(const MemoryTrimConfig& cfg, const MemoryTrimHooks& hooks) {
    if (!cfg.reduceMemory) return false;
    uint32_t memLoad = 0;
    bool queryOk = false;
    if (hooks.queryMemoryLoad) {
        queryOk = hooks.queryMemoryLoad(memLoad);
    } else {
        MEMORYSTATUSEX ms{};
        ms.dwLength = sizeof(ms);
        if (GlobalMemoryStatusEx(&ms)) {
            memLoad = static_cast<uint32_t>(ms.dwMemoryLoad);
            queryOk = true;
        }
    }
    if (!queryOk || memLoad <= cfg.minSysMemoryPerc) {
        return false;
    }
    if (hooks.trimWorkingSet) {
        return hooks.trimWorkingSet();
    }
    return EmptyWorkingSet(GetCurrentProcess()) != FALSE;
}

}  // namespace rui::fw
