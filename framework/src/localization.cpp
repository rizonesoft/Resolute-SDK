#include "resolute/framework/localization.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cwctype>
#include <fstream>
#include <sstream>

namespace rui::fw {

namespace {

std::wstring ToLowerAscii(std::wstring_view sv) {
    std::wstring out;
    out.reserve(sv.size());
    for (wchar_t ch : sv) {
        if (ch >= L'A' && ch <= L'Z') {
            out.push_back(static_cast<wchar_t>(ch - L'A' + L'a'));
        } else {
            out.push_back(ch);
        }
    }
    return out;
}

bool EqualsIgnoreCaseAscii(std::wstring_view a, std::wstring_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        wchar_t ca = a[i];
        wchar_t cb = b[i];
        if (ca >= L'A' && ca <= L'Z') ca = static_cast<wchar_t>(ca - L'A' + L'a');
        if (cb >= L'A' && cb <= L'Z') cb = static_cast<wchar_t>(cb - L'A' + L'a');
        if (ca != cb) return false;
    }
    return true;
}

std::wstring_view TrimWs(std::wstring_view sv) noexcept {
    size_t start = 0;
    while (start < sv.size() && (sv[start] == L' ' || sv[start] == L'\t' || sv[start] == L'\r' || sv[start] == L'\n')) {
        ++start;
    }
    size_t end = sv.size();
    while (end > start && (sv[end - 1] == L' ' || sv[end - 1] == L'\t' || sv[end - 1] == L'\r' || sv[end - 1] == L'\n')) {
        --end;
    }
    return sv.substr(start, end - start);
}

std::wstring FormatWin32Error(DWORD err) {
    if (err == ERROR_SUCCESS) return {};
    LPWSTR buf = nullptr;
    const DWORD len = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr,
        err,
        0,
        reinterpret_cast<LPWSTR>(&buf),
        0,
        nullptr);
    std::wstring msg;
    if (len > 0 && buf != nullptr) {
        msg.assign(buf, len);
        LocalFree(buf);
        msg = std::wstring(TrimWs(msg));
    }
    if (msg.empty()) {
        msg = L"Windows error " + std::to_wstring(err);
    }
    return msg;
}

constexpr uint64_t kMaxPackFileBytes = 4ULL * 1024ULL * 1024ULL;  // 4 MiB ceiling for .lng packs

bool DefaultReadFileBytes(
    const std::filesystem::path& path,
    std::string& outBytes,
    DWORD& winErr,
    const std::function<void(const std::filesystem::path&)>& onBeforeReadChunk = {}) {
    winErr = ERROR_SUCCESS;
    outBytes.clear();
    HANDLE h = CreateFileW(
        path.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        winErr = GetLastError();
        return false;
    }
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart < 0) {
        winErr = GetLastError();
        CloseHandle(h);
        return false;
    }
    if (static_cast<uint64_t>(sz.QuadPart) > kMaxPackFileBytes) {
        winErr = ERROR_FILE_TOO_LARGE;
        CloseHandle(h);
        return false;
    }
    const size_t total = static_cast<size_t>(sz.QuadPart);
    outBytes.resize(total);
    size_t readTotal = 0;
    while (readTotal < total) {
        if (onBeforeReadChunk) {
            onBeforeReadChunk(path);
        }
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(total - readTotal, 1024 * 1024));
        DWORD got = 0;
        if (!ReadFile(h, outBytes.data() + readTotal, chunk, &got, nullptr)) {
            winErr = GetLastError();
            CloseHandle(h);
            outBytes.clear();
            return false;
        }
        if (got == 0) {
            // Premature EOF (file truncated mid-read): fail closed instead of accepting a partial prefix.
            winErr = ERROR_HANDLE_EOF;
            CloseHandle(h);
            outBytes.clear();
            return false;
        }
        readTotal += got;
    }
    CloseHandle(h);
    return true;
}

// Strict UTF-8 decoder distinguishing truncated multibyte sequence at EOF from invalid encoding.
enum class DecodeStatus { Ok, UnsupportedEncoding, Truncated };

DecodeStatus DecodeStrictUtf8(std::string_view bytes, std::wstring& out) {
    out.clear();
    size_t i = 0;
    const size_t n = bytes.size();
    while (i < n) {
        const uint8_t b0 = static_cast<uint8_t>(bytes[i]);
        if (b0 == 0x00) {
            return DecodeStatus::UnsupportedEncoding;
        }
        if (b0 < 0x80) {
            out.push_back(static_cast<wchar_t>(b0));
            ++i;
            continue;
        }
        uint32_t cp = 0;
        size_t need = 0;
        uint32_t minCp = 0;
        if ((b0 & 0xE0) == 0xC0) {
            cp = b0 & 0x1F;
            need = 1;
            minCp = 0x80;
        } else if ((b0 & 0xF0) == 0xE0) {
            cp = b0 & 0x0F;
            need = 2;
            minCp = 0x800;
        } else if ((b0 & 0xF8) == 0xF0) {
            cp = b0 & 0x07;
            need = 3;
            minCp = 0x10000;
        } else {
            return DecodeStatus::UnsupportedEncoding;
        }
        if (i + need >= n) {
            return DecodeStatus::Truncated;
        }
        for (size_t k = 1; k <= need; ++k) {
            const uint8_t bk = static_cast<uint8_t>(bytes[i + k]);
            if ((bk & 0xC0) != 0x80) {
                return DecodeStatus::UnsupportedEncoding;
            }
            cp = (cp << 6) | (bk & 0x3F);
        }
        if (cp < minCp || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
            return DecodeStatus::UnsupportedEncoding;
        }
        if (cp <= 0xFFFF) {
            out.push_back(static_cast<wchar_t>(cp));
        } else {
            cp -= 0x10000;
            out.push_back(static_cast<wchar_t>(0xD800 + (cp >> 10)));
            out.push_back(static_cast<wchar_t>(0xDC00 + (cp & 0x3FF)));
        }
        i += need + 1;
    }
    return DecodeStatus::Ok;
}

