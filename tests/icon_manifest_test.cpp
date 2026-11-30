// Icon manifest audit for Resolute-SDK. D00 T02 §8, D00 T01 §3.
//
// An unknown icon name resolves to null, which draws a control silently
// missing its glyph. tests/icon_manifest.txt lists every name shared/resolute-ui
// references with its referrers; this suite asserts both directions via the
// shared icon_manifest_audit.h helpers.

#include <catch2/catch_test_macros.hpp>

#include "icon_manifest_audit.h"

#include <filesystem>
#include <vector>

TEST_CASE("Every referenced icon name resolves to SVG and to a bitmap", "[ui][icons]") {
    const auto entries = iconaudit::ReadManifest(RESOLUTE_ICON_MANIFEST);
    CAPTURE(RESOLUTE_ICON_MANIFEST);
    REQUIRE(entries.size() >= 20);
    iconaudit::CheckDeclaredIconsResolve(RESOLUTE_SOURCE_ROOT, entries);
}

TEST_CASE("Every icon-shaped literal in the sources is in the manifest", "[ui][icons]") {
    const auto entries = iconaudit::ReadManifest(RESOLUTE_ICON_MANIFEST);
    const std::filesystem::path root = RESOLUTE_SOURCE_ROOT;
    const std::vector<std::filesystem::path> dirs = {
        root / "shared/resolute-ui/include",
        root / "shared/resolute-ui/src",
    };
    const int scanned = iconaudit::CheckSourceLiteralsListed(root, entries, dirs);
    CHECK(scanned >= 40);
}
