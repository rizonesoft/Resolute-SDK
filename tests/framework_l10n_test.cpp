#include <catch2/catch_test_macros.hpp>

#include <resolute/framework/app.h>
#include <resolute/framework/localization.h>
#include <resolute/framework/logging.h>
#include <resolute/framework/settings.h>

#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

class ScopedTempDir {
public:
    ScopedTempDir() {
        static std::atomic<uint64_t> seq{1};
        const auto base = fs::temp_directory_path();
        const auto name = L"resolute_l10n_test_" + std::to_wstring(GetCurrentProcessId()) + L"_" +
                          std::to_wstring(seq.fetch_add(1, std::memory_order_relaxed));
        m_path = base / name;
        fs::remove_all(m_path);
        fs::create_directories(m_path);
    }
    ~ScopedTempDir() {
        std::error_code ec;
        fs::remove_all(m_path, ec);
    }
    const fs::path& Path() const { return m_path; }

private:
    fs::path m_path;
};

rui::fw::ToolDescriptor MakeTool(std::wstring shortName = L"SampleTool") {
    return rui::fw::ToolDescriptor{
        .displayName = L"Sample Tool",
        .shortName = std::move(shortName),
        .version = L"1.0.0",
        .productUrl = L"https://rizonesoft.com/downloads/sample-tool/",
        .updateShortName = L"sampletool",
        .iconId = L"wrench",
        .purpose = L"Test localization",
        .minWindowsVersion = rui::fw::WindowsVersion{10, 0, 0},
    };
}

void WriteBytes(const fs::path& p, const std::string& bytes) {
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

void WriteUtf8File(const fs::path& p, const std::string& utf8, bool withBom = false) {
    std::string data;
    if (withBom) {
        data.append("\xEF\xBB\xBF", 3);
    }
    data.append(utf8);
    WriteBytes(p, data);
}

void WriteUtf16LeBomFile(const fs::path& p, std::wstring_view text) {
    std::string data;
    data.reserve(2 + text.size() * 2);
    data.push_back(static_cast<char>(0xFF));
    data.push_back(static_cast<char>(0xFE));
    for (wchar_t ch : text) {
        const uint16_t u = static_cast<uint16_t>(ch);
        data.push_back(static_cast<char>(u & 0xFFu));
        data.push_back(static_cast<char>((u >> 8) & 0xFFu));
    }
    WriteBytes(p, data);
}

}  // namespace