DecodeStatus DecodeStrictUtf16Le(std::string_view bytes, std::wstring& out) {
    out.clear();
    if ((bytes.size() % 2) != 0) {
        return DecodeStatus::Truncated;
    }
    const size_t units = bytes.size() / 2;
    out.reserve(units);
    for (size_t i = 0; i < units; ++i) {
        const uint16_t u = static_cast<uint16_t>(static_cast<uint8_t>(bytes[i * 2])) |
                           (static_cast<uint16_t>(static_cast<uint8_t>(bytes[i * 2 + 1])) << 8);
        if (u == 0x0000) {
            return DecodeStatus::UnsupportedEncoding;
        }
        if (u >= 0xD800 && u <= 0xDBFF) {
            if (i + 1 >= units) {
                return DecodeStatus::Truncated;
            }
            const uint16_t lo = static_cast<uint16_t>(static_cast<uint8_t>(bytes[(i + 1) * 2])) |
                                (static_cast<uint16_t>(static_cast<uint8_t>(bytes[(i + 1) * 2 + 1])) << 8);
            if (lo < 0xDC00 || lo > 0xDFFF) {
                return DecodeStatus::UnsupportedEncoding;
            }
            out.push_back(static_cast<wchar_t>(u));
            out.push_back(static_cast<wchar_t>(lo));
            ++i;
        } else if (u >= 0xDC00 && u <= 0xDFFF) {
            return DecodeStatus::UnsupportedEncoding;
        } else {
            out.push_back(static_cast<wchar_t>(u));
        }
    }
    return DecodeStatus::Ok;
}

StringTable NormalizeStringTable(const StringTable& raw) {
    StringTable out;
    for (const auto& [sec, keys] : raw) {
        auto& dstSec = out[ToLowerAscii(sec)];
        for (const auto& [k, v] : keys) {
            dstSec[ToLowerAscii(k)] = v;
        }
    }
    return out;
}

size_t CountKeysInTable(const StringTable& tbl) {
    size_t count = 0;
    for (const auto& [sec, keys] : tbl) {
        if (sec == L"main" || sec == L"language" || sec == L"translations") {
            continue;
        }
        count += keys.size();
    }
    return count;
}

std::wstring NormalizeLangTag(std::wstring_view tag) {
    std::wstring out;
    out.reserve(tag.size());
    for (wchar_t ch : tag) {
        if (ch == L'_') {
            out.push_back(L'-');
        } else if (ch >= L'A' && ch <= L'Z') {
            out.push_back(static_cast<wchar_t>(ch - L'A' + L'a'));
        } else {
            out.push_back(ch);
        }
    }
    return out;
}

std::wstring PrimarySubtag(std::wstring_view normTag) {
    const size_t dash = normTag.find(L'-');
    return std::wstring(dash == std::wstring_view::npos ? normTag : normTag.substr(0, dash));
}

}  // namespace

