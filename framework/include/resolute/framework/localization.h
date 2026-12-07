#pragma once

#include <windows.h>

#include <cstddef>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "resolute/framework/logging.h"
#include "resolute/framework/tool_descriptor.h"

namespace rui::fw {

enum class PackErrorKind {
    None,
    UnsupportedEncoding,
    Truncated,
    MissingLanguageSection,
    DuplicateKey,
    Unreadable,
    Missing,
};

using StringTable = std::unordered_map<std::wstring, std::unordered_map<std::wstring, std::wstring>>;

struct ParsedLanguagePack {
    bool ok = false;
    std::filesystem::path path;
    std::wstring fileName;
    std::wstring code;
    std::wstring name;
    std::wstring declaredCode;
    bool codeMismatch = false;
    bool isRtl = false;
    PackErrorKind errorKind = PackErrorKind::None;
    std::wstring errorKey;
    size_t errorLine1 = 0;
    size_t errorLine2 = 0;
    DWORD winError = 0;
    std::wstring errorDetail;
    size_t keyCount = 0;
    StringTable sections;
};

struct PackInfo {
    std::wstring code;
    std::wstring fileName;
    std::filesystem::path path;
    std::wstring name;
    std::wstring declaredCode;
    bool codeMismatch = false;
    bool isRtl = false;
    bool usable = false;
    bool isBuiltinEnglishFallback = false;
    PackErrorKind errorKind = PackErrorKind::None;
    std::wstring errorKey;
    size_t errorLine1 = 0;
    size_t errorLine2 = 0;
    DWORD winError = 0;
    std::wstring errorDetail;
    size_t translatedCount = 0;
    size_t totalKeyCount = 0;
    unsigned translatedPercent = 0;
};

enum class PackFolderStatus {
    Ok,
    Empty,
    Missing,
    Unreadable,
};

struct PackDiscoveryResult {
    PackFolderStatus folderStatus = PackFolderStatus::Ok;
    std::filesystem::path folderPath;
    DWORD folderWinError = 0;
    std::wstring folderErrorReason;
    std::vector<PackInfo> packs;
};

struct LocalizationIoHooks {
    std::function<bool(const std::filesystem::path& path, std::string& outBytes, DWORD& winErr)> readFileBytes;
    std::function<bool(const std::filesystem::path& dir, std::vector<std::filesystem::path>& outFiles, DWORD& winErr)>
        listDir;
    std::function<std::vector<std::wstring>()> queryWindowsPreferredLanguages;
    std::function<void(const std::filesystem::path& path)> onBeforeReadChunk;
};

[[nodiscard]] bool IsRtlLanguageCode(std::wstring_view code) noexcept;
[[nodiscard]] bool IsSafeLanguageCode(std::wstring_view code) noexcept;
[[nodiscard]] std::wstring FormatPackErrorReason(const ParsedLanguagePack& pack);
[[nodiscard]] ParsedLanguagePack ParseLanguagePackBytes(
    std::string_view bytes, const std::filesystem::path& path);
[[nodiscard]] ParsedLanguagePack ParseLanguagePackFile(
    const std::filesystem::path& path, const LocalizationIoHooks& ioHooks = {});
[[nodiscard]] std::wstring MatchWindowsLanguage(
    const std::vector<std::wstring>& windowsLanguages,
    const std::vector<std::wstring>& availableCodes);
[[nodiscard]] std::vector<std::wstring> QueryWindowsDisplayLanguages();
[[nodiscard]] StringTable DefaultFrameworkEnglishStrings();

class Localization {
public:
    Localization(
        ToolDescriptor descriptor,
        std::filesystem::path toolLangDir,
        std::filesystem::path commonLangDir = {},
        StringTable toolBuiltinEnglish = {},
        Logger* logger = nullptr,
        LocalizationIoHooks ioHooks = {});

    // Loads a specific language code atomically (whole-pack validation before swap).
    // On failure, retains the previous active language, logs a diagnostic, and returns false.
    bool LoadLanguage(
        std::wstring_view code,
        PackErrorKind* outError = nullptr,
        std::wstring* outReason = nullptr);