TEST_CASE("Framework l10n: UTF-16 LE BOM, UTF-8, non-Latin text, and 35-pack Firemin corpus", "[framework]") {
    ScopedTempDir tmp;
    const auto langDir = tmp.Path() / L"Language";

    // UTF-16 LE BOM Arabic pack (RTL)
    WriteUtf16LeBomFile(
        langDir / L"ar.lng",
        L";~ Rizonesoft Language File\r\n"
        L"[Main]\r\nProduct = SampleTool\r\nVersion = 12\r\n"
        L"[Language]\r\nName = \x0627\x0644\x0639\x0631\x0628\x064A\x0629 - Arabic\r\nCode = ar\r\n"
        L"[About]\r\nWindow_Title = \x062D\x0648\x0644 %{Program.Name}\r\n");

    // UTF-8 (no BOM) German pack
    WriteUtf8File(
        langDir / L"de.lng",
        ";~ German pack\n"
        "[Language]\n"
        "Name = Deutsch - German\n"
        "Code = de\n"
        "[About]\n"
        "Window_Title = \xC3\x9C" "ber %{Program.Name}\n"
        "[Logging]\n"
        "Prefix_Error = Fehler:\n",
        false);

    // UTF-8 with BOM Chinese pack
    WriteUtf8File(
        langDir / L"zh-CN.lng",
        "[Language]\r\n"
        "Name = \xE7\xAE\x80\xE4\xBD\x93\xE4\xB8\xAD\xE6\x96\x87 - Chinese (Simplified)\r\n"
        "Code = zh-CN\r\n"
        "[About]\r\n"
        "Window_Title = \xE5\x85\xB3\xE4\xBA\x8E %{Program.Name}\r\n",
        true);

    rui::fw::Localization loc(MakeTool(), langDir);
    REQUIRE(loc.LoadLanguage(L"ar"));
    REQUIRE(loc.ActiveLanguageCode() == L"ar");
    REQUIRE(loc.IsRtl());
    REQUIRE(loc.Format(L"About", L"Window_Title") == L"\x062D\x0648\x0644 Sample Tool");

    REQUIRE(loc.LoadLanguage(L"de"));
    REQUIRE(loc.ActiveLanguageCode() == L"de");
    REQUIRE_FALSE(loc.IsRtl());
    REQUIRE(loc.Format(L"About", L"Window_Title") == L"\x00DC" L"ber Sample Tool");
    auto prefixFn = loc.MakeLogPrefixLookup();
    REQUIRE(prefixFn(rui::fw::LogLevel::Error) == L"Fehler:");

    REQUIRE(loc.LoadLanguage(L"zh-CN"));
    REQUIRE(loc.ActiveLanguageCode() == L"zh-CN");
    REQUIRE_FALSE(loc.IsRtl());
    REQUIRE(loc.Format(L"About", L"Window_Title") == L"\x5173\x4E8E Sample Tool");

    // Verify committed UTF-16 LE BOM and UTF-8 .lng fixtures under tests/fixtures/framework/.
    const fs::path fixtureDir = fs::path(RESOLUTE_SOURCE_ROOT) / L"tests" / L"fixtures" / L"framework";
    const fs::path utf16Fixture = fixtureDir / L"l10n_utf16le_bom.lng";
    const fs::path utf8Fixture = fixtureDir / L"l10n_utf8.lng";
    REQUIRE(fs::is_regular_file(utf16Fixture));
    REQUIRE(fs::is_regular_file(utf8Fixture));
    {
        std::ifstream f16(utf16Fixture, std::ios::binary);
        char bom[2]{};
        f16.read(bom, 2);
        REQUIRE(static_cast<unsigned char>(bom[0]) == 0xFF);
        REQUIRE(static_cast<unsigned char>(bom[1]) == 0xFE);
    }
    const auto parsedUtf16 = rui::fw::ParseLanguagePackFile(utf16Fixture);
    REQUIRE(parsedUtf16.ok);
    REQUIRE(parsedUtf16.keyCount == 5);
    REQUIRE(parsedUtf16.name == L"\x0420\x0443\x0441\x0441\x043A\x0438\x0439 (UTF-16)");
    REQUIRE(parsedUtf16.sections.at(L"main").at(L"title") == L"\x041F\x0430\x0440\x0430\x043C\x0435\x0442\x0440\x044B");
    REQUIRE(parsedUtf16.sections.at(L"main").at(L"cjk") == L"\x8A2D\x5B9A");
    REQUIRE(parsedUtf16.sections.at(L"main").at(L"arabic") == L"\x0627\x0644\x0625\x0639\x062F\x0627\x062F\x0627\x062A");

    const auto parsedUtf8 = rui::fw::ParseLanguagePackFile(utf8Fixture);
    REQUIRE(parsedUtf8.ok);
    REQUIRE(parsedUtf8.keyCount == 5);
    REQUIRE(parsedUtf8.name == L"\x65E5\x672C\x8A9E (UTF-8)");
    REQUIRE(parsedUtf8.sections.at(L"main").at(L"title") == L"\x8A2D\x5B9A");
    REQUIRE(parsedUtf8.sections.at(L"main").at(L"cyrillic") == L"\x041F\x0430\x0440\x0430\x043C\x0435\x0442\x0440\x044B");
    REQUIRE(parsedUtf8.sections.at(L"main").at(L"arabic") == L"\x0627\x0644\x0625\x0639\x062F\x0627\x062F\x0627\x062A");

    // Verify all 35 unchanged Firemin packs when Resolute-Classic is checked out beside the SDK.
    const fs::path fireminCorpus =
        fs::path(RESOLUTE_SOURCE_ROOT).parent_path() / L"Resolute-Classic" / L"Resolute" / L"Language" / L"Firemin";
    std::error_code ec;
    if (fs::is_directory(fireminCorpus, ec) && !ec) {
        size_t loadedCount = 0;
        for (const auto& entry : fs::directory_iterator(fireminCorpus)) {
            if (!entry.is_regular_file()) continue;
            if (entry.path().extension() != L".lng") continue;
            const auto parsed = rui::fw::ParseLanguagePackFile(entry.path());
            INFO("Pack: " << entry.path().filename().string());
            REQUIRE(parsed.ok);
            REQUIRE(parsed.keyCount >= 136);
            REQUIRE(parsed.keyCount <= 138);
            REQUIRE_FALSE(parsed.name.empty());
            ++loadedCount;
        }
        REQUIRE(loadedCount == 35);

        rui::fw::Localization corpusLoc(MakeTool(L"Firemin"), fireminCorpus);
        REQUIRE(corpusLoc.LoadLanguage(L"ar"));
        REQUIRE(corpusLoc.IsRtl());
        REQUIRE(corpusLoc.Get(L"About", L"Window_Title") == L"\x062D\x0648\x0644 %{Program.Name}");
        REQUIRE(corpusLoc.LoadLanguage(L"de"));
        REQUIRE_FALSE(corpusLoc.IsRtl());
        REQUIRE_FALSE(corpusLoc.Get(L"About", L"Window_Title").empty());
    }
}