bool IsSafeLanguageCode(std::wstring_view code) noexcept {
    if (code.empty() || code.size() > 32) return false;
    for (wchar_t ch : code) {
        const bool ok = (ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') ||
                        (ch >= L'0' && ch <= L'9') || ch == L'-' || ch == L'_';
        if (!ok) return false;
    }
    return true;
}

bool IsRtlLanguageCode(std::wstring_view code) noexcept {
    if (code.empty()) return false;
    std::wstring norm = NormalizeLangTag(code);
    const std::wstring primary = PrimarySubtag(norm);
    static constexpr std::array<std::wstring_view, 11> kRtlPrimaries = {
        L"ar", L"fa", L"he", L"iw", L"ur", L"ps", L"sd", L"yi", L"dv", L"ug", L"syr",
    };
    for (auto rtl : kRtlPrimaries) {
        if (primary == rtl) return true;
    }
    if (norm.find(L"-arab") != std::wstring::npos || norm.find(L"-hebr") != std::wstring::npos) {
        return true;
    }
    return false;
}

std::wstring FormatPackErrorReason(const ParsedLanguagePack& pack) {
    switch (pack.errorKind) {
        case PackErrorKind::None:
            return {};
        case PackErrorKind::UnsupportedEncoding:
            return L"it is not saved in an encoding this tool reads";
        case PackErrorKind::Truncated:
            return L"the file is cut short";
        case PackErrorKind::MissingLanguageSection:
            return L"it has no [Language] section with a Name";
        case PackErrorKind::DuplicateKey:
            return L"the key " + pack.errorKey + L" appears twice, on lines " +
                   std::to_wstring(pack.errorLine1) + L" and " + std::to_wstring(pack.errorLine2);
        case PackErrorKind::Unreadable:
            return L"Windows could not read it: " +
                   (pack.errorDetail.empty() ? FormatWin32Error(pack.winError) : pack.errorDetail);
        case PackErrorKind::Missing:
            return L"the file is missing";
    }
    return L"unknown error";
}

ParsedLanguagePack ParseLanguagePackBytes(std::string_view bytes, const std::filesystem::path& path) {
    ParsedLanguagePack pack;
    pack.path = path;
    pack.fileName = path.filename().wstring();
    pack.code = path.stem().wstring();
    pack.isRtl = IsRtlLanguageCode(pack.code);

    // Detect BOM and decode strictly.
    std::wstring text;
    if (bytes.size() >= 4 &&
        static_cast<uint8_t>(bytes[0]) == 0xFF && static_cast<uint8_t>(bytes[1]) == 0xFE &&
        static_cast<uint8_t>(bytes[2]) == 0x00 && static_cast<uint8_t>(bytes[3]) == 0x00) {
        // UTF-32 LE BOM
        pack.errorKind = PackErrorKind::UnsupportedEncoding;
        pack.errorDetail = FormatPackErrorReason(pack);
        return pack;
    }
    if (bytes.size() >= 4 &&
        static_cast<uint8_t>(bytes[0]) == 0x00 && static_cast<uint8_t>(bytes[1]) == 0x00 &&
        static_cast<uint8_t>(bytes[2]) == 0xFE && static_cast<uint8_t>(bytes[3]) == 0xFF) {
        // UTF-32 BE BOM
        pack.errorKind = PackErrorKind::UnsupportedEncoding;
        pack.errorDetail = FormatPackErrorReason(pack);
        return pack;
    }
    if (bytes.size() >= 2 &&
        static_cast<uint8_t>(bytes[0]) == 0xFE && static_cast<uint8_t>(bytes[1]) == 0xFF) {
        // UTF-16 BE BOM
        pack.errorKind = PackErrorKind::UnsupportedEncoding;
        pack.errorDetail = FormatPackErrorReason(pack);
        return pack;
    }

    DecodeStatus dec = DecodeStatus::Ok;
    if (bytes.size() >= 2 &&
        static_cast<uint8_t>(bytes[0]) == 0xFF && static_cast<uint8_t>(bytes[1]) == 0xFE) {
        dec = DecodeStrictUtf16Le(bytes.substr(2), text);
    } else if (bytes.size() >= 3 &&
               static_cast<uint8_t>(bytes[0]) == 0xEF && static_cast<uint8_t>(bytes[1]) == 0xBB &&
               static_cast<uint8_t>(bytes[2]) == 0xBF) {
        dec = DecodeStrictUtf8(bytes.substr(3), text);
    } else {
        dec = DecodeStrictUtf8(bytes, text);
    }

    if (dec == DecodeStatus::UnsupportedEncoding) {
        pack.errorKind = PackErrorKind::UnsupportedEncoding;
        pack.errorDetail = FormatPackErrorReason(pack);
        return pack;
    }
    if (dec == DecodeStatus::Truncated) {
        pack.errorKind = PackErrorKind::Truncated;
        pack.errorDetail = FormatPackErrorReason(pack);
        return pack;
    }

    // Parse INI-format .lng line by line with whole-pack validation.
    std::wstring currentSection;
    std::unordered_map<std::wstring, std::unordered_map<std::wstring, size_t>> seenLineBySection;
    StringTable parsedSections;
    size_t lineNo = 0;
    size_t pos = 0;
    while (pos <= text.size()) {
        const size_t eol = text.find(L'\n', pos);
        const bool hasNl = (eol != std::wstring::npos);
        const size_t end = hasNl ? eol : text.size();
        std::wstring_view rawLine(text.data() + pos, end - pos);
        if (!rawLine.empty() && rawLine.back() == L'\r') {
            rawLine.remove_suffix(1);
        }
        pos = hasNl ? (eol + 1) : (text.size() + 1);
        ++lineNo;

        const std::wstring_view trimmed = TrimWs(rawLine);
        if (trimmed.empty() || trimmed.front() == L';' || trimmed.front() == L'#') {
            continue;
        }
        if (trimmed.front() == L'[') {
            if (trimmed.back() != L']' || trimmed.size() < 3) {
                pack.errorKind = PackErrorKind::Truncated;
                pack.errorDetail = FormatPackErrorReason(pack);
                return pack;
            }
            currentSection = ToLowerAscii(TrimWs(trimmed.substr(1, trimmed.size() - 2)));
            if (currentSection.empty()) {
                pack.errorKind = PackErrorKind::Truncated;
                pack.errorDetail = FormatPackErrorReason(pack);
                return pack;
            }
            (void)parsedSections[currentSection];
            continue;
        }
        const size_t eq = trimmed.find(L'=');
        if (eq == std::wstring_view::npos) {
            // A non-comment, non-section line without '=' (e.g. cut-off key at EOF) is truncated.
            pack.errorKind = PackErrorKind::Truncated;
            pack.errorDetail = FormatPackErrorReason(pack);
            return pack;
        }
        const std::wstring_view keyView = TrimWs(trimmed.substr(0, eq));
        const std::wstring_view valView = TrimWs(trimmed.substr(eq + 1));
        if (keyView.empty() || currentSection.empty()) {
            pack.errorKind = PackErrorKind::Truncated;
            pack.errorDetail = FormatPackErrorReason(pack);
            return pack;
        }
        const std::wstring lowerKey = ToLowerAscii(keyView);
        auto& seen = seenLineBySection[currentSection];
        if (auto it = seen.find(lowerKey); it != seen.end()) {
            pack.errorKind = PackErrorKind::DuplicateKey;
            pack.errorKey = std::wstring(keyView);
            pack.errorLine1 = it->second;
            pack.errorLine2 = lineNo;
            pack.errorDetail = FormatPackErrorReason(pack);
            return pack;
        }
        seen[lowerKey] = lineNo;
        parsedSections[currentSection][lowerKey] = std::wstring(valView);
        ++pack.keyCount;
    }

    // Validate required [Language] section with non-empty Name.
    auto langIt = parsedSections.find(L"language");
    if (langIt == parsedSections.end()) {
        pack.errorKind = PackErrorKind::MissingLanguageSection;
        pack.errorDetail = FormatPackErrorReason(pack);
        return pack;
    }
    auto nameIt = langIt->second.find(L"name");
    if (nameIt == langIt->second.end() || TrimWs(nameIt->second).empty()) {
        pack.errorKind = PackErrorKind::MissingLanguageSection;
        pack.errorDetail = FormatPackErrorReason(pack);
        return pack;
    }
    pack.name = nameIt->second;
    if (auto codeIt = langIt->second.find(L"code"); codeIt != langIt->second.end()) {
        pack.declaredCode = codeIt->second;
        if (!pack.declaredCode.empty() && !EqualsIgnoreCaseAscii(pack.declaredCode, pack.code)) {
            pack.codeMismatch = true;
        }
    }
    if (auto dirIt = langIt->second.find(L"direction"); dirIt != langIt->second.end()) {
        const std::wstring dirLower = ToLowerAscii(TrimWs(dirIt->second));
        if (dirLower == L"rtl") {
            pack.isRtl = true;
        } else if (dirLower == L"ltr") {
            pack.isRtl = false;
        }
    }

    pack.sections = std::move(parsedSections);
    pack.ok = true;
    pack.errorKind = PackErrorKind::None;
    return pack;
}

ParsedLanguagePack ParseLanguagePackFile(
    const std::filesystem::path& path, const LocalizationIoHooks& ioHooks) {
    std::string bytes;
    DWORD err = ERROR_SUCCESS;
    const bool readOk = ioHooks.readFileBytes
                            ? ioHooks.readFileBytes(path, bytes, err)
                            : DefaultReadFileBytes(path, bytes, err, ioHooks.onBeforeReadChunk);
    if (!readOk) {
        ParsedLanguagePack pack;
        pack.path = path;
        pack.fileName = path.filename().wstring();
        pack.code = path.stem().wstring();
        pack.isRtl = IsRtlLanguageCode(pack.code);
        pack.winError = err;
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
            pack.errorKind = PackErrorKind::Missing;
        } else if (err == ERROR_HANDLE_EOF) {
            pack.errorKind = PackErrorKind::Truncated;
        } else {
            pack.errorKind = PackErrorKind::Unreadable;
            pack.errorDetail = FormatWin32Error(err);
        }
        pack.errorDetail = FormatPackErrorReason(pack);
        return pack;
    }
    return ParseLanguagePackBytes(bytes, path);
}

