// Shared two-way icon manifest audit for SDK and consumer repositories.
// D00 T01 §3 (shared between Resolute-SDK/tests/icon_manifest_test.cpp and
// consumer icon manifest tests such as Resolute/tests/launcher_icon_manifest_test.cpp).

#pragma once

#include <catch2/catch_test_macros.hpp>

#include <resolute/icons.h>

#include <windows.h>

#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace iconaudit {

struct ManifestEntry {
    std::string              name;
    std::vector<std::string> referrers;
    bool                     icon = true;  // false: declared non-icon literal (!name)
};

inline std::vector<std::string> SplitTabs(const std::string& line) {
    std::vector<std::string> out;
    std::string              field;
    std::istringstream       in(line);
    while (std::getline(in, field, '\t'))
        if (!field.empty()) out.push_back(field);
    return out;
}

inline std::vector<ManifestEntry> ReadManifest(const std::filesystem::path& manifestPath) {
    std::vector<ManifestEntry> entries;
    std::ifstream              in(manifestPath);
    const std::string          manifestStr = manifestPath.generic_string();
    CAPTURE(manifestStr);
    REQUIRE(in.is_open());
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        auto fields = SplitTabs(line);
        if (fields.empty()) continue;
        ManifestEntry e;
        e.icon = fields[0][0] != '!';
        e.name = e.icon ? fields[0] : fields[0].substr(1);
        e.referrers.assign(fields.begin() + 1, fields.end());
        entries.push_back(std::move(e));
    }
    CHECK(in.eof());
    CHECK_FALSE(in.bad());
    return entries;
}

inline std::string ReferrerText(const std::filesystem::path& sourceRoot, const std::string& relPath) {
    std::ifstream in(sourceRoot / relPath, std::ios::binary);
    CAPTURE(relPath);
    CHECK(in.is_open());
    if (!in.is_open()) return {};
    std::string text;
    std::string line;
    while (std::getline(in, line)) {
        text.append(line);
        text.push_back('\n');
    }
    CHECK(in.eof());
    CHECK_FALSE(in.bad());
    if (!in.eof() || in.bad()) return {};
    return text;
}

// Direction 1: every positive icon row in `entries` resolves to SVG and bitmap
// in LucideIcons and is still quoted by every listed referrer file (unless `dead`).
inline void CheckDeclaredIconsResolve(const std::filesystem::path& sourceRoot,
                                      const std::vector<ManifestEntry>& entries) {
    REQUIRE(rui::LucideIcons::Load());
    for (const auto& e : entries) {
        if (!e.icon) continue;
        const std::string& name = e.name;
        CAPTURE(name);
        REQUIRE_FALSE(e.referrers.empty());

        const char* svg = rui::LucideIcons::GetSvgData(name.c_str());
        CHECK(svg != nullptr);
        if (svg) CHECK(std::strncmp(svg, "<svg", 4) == 0);

        HBITMAP bmp = rui::LucideIcons::CreateBitmap(name.c_str(), 16, 0xFFFFFFu);
        CHECK(bmp != nullptr);
        if (bmp) DeleteObject(bmp);

        const std::string quoted = "\"" + name + "\"";
        for (const auto& referrer : e.referrers) {
            if (referrer == "dead") continue;
            CAPTURE(referrer);
            CHECK(ReferrerText(sourceRoot, referrer).find(quoted) != std::string::npos);
        }
    }
}

// Direction 2: every narrow single-token literal in `scanDirs` is listed in
// `entries` for its file (either as an icon referrer or as a declared `!` non-icon).
// Returns the total number of scanned literals.
inline int CheckSourceLiteralsListed(const std::filesystem::path& sourceRoot,
                                     const std::vector<ManifestEntry>& entries,
                                     const std::vector<std::filesystem::path>& scanDirs) {
    std::map<std::string, std::set<std::string>> listed;
    for (const auto& e : entries)
        for (const auto& r : e.referrers) listed[e.name].insert(r);

    namespace fs = std::filesystem;
    const std::regex literal(R"re((?:^|[^A-Za-z0-9_])"([A-Za-z0-9]+(?:[-_][A-Za-z0-9]+)*)")re");
    int              scanned = 0;
    for (const auto& dir : scanDirs) {
        REQUIRE(fs::is_directory(dir));
        for (const auto& f : fs::recursive_directory_iterator(dir)) {
            const auto ext = f.path().extension().string();
            if (!f.is_regular_file() || (ext != ".h" && ext != ".hpp" && ext != ".cpp")) continue;
            const std::string rel = f.path().lexically_relative(sourceRoot).generic_string();
            std::ifstream     in(f.path());
            CAPTURE(rel);
            REQUIRE(in.is_open());
            std::string line;
            for (int n = 1; std::getline(in, line); ++n) {
                for (std::sregex_iterator it(line.begin(), line.end(), literal), end; it != end; ++it) {
                    ++scanned;
                    const std::string lit = (*it)[1];
                    const std::string at  = rel + ":" + std::to_string(n);
                    CAPTURE(lit, at);
                    CHECK(listed[lit].count(rel) == 1);
                }
            }
            CHECK(in.eof());
            CHECK_FALSE(in.bad());
        }
    }
    return scanned;
}

}  // namespace iconaudit