TEST_CASE("Framework l10n: whole-pack rejection on every malformed-pack class retains prior language", "[framework]") {
    ScopedTempDir tmp;
    const auto langDir = tmp.Path() / L"Language";

    // Good German baseline pack.
    WriteUtf8File(
        langDir / L"de.lng",
        "[Language]\nName = Deutsch - German\nCode = de\n[Custom]\nGreeting = Hallo\n");

    // 1. Unsupported encoding: UTF-16 BE BOM.
    WriteBytes(langDir / L"bad_be.lng", std::string("\xFE\xFF\x00[", 4));

    // 2. Unsupported encoding: invalid UTF-8 byte sequence.
    WriteBytes(langDir / L"bad_utf8.lng", "[Language]\nName = Bad \xFF\xFE\n");

    // 3. Truncated: odd byte count after UTF-16 LE BOM.
    WriteBytes(langDir / L"trunc_u16.lng", std::string("\xFF\xFE[\x00L", 5));

    // 4. Truncated: unclosed section header.
    WriteUtf8File(langDir / L"trunc_sec.lng", "[Language]\nName = Ok\n[BrokenSection\n");

    // 5. Missing [Language] section / empty Name.
    WriteUtf8File(langDir / L"no_lang.lng", "[Custom]\nGreeting = Bonjour\n");
    WriteUtf8File(langDir / L"empty_name.lng", "[Language]\nName =   \nCode = empty_name\n");

    // 6. Duplicate key in one section (lines 5 and 7).
    WriteUtf8File(
        langDir / L"dup.lng",
        "[Language]\n"
        "Name = DupPack\n"
        "Code = dup\n"
        "[Custom]\n"
        "Greeting = First\n"
        "Other = Mid\n"
        "Greeting = Second\n");

    rui::fw::SettingsResolution logRes;
    logRes.ok = true;
    logRes.mode = rui::fw::SettingsMode::Portable;
    logRes.dataDir = tmp.Path();
    rui::fw::Logger logger(MakeTool(), logRes);
    REQUIRE(logger.Open());

    rui::fw::Localization loc(MakeTool(), langDir, {}, {}, &logger);
    REQUIRE(loc.LoadLanguage(L"de"));
    REQUIRE(loc.Get(L"Custom", L"Greeting") == L"Hallo");

    auto expectRejected = [&](std::wstring_view code, rui::fw::PackErrorKind expectedKind) {
        rui::fw::PackErrorKind err = rui::fw::PackErrorKind::None;
        std::wstring reason;
        REQUIRE_FALSE(loc.LoadLanguage(code, &err, &reason));
        REQUIRE(err == expectedKind);
        REQUIRE_FALSE(reason.empty());
        // Active language MUST stay German (whole-pack rejection, never partial swap).
        REQUIRE(loc.ActiveLanguageCode() == L"de");
        REQUIRE(loc.Get(L"Custom", L"Greeting") == L"Hallo");
    };

    expectRejected(L"bad_be", rui::fw::PackErrorKind::UnsupportedEncoding);
    expectRejected(L"bad_utf8", rui::fw::PackErrorKind::UnsupportedEncoding);
    expectRejected(L"trunc_u16", rui::fw::PackErrorKind::Truncated);
    expectRejected(L"trunc_sec", rui::fw::PackErrorKind::Truncated);
    expectRejected(L"no_lang", rui::fw::PackErrorKind::MissingLanguageSection);
    expectRejected(L"empty_name", rui::fw::PackErrorKind::MissingLanguageSection);
    expectRejected(L"missing_pack", rui::fw::PackErrorKind::Missing);

    // Path traversal / rooted language codes MUST be rejected before touching the filesystem.
    WriteUtf8File(tmp.Path() / L"Other" / L"de.lng", "[Language]\nName = Escaped\nCode = de\n");
    expectRejected(L"..\\Other\\de", rui::fw::PackErrorKind::Unreadable);
    expectRejected(L"\\\\server\\share\\de", rui::fw::PackErrorKind::Unreadable);

    // Oversized pack (> 4 MiB) MUST fail closed before allocation.
    const auto hugePath = langDir / L"huge.lng";
    {
        std::ofstream hugeOut(hugePath, std::ios::binary | std::ios::trunc);
        std::string chunk(1024 * 1024, 'A');
        for (int i = 0; i < 5; ++i) hugeOut.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
    }
    const auto hugeParsed = rui::fw::ParseLanguagePackFile(hugePath);
    REQUIRE_FALSE(hugeParsed.ok);
    REQUIRE(hugeParsed.errorKind == rui::fw::PackErrorKind::Unreadable);
    REQUIRE(hugeParsed.winError == ERROR_FILE_TOO_LARGE);

    // Real-file premature EOF: truncate an open .lng file after GetFileSizeEx to a syntactically
    // valid prefix so DefaultReadFileBytes hits got == 0 before reaching total bytes.
    const fs::path shrinkPath = langDir / L"shrink.lng";
    const std::string validPrefix = "[Language]\nName=Short\nCode=sh\n";
    WriteUtf8File(shrinkPath, validPrefix + "[Main]\nExtra=TrailingDataThatGetsTruncatedMidRead\n");
    bool didTruncate = false;
    rui::fw::LocalizationIoHooks shrinkHooks;
    shrinkHooks.onBeforeReadChunk = [&](const fs::path& p) {
        if (didTruncate) return;
        didTruncate = true;
        HANDLE hw = CreateFileW(
            p.c_str(),
            GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL,
            nullptr);
        REQUIRE(hw != INVALID_HANDLE_VALUE);
        LARGE_INTEGER pos{};
        pos.QuadPart = static_cast<LONGLONG>(validPrefix.size());
        REQUIRE(SetFilePointerEx(hw, pos, nullptr, FILE_BEGIN) != 0);
        REQUIRE(SetEndOfFile(hw) != 0);
        CloseHandle(hw);
    };
    const auto prematureEof = rui::fw::ParseLanguagePackFile(shrinkPath, shrinkHooks);
    REQUIRE(didTruncate);
    REQUIRE_FALSE(prematureEof.ok);
    REQUIRE(prematureEof.errorKind == rui::fw::PackErrorKind::Truncated);
    REQUIRE(prematureEof.winError == ERROR_HANDLE_EOF);

    // Duplicate key must report exact key and both line numbers (5 and 7).
    const auto dupParsed = rui::fw::ParseLanguagePackFile(langDir / L"dup.lng");
    REQUIRE_FALSE(dupParsed.ok);
    REQUIRE(dupParsed.errorKind == rui::fw::PackErrorKind::DuplicateKey);
    REQUIRE(dupParsed.errorKey == L"Greeting");
    REQUIRE(dupParsed.errorLine1 == 5);
    REQUIRE(dupParsed.errorLine2 == 7);
    expectRejected(L"dup", rui::fw::PackErrorKind::DuplicateKey);

    // Windows read failure via IO hook -> Unreadable with winError.
    rui::fw::LocalizationIoHooks failReadHooks;
    failReadHooks.readFileBytes = [](const fs::path&, std::string&, DWORD& winErr) -> bool {
        winErr = ERROR_ACCESS_DENIED;
        return false;
    };
    const auto unreadable = rui::fw::ParseLanguagePackFile(langDir / L"de.lng", failReadHooks);
    REQUIRE_FALSE(unreadable.ok);
    REQUIRE(unreadable.errorKind == rui::fw::PackErrorKind::Unreadable);
    REQUIRE(unreadable.winError == ERROR_ACCESS_DENIED);

    // Verify diagnostic warnings were logged.
    REQUIRE(logger.Entries().size() >= 8);
    logger.Close();
}