std::vector<std::wstring> QueryWindowsDisplayLanguages() {
    std::vector<std::wstring> result;
    ULONG numLangs = 0;
    ULONG bufSize = 0;
    if (!GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &numLangs, nullptr, &bufSize) || bufSize == 0) {
        return result;
    }
    std::wstring buf(bufSize, L'\0');
    if (!GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &numLangs, buf.data(), &bufSize)) {
        return result;
    }
    size_t pos = 0;
    while (pos < buf.size() && buf[pos] != L'\0') {
        const size_t end = buf.find(L'\0', pos);
        if (end == std::wstring::npos || end == pos) break;
        result.emplace_back(buf.data() + pos, end - pos);
        pos = end + 1;
    }
    return result;
}

std::wstring MatchWindowsLanguage(
    const std::vector<std::wstring>& windowsLanguages,
    const std::vector<std::wstring>& availableCodes) {
    auto findExact = [&](std::wstring_view targetNorm) -> std::wstring {
        for (const auto& avail : availableCodes) {
            if (NormalizeLangTag(avail) == targetNorm) {
                return avail;
            }
        }
        return {};
    };

    for (const auto& winLang : windowsLanguages) {
        const std::wstring norm = NormalizeLangTag(winLang);
        if (norm.empty()) continue;

        // 1. Exact tag match (e.g. pt-BR -> pt-BR, zh-CN -> zh-CN, de -> de).
        if (auto m = findExact(norm); !m.empty()) return m;

        // 2. Chinese script aliases (zh-Hans* -> zh-CN, zh-Hant* -> zh-TW).
        if (norm.starts_with(L"zh-hans")) {
            if (auto m = findExact(L"zh-cn"); !m.empty()) return m;
        } else if (norm.starts_with(L"zh-hant")) {
            if (auto m = findExact(L"zh-tw"); !m.empty()) return m;
        }

        // 3. Primary subtag fallback (e.g. de-AT -> de, pt-PT -> pt).
        const std::wstring primary = PrimarySubtag(norm);
        if (auto m = findExact(primary); !m.empty()) return m;

        // 4. Legacy AutoIt/ISO aliases: Hebrew (he* -> iw), Norwegian Bokmal/Nynorsk (nb*/nn* -> no).
        if (primary == L"he") {
            if (auto m = findExact(L"iw"); !m.empty()) return m;
        } else if (primary == L"iw") {
            if (auto m = findExact(L"he"); !m.empty()) return m;
        } else if (primary == L"nb" || primary == L"nn") {
            if (auto m = findExact(L"no"); !m.empty()) return m;
        } else if (primary == L"no") {
            if (auto m = findExact(L"nb"); !m.empty()) return m;
        }
    }
    return L"en";
}

StringTable DefaultFrameworkEnglishStrings() {
    StringTable tbl;
    tbl[L"logging"] = {
        {L"prefix_success", L"Success:"},
        {L"prefix_warning", L"Warning:"},
        {L"prefix_error", L"Error:"},
        {L"prefix_finished", L"Finished:"},
        {L"finished", L"Finished"},
        {L"success", L"Success"},
        {L"error", L"Error"},
    };
    tbl[L"messages"] = {
        {L"button_ok", L"OK"},
        {L"button_cancel", L"Cancel"},
        {L"button_close", L"Close"},
        {L"button_retry", L"Retry"},
        {L"button_save", L"Save"},
        {L"button_discard", L"Discard"},
    };
    tbl[L"preferences"] = {
        {L"tab_language", L"Language"},
        {L"group_language", L"Language"},
        {L"label_language_showing", L"%{Program.Name} is showing %1."},
        {L"label_language_message",
         L"Choose a language. This dialog changes at once. The rest of %{Program.Name} changes after it restarts."},
        {L"column_language", L"Language"},
        {L"column_code", L"Code"},
        {L"column_translated", L"Translated"},
        {L"row_windows", L"Use the Windows language (%1)"},
        {L"row_windows_fallback", L"Use the Windows language (English: there is no pack for %1)"},
        {L"row_scanning", L"Looking for language packs..."},
        {L"pack_unusable", L"Cannot be used"},
        {L"pack_unusable_detail", L"%1 cannot be used: %2."},
        {L"pack_english_builtin", L"%1 cannot be used: %2. English is shown from the built-in text."},
        {L"pack_partial_detail", L"%1 of %2 strings are translated. The rest show in English."},
        {L"pack_code_mismatch", L"This pack calls itself %1, but its file is %2. It is used as %2."},
        {L"pack_reason_encoding", L"it is not saved in an encoding this tool reads"},
        {L"pack_reason_truncated", L"the file is cut short"},
        {L"pack_reason_no_language", L"it has no [Language] section with a Name"},
        {L"pack_reason_duplicate", L"the key %1 appears twice, on lines %2 and %3"},
        {L"pack_reason_unreadable", L"Windows could not read it: %1"},
        {L"pack_reason_missing", L"the file is missing"},
        {L"label_language_missing", L"%{Program.Name} is set to %1, but %2 cannot be used: %3."},
        {L"label_language_no_packs", L"No language packs were found in %1."},
        {L"label_language_folder_unreadable", L"The language folder %1 could not be read: %2."},
        {L"label_language_restart", L"%{Program.Name} is still showing %1. It will show %2 after it restarts."},
        {L"button_restart_now", L"&Restart now"},
    };
    return tbl;
}