    // Startup resolution: empty savedLanguageCode resolves Windows display languages (with
    // regional fallback and Hebrew iw / Norwegian no aliases); non-empty savedLanguageCode loads
    // that pack or falls back to English while retaining the requested code and failure reason.
    bool LoadFromSettings(std::wstring_view savedLanguageCode);

    // Creates an independent preview context (for Preferences live preview) without mutating this
    // application instance. Returns nullptr with outError/outReason if the pack is unusable.
    [[nodiscard]] std::unique_ptr<Localization> CreatePreview(
        std::wstring_view code,
        PackErrorKind* outError = nullptr,
        std::wstring* outReason = nullptr) const;

    // Three-tier lookup: active tool pack -> active common pack -> built-in English -> "[sec.key]".
    // Logs each missing (code, section, key) at most once.
    [[nodiscard]] std::wstring Get(std::wstring_view section, std::wstring_view key) const;
    // Quiet three-tier lookup that never emits a diagnostic write (safe to call from Logger callbacks).
    [[nodiscard]] std::wstring GetQuiet(std::wstring_view section, std::wstring_view key) const;

    // Formats Get(section, key) replacing %{Program.Name} and positional %1..%N placeholders.
    [[nodiscard]] std::wstring Format(
        std::wstring_view section,
        std::wstring_view key,
        const std::vector<std::wstring>& positionalArgs = {}) const;

    // Connects to Logger's D05 T01 s3 prefix lookup seam.
    [[nodiscard]] LogPrefixLookup MakeLogPrefixLookup() const;

    // Synchronous and off-UI-thread pack discovery for the Preferences Language page (D05 T02 s2).
    [[nodiscard]] PackDiscoveryResult DiscoverLanguagePacks() const;
    [[nodiscard]] std::future<PackDiscoveryResult> DiscoverLanguagePacksAsync() const;

    [[nodiscard]] const std::filesystem::path& ToolLanguageDir() const noexcept { return m_toolLangDir; }
    [[nodiscard]] const std::filesystem::path& CommonLanguageDir() const noexcept { return m_commonLangDir; }
    [[nodiscard]] std::wstring ActiveLanguageCode() const;
    [[nodiscard]] std::wstring ActiveLanguageName() const;
    [[nodiscard]] bool IsRtl() const;
    [[nodiscard]] std::wstring RequestedLanguageCode() const;
    [[nodiscard]] PackErrorKind LastLoadError() const;
    [[nodiscard]] std::wstring LastLoadReason() const;
    [[nodiscard]] std::wstring LastLoadFile() const;
    [[nodiscard]] std::vector<std::wstring> ReportedMissingKeys() const;

private:
    void LogDiagnostic(std::wstring_view msg) const;
    std::wstring RecordMissingKeyLocked(std::wstring_view code, std::wstring_view sec, std::wstring_view key) const;
    [[nodiscard]] const std::wstring* LookupInTable(
        const StringTable& table, const std::wstring& lowerSec, const std::wstring& lowerKey) const;
    [[nodiscard]] size_t CountTranslatedKeys(
        const ParsedLanguagePack& toolPack, const ParsedLanguagePack* commonPack) const;

    ToolDescriptor m_descriptor;
    std::filesystem::path m_toolLangDir;
    std::filesystem::path m_commonLangDir;
    StringTable m_builtinEnglish;
    size_t m_totalBuiltinKeyCount = 0;
    Logger* m_logger = nullptr;
    LocalizationIoHooks m_ioHooks;

    mutable std::mutex m_mutex;
    std::wstring m_activeCode = L"en";
    std::wstring m_activeName = L"English";
    bool m_activeRtl = false;
    ParsedLanguagePack m_activeToolPack;
    ParsedLanguagePack m_activeCommonPack;
    bool m_hasActiveToolPack = false;
    bool m_hasActiveCommonPack = false;

    std::wstring m_requestedCode;
    PackErrorKind m_lastLoadError = PackErrorKind::None;
    std::wstring m_lastLoadReason;
    std::wstring m_lastLoadFile;
    mutable std::unordered_set<std::wstring> m_reportedMissingKeys;
};

}  // namespace rui::fw