TEST_CASE("Framework l10n: three-tier lookup precedence, per-key once-only missing diagnostics, and dual contexts",
          "[framework]") {
    ScopedTempDir tmp;
    const auto toolLangDir = tmp.Path() / L"Language" / L"SampleTool";
    const auto commonLangDir = tmp.Path() / L"Language" / L"ReBar";

    WriteUtf8File(
        toolLangDir / L"de.lng",
        "[Language]\nName = Deutsch - German\nCode = de\n"
        "[Custom]\nSharedKey = ToolGerman\nToolOnly = Werkzeug\n");
    WriteUtf8File(
        commonLangDir / L"de.lng",
        "[Language]\nName = Deutsch - German\nCode = de\n"
        "[Custom]\nSharedKey = CommonGerman\nCommonOnly = Allgemein\n");
    WriteUtf8File(
        toolLangDir / L"fr.lng",
        "[Language]\nName = Fran\xC3\xA7" "ais - French\nCode = fr\n"
        "[Custom]\nSharedKey = ToolFrench\n");

    rui::fw::StringTable builtin;
    builtin[L"Custom"][L"SharedKey"] = L"EnglishShared";
    builtin[L"Custom"][L"CommonOnly"] = L"EnglishCommon";
    builtin[L"Custom"][L"EnglishOnlyA"] = L"FallbackA";
    builtin[L"Custom"][L"EnglishOnlyB"] = L"FallbackB";

    rui::fw::SettingsResolution logRes;
    logRes.ok = true;
    logRes.mode = rui::fw::SettingsMode::Portable;
    logRes.dataDir = tmp.Path();
    rui::fw::Logger logger(MakeTool(), logRes);
    REQUIRE(logger.Open());

    rui::fw::Localization appLoc(MakeTool(), toolLangDir, commonLangDir, builtin, &logger);
    REQUIRE(appLoc.LoadLanguage(L"de"));

    // Tier 1 beats Tier 2 on colliding key.
    REQUIRE(appLoc.Get(L"Custom", L"SharedKey") == L"ToolGerman");
    // Tier 1 unique key.
    REQUIRE(appLoc.Get(L"Custom", L"ToolOnly") == L"Werkzeug");
    // Tier 2 common-only key.
    REQUIRE(appLoc.Get(L"Custom", L"CommonOnly") == L"Allgemein");
    // Tier 3 built-in English fallbacks logged once per key, never duplicated on repeat lookup.
    REQUIRE(appLoc.Get(L"Custom", L"EnglishOnlyA") == L"FallbackA");
    REQUIRE(appLoc.Get(L"Custom", L"EnglishOnlyA") == L"FallbackA");
    REQUIRE(appLoc.Get(L"Custom", L"EnglishOnlyB") == L"FallbackB");
    REQUIRE(appLoc.Get(L"Custom", L"UnknownKey") == L"[Custom.UnknownKey]");
    REQUIRE(appLoc.Get(L"Custom", L"UnknownKey") == L"[Custom.UnknownKey]");

    const auto missing = appLoc.ReportedMissingKeys();
    REQUIRE(missing.size() == 3);
    REQUIRE(logger.Entries().size() == 3);

    // Independent preview context: simultaneous lookup in de and fr, discard leaves appLoc untouched.
    {
        auto preview = appLoc.CreatePreview(L"fr");
        REQUIRE(preview != nullptr);
        REQUIRE(preview->Get(L"Custom", L"SharedKey") == L"ToolFrench");
        REQUIRE(appLoc.Get(L"Custom", L"SharedKey") == L"ToolGerman");
    }
    REQUIRE(appLoc.ActiveLanguageCode() == L"de");
    REQUIRE(appLoc.Get(L"Custom", L"SharedKey") == L"ToolGerman");

    // Pack turns invalid between discovery and preview -> CreatePreview refuses with reason and appLoc stays usable.
    WriteUtf8File(toolLangDir / L"fr.lng", "[BrokenHeader\n");
    rui::fw::PackErrorKind previewErr = rui::fw::PackErrorKind::None;
    std::wstring previewReason;
    auto badPreview = appLoc.CreatePreview(L"fr", &previewErr, &previewReason);
    REQUIRE(badPreview == nullptr);
    REQUIRE(previewErr == rui::fw::PackErrorKind::Truncated);
    REQUIRE_FALSE(previewReason.empty());
    REQUIRE(appLoc.Get(L"Custom", L"SharedKey") == L"ToolGerman");
    logger.Close();
}