Localization::Localization(
    ToolDescriptor descriptor,
    std::filesystem::path toolLangDir,
    std::filesystem::path commonLangDir,
    StringTable toolBuiltinEnglish,
    Logger* logger,
    LocalizationIoHooks ioHooks)
    : m_descriptor(std::move(descriptor)),
      m_toolLangDir(std::move(toolLangDir)),
      m_commonLangDir(std::move(commonLangDir)),
      m_logger(logger),
      m_ioHooks(std::move(ioHooks)) {
    m_builtinEnglish = NormalizeStringTable(DefaultFrameworkEnglishStrings());
    StringTable normalizedTool = NormalizeStringTable(toolBuiltinEnglish);
    for (const auto& [sec, keys] : normalizedTool) {
        auto& dst = m_builtinEnglish[sec];
        for (const auto& [k, v] : keys) {
            dst[k] = v;
        }
    }
    m_totalBuiltinKeyCount = CountKeysInTable(m_builtinEnglish);
}

void Localization::LogDiagnostic(std::wstring_view msg) const {
    // Must ALWAYS be called WITHOUT holding m_mutex, because m_logger->Write() invokes
    // m_prefixLookup (which calls Localization::Get() and re-acquires m_mutex).
    if (m_logger && !msg.empty()) {
        (void)m_logger->Write(LogLevel::Warning, msg);
    }
}

std::wstring Localization::RecordMissingKeyLocked(
    std::wstring_view code, std::wstring_view sec, std::wstring_view key) const {
    const std::wstring token =
        ToLowerAscii(code) + L":" + ToLowerAscii(sec) + L"." + ToLowerAscii(key);
    if (m_reportedMissingKeys.insert(token).second) {
        return L"Missing localization key [" + std::wstring(sec) + L"] " + std::wstring(key) +
               L" for language '" + std::wstring(code) + L"'; using fallback.";
    }
    return {};
}

const std::wstring* Localization::LookupInTable(
    const StringTable& table, const std::wstring& lowerSec, const std::wstring& lowerKey) const {
    auto secIt = table.find(lowerSec);
    if (secIt == table.end()) return nullptr;
    auto keyIt = secIt->second.find(lowerKey);
    if (keyIt == secIt->second.end()) return nullptr;
    return &keyIt->second;
}

size_t Localization::CountTranslatedKeys(
    const ParsedLanguagePack& toolPack, const ParsedLanguagePack* commonPack) const {
    size_t translated = 0;
    for (const auto& [sec, keys] : m_builtinEnglish) {
        if (sec == L"main" || sec == L"language" || sec == L"translations") {
            continue;
        }
        for (const auto& [k, _] : keys) {
            if (LookupInTable(toolPack.sections, sec, k) != nullptr ||
                (commonPack != nullptr && commonPack->ok &&
                 LookupInTable(commonPack->sections, sec, k) != nullptr)) {
                ++translated;
            }
        }
    }
    return translated;
}