TEST_CASE("Framework l10n: discovery metadata, rounded-down percent, damaged en.lng, folder errors, and async scan",
          "[framework]") {
    ScopedTempDir tmp;
    const auto toolLangDir = tmp.Path() / L"Language" / L"SampleTool";
    const auto commonLangDir = tmp.Path() / L"Language" / L"ReBar";

    // Build a small deterministic builtin set: 3 keys total (plus framework defaults -> compute dynamically).
    rui::fw::StringTable builtin;
    builtin[L"Custom"][L"K1"] = L"One";
    builtin[L"Custom"][L"K2"] = L"Two";
    builtin[L"Custom"][L"K3"] = L"Three";

    // Partial German pack with code mismatch (calls itself "de-DE" in file "de.lng").
    WriteUtf8File(
        toolLangDir / L"de.lng",
        "[Language]\nName = Deutsch - German\nCode = de-DE\n[Custom]\nK1 = Eins\n");
    WriteUtf8File(
        commonLangDir / L"de.lng",
        "[Language]\nName = Deutsch - German\nCode = de\n[Custom]\nK2 = Zwei\n");
    // RTL Hebrew pack (iw.lng).
    WriteUtf8File(
        toolLangDir / L"iw.lng",
        "[Language]\nName = Hebrew\nCode = iw\n[Custom]\nK1 = Echad\n");
    // Damaged en.lng (truncated).
    WriteUtf8File(toolLangDir / L"en.lng", "[Language\n");
    // Unusable corrupted pack.
    WriteUtf8File(toolLangDir / L"zz.lng", "[Custom]\nNoLang = 1\n");

    rui::fw::Localization loc(MakeTool(), toolLangDir, commonLangDir, builtin);
    const auto disc = loc.DiscoverLanguagePacks();
    REQUIRE(disc.folderStatus == rui::fw::PackFolderStatus::Ok);
    // Sorted by code: de, en, iw, zz.
    REQUIRE(disc.packs.size() == 4);
    REQUIRE(disc.packs[0].code == L"de");
    REQUIRE(disc.packs[0].usable);
    REQUIRE(disc.packs[0].codeMismatch);
    REQUIRE(disc.packs[0].declaredCode == L"de-DE");
    REQUIRE(disc.packs[0].translatedCount == 2);  // K1 from tool + K2 from common
    REQUIRE(disc.packs[0].translatedPercent == static_cast<unsigned>((2u * 100u) / disc.packs[0].totalKeyCount));
    REQUIRE_FALSE(disc.packs[0].isRtl);

    // Exactly one usable English row even though en.lng is damaged, retaining error metadata.
    REQUIRE(disc.packs[1].code == L"en");
    REQUIRE(disc.packs[1].usable);
    REQUIRE(disc.packs[1].isBuiltinEnglishFallback);
    REQUIRE(disc.packs[1].translatedPercent == 100u);
    REQUIRE(disc.packs[1].errorKind == rui::fw::PackErrorKind::Truncated);

    // Hebrew iw is RTL.
    REQUIRE(disc.packs[2].code == L"iw");
    REQUIRE(disc.packs[2].usable);
    REQUIRE(disc.packs[2].isRtl);

    // zz is unusable with MissingLanguageSection.
    REQUIRE(disc.packs[3].code == L"zz");
    REQUIRE_FALSE(disc.packs[3].usable);
    REQUIRE(disc.packs[3].errorKind == rui::fw::PackErrorKind::MissingLanguageSection);

    // Missing vs Empty vs Unreadable folder statuses.
    {
        rui::fw::Localization missingLoc(MakeTool(), tmp.Path() / L"DoesNotExist");
        const auto mDisc = missingLoc.DiscoverLanguagePacks();
        REQUIRE(mDisc.folderStatus == rui::fw::PackFolderStatus::Missing);
        REQUIRE(mDisc.packs.size() == 1);
        REQUIRE(mDisc.packs[0].code == L"en");
    }
    {
        const auto emptyDir = tmp.Path() / L"EmptyLang";
        fs::create_directories(emptyDir);
        rui::fw::Localization emptyLoc(MakeTool(), emptyDir);
        const auto eDisc = emptyLoc.DiscoverLanguagePacks();
        REQUIRE(eDisc.folderStatus == rui::fw::PackFolderStatus::Empty);
        REQUIRE(eDisc.packs.size() == 1);
    }
    {
        rui::fw::LocalizationIoHooks badDirHooks;
        badDirHooks.listDir = [](const fs::path&, std::vector<fs::path>&, DWORD& err) -> bool {
            err = ERROR_ACCESS_DENIED;
            return false;
        };
        rui::fw::Localization badDirLoc(MakeTool(), toolLangDir, {}, {}, nullptr, std::move(badDirHooks));
        const auto uDisc = badDirLoc.DiscoverLanguagePacks();
        REQUIRE(uDisc.folderStatus == rui::fw::PackFolderStatus::Unreadable);
        REQUIRE(uDisc.folderPath == toolLangDir);
        REQUIRE(uDisc.folderWinError == ERROR_ACCESS_DENIED);
        REQUIRE_FALSE(uDisc.folderErrorReason.empty());
    }

    // Off-UI-thread DiscoverLanguagePacksAsync: hold scan open, prove caller continues before release.
    {
        std::atomic<bool> scanStarted{false};
        std::atomic<bool> releaseScan{false};
        std::atomic<bool> scanTimedOut{false};
        rui::fw::LocalizationIoHooks asyncHooks;
        asyncHooks.listDir = [&](const fs::path& dir, std::vector<fs::path>& outFiles, DWORD& err) -> bool {
            scanStarted.store(true, std::memory_order_release);
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
            while (!releaseScan.load(std::memory_order_acquire)) {
                if (std::chrono::steady_clock::now() >= deadline) {
                    scanTimedOut.store(true, std::memory_order_release);
                    break;
                }
                Sleep(5);
            }
            for (const auto& entry : fs::directory_iterator(dir)) {
                if (entry.is_regular_file()) outFiles.push_back(entry.path());
            }
            err = ERROR_SUCCESS;
            return true;
        };
        rui::fw::Localization asyncLoc(MakeTool(), toolLangDir, commonLangDir, builtin, nullptr, std::move(asyncHooks));
        auto fut = asyncLoc.DiscoverLanguagePacksAsync();
        struct ReleaseGuard {
            std::atomic<bool>& flag;
            ~ReleaseGuard() { flag.store(true, std::memory_order_release); }
        } guard{releaseScan};

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (!scanStarted.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline) {
            Sleep(2);
        }
        REQUIRE(scanStarted.load(std::memory_order_acquire));
        // Caller is NOT blocked while scan is held.
        REQUIRE(fut.wait_for(std::chrono::milliseconds(10)) == std::future_status::timeout);
        releaseScan.store(true, std::memory_order_release);
        const auto asyncRes = fut.get();
        REQUIRE_FALSE(scanTimedOut.load(std::memory_order_acquire));
        REQUIRE(asyncRes.packs.size() == 4);
    }
}