bool Localization::LoadLanguage(
    std::wstring_view code, PackErrorKind* outError, std::wstring* outReason) {
    const std::wstring targetCode(TrimWs(code));
    if (outError) *outError = PackErrorKind::None;
    if (outReason) outReason->clear();

    const bool isEnglish = targetCode.empty() || EqualsIgnoreCaseAscii(targetCode, L"en");
    if (!isEnglish && !IsSafeLanguageCode(targetCode)) {
        const std::wstring reason = L"invalid language code (must contain only ASCII letters, digits, '-' or '_')";
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_lastLoadError = PackErrorKind::Unreadable;
            m_lastLoadReason = reason;
            m_lastLoadFile = targetCode;
        }
        if (outError) *outError = PackErrorKind::Unreadable;
        if (outReason) *outReason = reason;
        LogDiagnostic(L"Rejected unsafe language code '" + targetCode + L"': " + reason);
        return false;
    }

    const std::wstring fileCode = isEnglish ? L"en" : targetCode;
    const std::filesystem::path toolPackPath = m_toolLangDir / (fileCode + L".lng");
    ParsedLanguagePack parsedTool = ParseLanguagePackFile(toolPackPath, m_ioHooks);

    ParsedLanguagePack parsedCommon;
    bool hasCommon = false;
    std::wstring commonDiag;
    if (!m_commonLangDir.empty()) {
        const std::filesystem::path commonPath = m_commonLangDir / (fileCode + L".lng");
        parsedCommon = ParseLanguagePackFile(commonPath, m_ioHooks);
        if (parsedCommon.ok) {
            hasCommon = true;
        } else if (parsedCommon.errorKind != PackErrorKind::Missing) {
            commonDiag = L"Common language pack '" + parsedCommon.fileName + L"' cannot be used: " +
                         parsedCommon.errorDetail;
        }
    }

    std::wstring toolDiag;
    bool result = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (isEnglish) {
            m_activeCode = L"en";
            m_activeRtl = false;
            if (parsedTool.ok) {
                m_activeName = parsedTool.name;
                m_activeToolPack = std::move(parsedTool);
                m_hasActiveToolPack = true;
                m_lastLoadError = PackErrorKind::None;
                m_lastLoadReason.clear();
                m_lastLoadFile.clear();
            } else {
                m_activeName = L"English";
                m_activeToolPack = ParsedLanguagePack{};
                m_hasActiveToolPack = false;
                if (parsedTool.errorKind != PackErrorKind::Missing) {
                    m_lastLoadError = parsedTool.errorKind;
                    m_lastLoadReason = parsedTool.errorDetail;
                    m_lastLoadFile = parsedTool.fileName;
                    toolDiag = L"Language pack '" + parsedTool.fileName + L"' cannot be used: " +
                               parsedTool.errorDetail + L". Using built-in English.";
                } else {
                    m_lastLoadError = PackErrorKind::None;
                    m_lastLoadReason.clear();
                    m_lastLoadFile.clear();
                }
            }
            if (hasCommon) {
                m_activeCommonPack = std::move(parsedCommon);
                m_hasActiveCommonPack = true;
            } else {
                m_activeCommonPack = ParsedLanguagePack{};
                m_hasActiveCommonPack = false;
            }
            result = true;
        } else if (!parsedTool.ok) {
            // Whole-pack rejection: do NOT swap or mutate active language state.
            m_lastLoadError = parsedTool.errorKind;
            m_lastLoadReason = parsedTool.errorDetail;
            m_lastLoadFile = parsedTool.fileName;
            if (outError) *outError = parsedTool.errorKind;
            if (outReason) *outReason = parsedTool.errorDetail;
            toolDiag = L"Language pack '" + parsedTool.fileName + L"' cannot be used: " + parsedTool.errorDetail;
            result = false;
        } else {
            m_activeCode = parsedTool.code;
            m_activeName = parsedTool.name;
            m_activeRtl = parsedTool.isRtl;
            m_activeToolPack = std::move(parsedTool);
            m_hasActiveToolPack = true;
            if (hasCommon) {
                m_activeCommonPack = std::move(parsedCommon);
                m_hasActiveCommonPack = true;
            } else {
                m_activeCommonPack = ParsedLanguagePack{};
                m_hasActiveCommonPack = false;
            }
            m_lastLoadError = PackErrorKind::None;
            m_lastLoadReason.clear();
            m_lastLoadFile.clear();
            result = true;
        }
    }
    if (!commonDiag.empty()) LogDiagnostic(commonDiag);
    if (!toolDiag.empty()) LogDiagnostic(toolDiag);
    return result;
}

bool Localization::LoadFromSettings(std::wstring_view savedLanguageCode) {
    const std::wstring saved(TrimWs(savedLanguageCode));
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_requestedCode = saved;
    }

    if (!saved.empty()) {
        PackErrorKind err = PackErrorKind::None;
        std::wstring reason;
        if (LoadLanguage(saved, &err, &reason)) {
            return true;
        }
        // Saved pack could not be loaded: fall back to English while preserving the failure reason
        // and the requested saved code (never overwriting Settings.Language).
        const std::wstring failedFile = IsSafeLanguageCode(saved) ? (saved + L".lng") : saved;
        (void)LoadLanguage(L"en");
        std::lock_guard<std::mutex> lock(m_mutex);
        m_requestedCode = saved;
        m_lastLoadError = err;
        m_lastLoadReason = reason;
        m_lastLoadFile = failedFile;
        return false;
    }

    // Empty saved language -> list available .lng filenames (without parsing all packs) and
    // try only the matching Windows preferred language candidate(s) in order.
    std::vector<std::wstring> candidateCodes;
    if (m_ioHooks.listDir) {
        std::vector<std::filesystem::path> allFiles;
        DWORD err = ERROR_SUCCESS;
        if (m_ioHooks.listDir(m_toolLangDir, allFiles, err)) {
            for (const auto& f : allFiles) {
                if (EqualsIgnoreCaseAscii(f.extension().wstring(), L".lng")) {
                    const std::wstring stem = f.stem().wstring();
                    if (IsSafeLanguageCode(stem)) candidateCodes.push_back(stem);
                }
            }
        }
    } else {
        std::error_code ec;
        if (std::filesystem::is_directory(m_toolLangDir, ec) && !ec) {
            std::filesystem::directory_iterator it(m_toolLangDir, ec);
            for (; !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
                std::error_code regEc;
                if (!it->is_regular_file(regEc) || regEc) continue;
                if (EqualsIgnoreCaseAscii(it->path().extension().wstring(), L".lng")) {
                    const std::wstring stem = it->path().stem().wstring();
                    if (IsSafeLanguageCode(stem)) candidateCodes.push_back(stem);
                }
            }
        }
    }

    const std::vector<std::wstring> winLangs =
        m_ioHooks.queryWindowsPreferredLanguages ? m_ioHooks.queryWindowsPreferredLanguages()
                                                 : QueryWindowsDisplayLanguages();
    // Try each matched candidate in order; if a matched pack is damaged, remove it from the
    // candidate list and try the next Windows preference before falling back to English.
    while (!candidateCodes.empty()) {
        const std::wstring matched = MatchWindowsLanguage(winLangs, candidateCodes);
        if (EqualsIgnoreCaseAscii(matched, L"en")) {
            break;
        }
        if (LoadLanguage(matched)) {
            return true;
        }
        candidateCodes.erase(
            std::remove_if(
                candidateCodes.begin(), candidateCodes.end(),
                [&matched](const std::wstring& c) { return EqualsIgnoreCaseAscii(c, matched); }),
            candidateCodes.end());
    }
    (void)LoadLanguage(L"en");
    return true;
}

std::unique_ptr<Localization> Localization::CreatePreview(
    std::wstring_view code, PackErrorKind* outError, std::wstring* outReason) const {
    auto preview = std::make_unique<Localization>(
        m_descriptor, m_toolLangDir, m_commonLangDir, m_builtinEnglish, m_logger, m_ioHooks);
    if (!preview->LoadLanguage(code, outError, outReason)) {
        return nullptr;
    }
    return preview;
}

std::wstring Localization::Get(std::wstring_view section, std::wstring_view key) const {
    const std::wstring lowerSec = ToLowerAscii(TrimWs(section));
    const std::wstring lowerKey = ToLowerAscii(TrimWs(key));

    std::wstring result;
    std::wstring pendingDiag;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_hasActiveToolPack) {
            if (const auto* val = LookupInTable(m_activeToolPack.sections, lowerSec, lowerKey)) {
                return *val;
            }
        }
        if (m_hasActiveCommonPack) {
            if (const auto* val = LookupInTable(m_activeCommonPack.sections, lowerSec, lowerKey)) {
                return *val;
            }
        }
        if (const auto* val = LookupInTable(m_builtinEnglish, lowerSec, lowerKey)) {
            result = *val;
            if (!EqualsIgnoreCaseAscii(m_activeCode, L"en")) {
                pendingDiag = RecordMissingKeyLocked(m_activeCode, section, key);
            }
        } else {
            result = L"[" + std::wstring(section) + L"." + std::wstring(key) + L"]";
            pendingDiag = RecordMissingKeyLocked(m_activeCode, section, key);
        }
    }
    if (!pendingDiag.empty()) {
        LogDiagnostic(pendingDiag);
    }
    return result;
}

std::wstring Localization::Format(
    std::wstring_view section,
    std::wstring_view key,
    const std::vector<std::wstring>& positionalArgs) const {
    std::wstring text = Get(section, key);

    // Replace %{Program.Name}
    const std::wstring progToken = L"%{Program.Name}";
    size_t pos = 0;
    while ((pos = text.find(progToken, pos)) != std::wstring::npos) {
        text.replace(pos, progToken.size(), m_descriptor.displayName);
        pos += m_descriptor.displayName.size();
    }

    // Single-pass replacement for %1..%N so argument text containing "%2" is never re-expanded.
    if (!positionalArgs.empty()) {
        std::wstring out;
        out.reserve(text.size() + 32);
        for (size_t i = 0; i < text.size(); ++i) {
            if (text[i] == L'%' && i + 1 < text.size() && text[i + 1] >= L'1' && text[i + 1] <= L'9') {
                size_t j = i + 1;
                size_t idx = 0;
                while (j < text.size() && text[j] >= L'0' && text[j] <= L'9') {
                    idx = idx * 10 + static_cast<size_t>(text[j] - L'0');
                    ++j;
                }
                if (idx >= 1 && idx <= positionalArgs.size()) {
                    out.append(positionalArgs[idx - 1]);
                    i = j - 1;
                    continue;
                }
            }
            out.push_back(text[i]);
        }
        return out;
    }
    return text;
}

std::wstring Localization::GetQuiet(std::wstring_view section, std::wstring_view key) const {
    const std::wstring lowerSec = ToLowerAscii(TrimWs(section));
    const std::wstring lowerKey = ToLowerAscii(TrimWs(key));

    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_hasActiveToolPack) {
        if (const auto* val = LookupInTable(m_activeToolPack.sections, lowerSec, lowerKey)) {
            return *val;
        }
    }
    if (m_hasActiveCommonPack) {
        if (const auto* val = LookupInTable(m_activeCommonPack.sections, lowerSec, lowerKey)) {
            return *val;
        }
    }
    if (const auto* val = LookupInTable(m_builtinEnglish, lowerSec, lowerKey)) {
        return *val;
    }
    return L"[" + std::wstring(section) + L"." + std::wstring(key) + L"]";
}

LogPrefixLookup Localization::MakeLogPrefixLookup() const {
    return [this](LogLevel level) -> std::wstring {
        // Use GetQuiet so formatting a log line inside Logger::m_mutex never re-enters Logger::Write.
        switch (level) {
            case LogLevel::Success:
                return GetQuiet(L"Logging", L"Prefix_Success");
            case LogLevel::Warning:
                return GetQuiet(L"Logging", L"Prefix_Warning");
            case LogLevel::Error:
                return GetQuiet(L"Logging", L"Prefix_Error");
            case LogLevel::Finished:
                return GetQuiet(L"Logging", L"Prefix_Finished");
            case LogLevel::Information:
                return {};
        }
        return {};
    };
}