TEST_CASE("Framework l10n: Application default startup resolves Settings.Language, Windows preferences, iw/no, and invalid saved packs",
          "[framework]") {
    // 1. Saved language in Settings loads without any resolveLanguage hook.
    {
        ScopedTempDir tmp;
        WriteUtf8File(
            tmp.Path() / L"Language" / L"de.lng",
            "[Language]\nName = Deutsch - German\nCode = de\n[Custom]\nHello = Hallo\n");
        WriteUtf8File(tmp.Path() / L"SampleTool.ini", "[SampleTool]\r\nLanguage=de\r\n");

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
        REQUIRE(app.AppLocalization() != nullptr);
        REQUIRE(app.AppLocalization()->ActiveLanguageCode() == L"de");
        REQUIRE(app.AppLocalization()->Get(L"Custom", L"Hello") == L"Hallo");
        // Request an English-only key through the production Application wiring (where
        // AppLogger()->SetPrefixLookup(AppLocalization()->MakeLogPrefixLookup()) is active):
        // MUST NOT deadlock when emitting the missing-key warning!
        REQUIRE(app.AppLocalization()->Get(L"Messages", L"Button_OK") == L"OK");
        REQUIRE(app.AppLocalization()->ReportedMissingKeys().size() == 1);
    }

    // 2. Empty Settings.Language -> ordered Windows display languages (regional, iw, no, fallback en),
    // parsing ONLY the matched pack rather than all packs in the folder.
    {
        ScopedTempDir tmp;
        for (const auto& c : {std::wstring(L"de"), std::wstring(L"fr"), std::wstring(L"es"), std::wstring(L"it")}) {
            WriteUtf8File(
                tmp.Path() / L"Language" / (c + L".lng"),
                "[Language]\nName = Pack\nCode = " + std::string(c.begin(), c.end()) + "\n");
        }
        int packReadCount = 0;
        rui::fw::AppHooks hooks;
        hooks.settingsEnv = {
            .executableDir = tmp.Path(),
            .localAppDataDir = tmp.Path(),
            .hasInnoInstallMarker = [](const auto&, const auto&) { return false; },
        };
        hooks.localizationIoHooks.queryWindowsPreferredLanguages = []() {
            return std::vector<std::wstring>{L"de-AT"};
        };
        hooks.localizationIoHooks.readFileBytes = [&](const fs::path& p, std::string& out, DWORD& err) -> bool {
            ++packReadCount;
            std::ifstream in(p, std::ios::binary);
            if (!in.is_open()) {
                err = ERROR_FILE_NOT_FOUND;
                return false;
            }
            out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            err = ERROR_SUCCESS;
            return true;
        };
        hooks.constructMainWindow = [](const rui::fw::ToolDescriptor&, const rui::fw::AppPaths&) -> HWND {
            return reinterpret_cast<HWND>(static_cast<uintptr_t>(1));
        };
        hooks.runMessageLoop = [](HWND) -> int { return 0; };
        hooks.releaseResources = [](rui::fw::ShutdownReason) {};

        rui::fw::Application app(MakeTool(), std::move(hooks));
        REQUIRE(app.Run() == 0);
        REQUIRE(app.AppLocalization()->ActiveLanguageCode() == L"de");
        REQUIRE(packReadCount == 1);
    }

    auto runWithWindowsLangs = [](const std::vector<std::wstring>& winLangs,
                                  const std::vector<std::wstring>& packCodes) -> std::wstring {
        ScopedTempDir tmp;
        for (const auto& c : packCodes) {
            WriteUtf8File(
                tmp.Path() / L"Language" / (c + L".lng"),
                "[Language]\nName = Pack\nCode = " + std::string(c.begin(), c.end()) + "\n");
        }
        rui::fw::AppHooks hooks;
        hooks.settingsEnv = {
            .executableDir = tmp.Path(),
            .localAppDataDir = tmp.Path(),
            .hasInnoInstallMarker = [](const auto&, const auto&) { return false; },
        };
        hooks.localizationIoHooks.queryWindowsPreferredLanguages = [winLangs]() { return winLangs; };
        hooks.constructMainWindow = [](const rui::fw::ToolDescriptor&, const rui::fw::AppPaths&) -> HWND {
            return reinterpret_cast<HWND>(static_cast<uintptr_t>(1));
        };
        hooks.runMessageLoop = [](HWND) -> int { return 0; };
        hooks.releaseResources = [](rui::fw::ShutdownReason) {};

        rui::fw::Application app(MakeTool(), std::move(hooks));
        REQUIRE(app.Run() == 0);
        REQUIRE(app.AppLocalization() != nullptr);
        return app.AppLocalization()->ActiveLanguageCode();
    };

    REQUIRE(runWithWindowsLangs({L"fr-CA", L"de-AT"}, {L"de", L"iw", L"no"}) == L"de");
    REQUIRE(runWithWindowsLangs({L"he-IL"}, {L"de", L"iw", L"no"}) == L"iw");
    REQUIRE(runWithWindowsLangs({L"nb-NO"}, {L"de", L"iw", L"no"}) == L"no");
    REQUIRE(runWithWindowsLangs({L"ja-JP"}, {L"de", L"iw", L"no"}) == L"en");

    // 3. Saved missing/unusable pack falls back to English, exposes reason, and retains Settings.Language.
    {
        ScopedTempDir tmp;
        WriteUtf8File(tmp.Path() / L"SampleTool.ini", "[SampleTool]\r\nLanguage=fr\r\n");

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
        REQUIRE(app.AppLocalization() != nullptr);
        REQUIRE(app.AppLocalization()->ActiveLanguageCode() == L"en");
        REQUIRE(app.AppLocalization()->RequestedLanguageCode() == L"fr");
        REQUIRE(app.AppLocalization()->LastLoadError() == rui::fw::PackErrorKind::Missing);
        REQUIRE_FALSE(app.AppLocalization()->LastLoadReason().empty());
        // Settings.Language MUST remain "fr" on disk (never overwritten on missing pack).
        REQUIRE(app.AppSettings()->GetString(app.AppSettings()->DefaultSection(), L"Language", L"") == L"fr");
    }
}