PackDiscoveryResult Localization::DiscoverLanguagePacks() const {
    PackDiscoveryResult res;
    res.folderPath = m_toolLangDir;

    std::vector<std::filesystem::path> lngFiles;
    DWORD listErr = ERROR_SUCCESS;
    bool listOk = true;
    if (m_ioHooks.listDir) {
        std::vector<std::filesystem::path> allFiles;
        listOk = m_ioHooks.listDir(m_toolLangDir, allFiles, listErr);
        if (listOk) {
            for (const auto& f : allFiles) {
                if (EqualsIgnoreCaseAscii(f.extension().wstring(), L".lng")) {
                    lngFiles.push_back(f);
                }
            }
        }
    } else {
        std::error_code ec;
        const bool exists = std::filesystem::exists(m_toolLangDir, ec);
        if (ec) {
            listOk = false;
            listErr = static_cast<DWORD>(ec.value());
        } else if (!exists) {
            res.folderStatus = PackFolderStatus::Missing;
        } else {
            const bool isDir = std::filesystem::is_directory(m_toolLangDir, ec);
            if (ec) {
                listOk = false;
                listErr = static_cast<DWORD>(ec.value());
            } else if (!isDir) {
                listOk = false;
                listErr = ERROR_DIRECTORY;
            } else {
                std::filesystem::directory_iterator it(m_toolLangDir, ec);
                if (ec) {
                    listOk = false;
                    listErr = static_cast<DWORD>(ec.value());
                } else {
                    for (; !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
                        std::error_code regEc;
                        if (!it->is_regular_file(regEc) || regEc) continue;
                        if (EqualsIgnoreCaseAscii(it->path().extension().wstring(), L".lng")) {
                            lngFiles.push_back(it->path());
                        }
                    }
                    if (ec) {
                        listOk = false;
                        listErr = static_cast<DWORD>(ec.value());
                    }
                }
            }
        }
    }

    if (!listOk) {
        if (listErr == ERROR_FILE_NOT_FOUND || listErr == ERROR_PATH_NOT_FOUND) {
            res.folderStatus = PackFolderStatus::Missing;
        } else {
            res.folderStatus = PackFolderStatus::Unreadable;
            res.folderWinError = listErr;
            res.folderErrorReason = FormatWin32Error(listErr);
        }
    } else if (res.folderStatus == PackFolderStatus::Ok && lngFiles.empty()) {
        res.folderStatus = PackFolderStatus::Empty;
    }

    bool sawEnglish = false;
    for (const auto& file : lngFiles) {
        ParsedLanguagePack parsed = ParseLanguagePackFile(file, m_ioHooks);
        const bool isEnglish = EqualsIgnoreCaseAscii(parsed.code, L"en");
        if (isEnglish) {
            sawEnglish = true;
        }

        PackInfo info;
        info.code = parsed.code;
        info.fileName = parsed.fileName;
        info.path = parsed.path;
        info.declaredCode = parsed.declaredCode;
        info.codeMismatch = parsed.codeMismatch;
        info.isRtl = parsed.isRtl;
        info.totalKeyCount = m_totalBuiltinKeyCount;

        if (parsed.ok) {
            info.name = parsed.name;
            info.usable = true;
            if (isEnglish) {
                info.translatedCount = m_totalBuiltinKeyCount;
                info.translatedPercent = 100u;
            } else {
                ParsedLanguagePack commonPack;
                const ParsedLanguagePack* commonPtr = nullptr;
                if (!m_commonLangDir.empty()) {
                    commonPack = ParseLanguagePackFile(m_commonLangDir / (parsed.code + L".lng"), m_ioHooks);
                    if (commonPack.ok) {
                        commonPtr = &commonPack;
                    }
                }
                info.translatedCount = CountTranslatedKeys(parsed, commonPtr);
                info.translatedPercent = (m_totalBuiltinKeyCount == 0)
                                             ? 100u
                                             : static_cast<unsigned>((info.translatedCount * 100u) / m_totalBuiltinKeyCount);
            }
        } else if (isEnglish) {
            // English is always offered and usable from built-in text even when en.lng is damaged,
            // retaining en.lng's error metadata for the detail line (Pack_English_Builtin).
            info.code = L"en";
            info.name = L"English";
            info.usable = true;
            info.isBuiltinEnglishFallback = true;
            info.errorKind = parsed.errorKind;
            info.errorKey = parsed.errorKey;
            info.errorLine1 = parsed.errorLine1;
            info.errorLine2 = parsed.errorLine2;
            info.winError = parsed.winError;
            info.errorDetail = parsed.errorDetail;
            info.translatedCount = m_totalBuiltinKeyCount;
            info.translatedPercent = 100u;
        } else {
            info.name = parsed.fileName;
            info.usable = false;
            info.errorKind = parsed.errorKind;
            info.errorKey = parsed.errorKey;
            info.errorLine1 = parsed.errorLine1;
            info.errorLine2 = parsed.errorLine2;
            info.winError = parsed.winError;
            info.errorDetail = parsed.errorDetail;
            info.translatedCount = 0;
            info.translatedPercent = 0;
        }
        res.packs.push_back(std::move(info));
    }

    if (!sawEnglish) {
        PackInfo en;
        en.code = L"en";
        en.fileName = L"en.lng";
        en.path = m_toolLangDir / L"en.lng";
        en.name = L"English";
        en.declaredCode = L"en";
        en.isRtl = false;
        en.usable = true;
        en.isBuiltinEnglishFallback = true;
        en.translatedCount = m_totalBuiltinKeyCount;
        en.totalKeyCount = m_totalBuiltinKeyCount;
        en.translatedPercent = 100u;
        res.packs.push_back(std::move(en));
    }

    // Sort by code ASCII case-insensitively so row order is identical in every language.
    std::sort(res.packs.begin(), res.packs.end(), [](const PackInfo& a, const PackInfo& b) {
        const std::wstring la = ToLowerAscii(a.code);
        const std::wstring lb = ToLowerAscii(b.code);
        if (la != lb) return la < lb;
        return a.code < b.code;
    });
    return res;
}

std::future<PackDiscoveryResult> Localization::DiscoverLanguagePacksAsync() const {
    // Capture immutable configuration + hooks by value so the background scan cannot race with
    // active-language state or outlive a temporary caller.
    ToolDescriptor desc = m_descriptor;
    std::filesystem::path toolDir = m_toolLangDir;
    std::filesystem::path commonDir = m_commonLangDir;
    StringTable builtin = m_builtinEnglish;
    LocalizationIoHooks hooks = m_ioHooks;
    return std::async(
        std::launch::async,
        [desc = std::move(desc),
         toolDir = std::move(toolDir),
         commonDir = std::move(commonDir),
         builtin = std::move(builtin),
         hooks = std::move(hooks)]() {
            Localization scanner(desc, toolDir, commonDir, builtin, nullptr, hooks);
            return scanner.DiscoverLanguagePacks();
        });
}

std::wstring Localization::ActiveLanguageCode() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_activeCode;
}

std::wstring Localization::ActiveLanguageName() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_activeName;
}

bool Localization::IsRtl() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_activeRtl;
}

std::wstring Localization::RequestedLanguageCode() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_requestedCode;
}

PackErrorKind Localization::LastLoadError() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_lastLoadError;
}

std::wstring Localization::LastLoadReason() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_lastLoadReason;
}

std::wstring Localization::LastLoadFile() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_lastLoadFile;
}

std::vector<std::wstring> Localization::ReportedMissingKeys() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<std::wstring> out(m_reportedMissingKeys.begin(), m_reportedMissingKeys.end());
    std::sort(out.begin(), out.end());
    return out;
}

}  // namespace rui::fw
