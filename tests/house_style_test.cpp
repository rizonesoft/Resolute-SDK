// The house-style contract, asserted against the constants it was derived from.
// Moved from Resolute D00 T02 §3 into Resolute-SDK by D01 T01 §4.
//
// The numbers live in ONE place, the control headers below. contract.md
// restates them for a reader, and this test proves the restatement is still
// true, which is what makes a Fidelity citation mean something.
//
// The table maps a contract row to its constant. That mapping is the only place
// naming both, and it carries no numbers of its own: a row's expected value is
// read from contract.md at run time and compared against the constant, so there
// is no third copy to drift.

#include <catch2/catch_test_macros.hpp>

#include <resolute/controls/listview.h>
#include <resolute/controls/sidebar.h>
#include <resolute/controls/statusbar.h>
#include <resolute/controls/toolbar.h>

#include <charconv>
#include <filesystem>
#include <fstream>
#include <istream>
#include <map>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

namespace {

// Every token the contract is required to cover, mapped to the header constant
// that owns it. Adding a constant to Tokens() without listing it in contract.md
// (or listing an unknown constant in contract.md) fails the coverage tests below.
const std::map<std::string, int>& Tokens() {
    static const std::map<std::string, int> tokens = {
        {"Sidebar::BASE_WIDTH",           rui::Sidebar::BASE_WIDTH},
        {"Sidebar::BASE_ITEM_HEIGHT",     rui::Sidebar::BASE_ITEM_HEIGHT},
        {"Sidebar::BASE_PADDING_X",       rui::Sidebar::BASE_PADDING_X},
        {"Sidebar::BASE_FONT_SIZE",       rui::Sidebar::BASE_FONT_SIZE},
        {"Sidebar::BASE_HEADER_FONT",     rui::Sidebar::BASE_HEADER_FONT},
        {"Sidebar::BASE_ICON_SIZE",       rui::Sidebar::BASE_ICON_SIZE},

        {"Toolbar::BASE_HEIGHT",          rui::Toolbar::BASE_HEIGHT},
        {"Toolbar::BASE_FONT_SIZE",       rui::Toolbar::BASE_FONT_SIZE},
        {"Toolbar::BASE_ICON_SIZE",       rui::Toolbar::BASE_ICON_SIZE},

        {"StatusBar::BASE_HEIGHT",        rui::StatusBar::BASE_HEIGHT},
        {"StatusBar::BASE_FONT_SIZE",     rui::StatusBar::BASE_FONT_SIZE},
        {"StatusBar::BASE_PADDING_X",     rui::StatusBar::BASE_PADDING_X},
        {"StatusBar::BASE_ICON_SIZE",     rui::StatusBar::BASE_ICON_SIZE},
        {"StatusBar::PROGRESS_HEIGHT",    rui::StatusBar::PROGRESS_HEIGHT},

        {"ListView::BASE_ROW_HEIGHT",     rui::ListView::BASE_ROW_HEIGHT},
        {"ListView::BASE_HEADER_HEIGHT",  rui::ListView::BASE_HEADER_HEIGHT},
        {"ListView::BASE_ICON_LARGE",     rui::ListView::BASE_ICON_LARGE},
        {"ListView::BASE_ICON_SMALL",     rui::ListView::BASE_ICON_SMALL},
        {"ListView::BASE_FONT_SIZE",      rui::ListView::BASE_FONT_SIZE},
        {"ListView::BASE_HEADER_FONT",    rui::ListView::BASE_HEADER_FONT},
        {"ListView::BASE_PADDING_X",      rui::ListView::BASE_PADDING_X},
        {"ListView::BASE_LARGE_CELL_W",   rui::ListView::BASE_LARGE_CELL_W},
        {"ListView::BASE_LARGE_CELL_H",   rui::ListView::BASE_LARGE_CELL_H},
        {"ListView::BASE_SCROLLBAR_W",    rui::ListView::BASE_SCROLLBAR_W},
        {"ListView::RESIZE_ZONE",         rui::ListView::RESIZE_ZONE},
    };
    return tokens;
}

std::filesystem::path ContractPath() {
#ifdef RESOLUTE_CONTRACT_PATH
    return std::filesystem::path(RESOLUTE_CONTRACT_PATH);
#else
    return {};
#endif
}

struct ParsedContract {
    std::map<std::string, int> values;
    std::map<std::string, int> firstLine;
    std::vector<std::string> errors;
};

std::string Trim(std::string s) {
    const auto first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) {
        return {};
    }
    const auto last = s.find_last_not_of(" \t\r\n");
    return s.substr(first, last - first + 1);
}

bool TryParseStrictInt(const std::string& raw, int& out) {
    if (raw.empty()) {
        return false;
    }
    int parsed = 0;
    const char* begin = raw.data();
    const char* end = raw.data() + raw.size();
    const auto res = std::from_chars(begin, end, parsed, 10);
    if (res.ec != std::errc{} || res.ptr != end) {
        return false;
    }
    out = parsed;
    return true;
}

// Rows look like: | Width | 200 | `Sidebar::BASE_WIDTH` |
// Recognizes 3-column Markdown table data rows structurally (skipping the
// `Token | Value | Constant` header and `---` separator rows) independently of
// symbol character class or integer validation so numbered constants (such as
// `ListView::BASE_ICON_2X`), malformed symbols, malformed values, and duplicate
// symbols can never be skipped silently.
bool IsSeparatorCell(const std::string& cell) {
    if (cell.empty()) {
        return false;
    }
    bool hasDash = false;
    for (char c : cell) {
        if (c == '-') {
            hasDash = true;
        } else if (c != ':' && c != ' ' && c != '\t') {
            return false;
        }
    }
    return hasDash;
}

ParsedContract ParseContractStream(std::istream& input) {
    ParsedContract result;
    const std::regex tableRow(R"(^\s*\|?([^|]+)\|([^|]*)\|([^|]*)\|?\s*$)");
    const std::regex validSymbol(R"(^[A-Za-z_][A-Za-z0-9_]*::[A-Za-z_][A-Za-z0-9_]*$)");
    std::string line;
    int lineNo = 0;
    while (std::getline(input, line)) {
        ++lineNo;
        if (line.find('|') == std::string::npos) {
            continue;
        }
        std::smatch match;
        if (!std::regex_match(line, match, tableRow)) {
            continue;
        }
        const std::string col1 = Trim(match[1].str());
        const std::string rawVal = Trim(match[2].str());
        const std::string rawSym = Trim(match[3].str());

        if (col1 == "Token" && rawVal == "Value" && rawSym == "Constant") {
            continue;
        }
        if (IsSeparatorCell(col1) && IsSeparatorCell(rawVal) && IsSeparatorCell(rawSym)) {
            continue;
        }

        std::string symbol = rawSym;
        if (symbol.size() >= 2 && symbol.front() == '`' && symbol.back() == '`') {
            symbol = Trim(symbol.substr(1, symbol.size() - 2));
        }
        if (!std::regex_match(symbol, validSymbol)) {
            result.errors.push_back(
                "line " + std::to_string(lineNo) + ": malformed symbol '" + rawSym + "'");
            continue;
        }

        const auto seen = result.firstLine.find(symbol);
        const bool isDuplicate = (seen != result.firstLine.end());
        if (isDuplicate) {
            result.errors.push_back(
                "duplicate symbol " + symbol + " on lines " +
                std::to_string(seen->second) + " and " + std::to_string(lineNo));
        } else {
            result.firstLine.emplace(symbol, lineNo);
        }

        int value = 0;
        if (!TryParseStrictInt(rawVal, value)) {
            result.errors.push_back(
                "line " + std::to_string(lineNo) + ": malformed value '" + rawVal +
                "' for " + symbol);
            continue;
        }
        if (!isDuplicate) {
            result.values.emplace(symbol, value);
        }
    }
    return result;
}

ParsedContract ParseContract(const std::filesystem::path& path) {
    std::ifstream file(path);
    return ParseContractStream(file);
}

std::string JoinErrors(const std::vector<std::string>& errors) {
    std::ostringstream oss;
    for (std::size_t i = 0; i < errors.size(); ++i) {
        if (i > 0) {
            oss << "; ";
        }
        oss << errors[i];
    }
    return oss.str();
}

} // namespace

TEST_CASE("The house-style contract file exists and parses", "[ui][housestyle]") {
    const auto path = ContractPath();
    REQUIRE_FALSE(path.empty());
    INFO("contract: " << path.string());
    REQUIRE(std::filesystem::exists(path));

    const auto parsed = ParseContract(path);
    INFO("parse errors: " << JoinErrors(parsed.errors));
    REQUIRE(parsed.errors.empty());
    // A contract that parses to nothing would let every assertion below pass
    // vacuously, which is the failure mode this whole section replaced.
    REQUIRE(parsed.values.size() > 0);
    CHECK(parsed.values.size() == Tokens().size());
}

TEST_CASE("Every contract value matches the constant it names", "[ui][housestyle]") {
    const auto parsed = ParseContract(ContractPath());
    INFO("parse errors: " << JoinErrors(parsed.errors));
    REQUIRE(parsed.errors.empty());
    REQUIRE_FALSE(parsed.values.empty());

    for (const auto& [symbol, actual] : Tokens()) {
        CAPTURE(symbol);
        const auto found = parsed.values.find(symbol);
        INFO("contract.md does not list " << symbol);
        REQUIRE(found != parsed.values.end());
        CHECK(found->second == actual);
    }
}

// The other direction. A row naming a constant that no longer exists, or that
// was renamed, would otherwise sit in the contract unnoticed and unchecked.
TEST_CASE("The contract names no token the code does not have", "[ui][housestyle]") {
    const auto parsed = ParseContract(ContractPath());
    INFO("parse errors: " << JoinErrors(parsed.errors));
    REQUIRE(parsed.errors.empty());
    REQUIRE_FALSE(parsed.values.empty());

    for (const auto& [symbol, value] : parsed.values) {
        CAPTURE(symbol, value);
        INFO("contract.md names a symbol the token table does not cover");
        CHECK(Tokens().count(symbol) == 1);
    }
}

TEST_CASE("House-style contract parser rejects duplicate symbol rows", "[ui][housestyle]") {
    std::istringstream fixture(
        "| Width | 999 | `Sidebar::BASE_WIDTH`\n"
        "| Width | 200 | `Sidebar::BASE_WIDTH` |\n"
        "Height | 41 | `Toolbar::BASE_HEIGHT`\n"
        "| Height | 40 | `Toolbar::BASE_HEIGHT` |\n");
    const auto parsed = ParseContractStream(fixture);
    const std::string summary = JoinErrors(parsed.errors);
    CAPTURE(summary);
    REQUIRE(parsed.errors.size() >= 2);
    CHECK(summary.find("duplicate symbol Sidebar::BASE_WIDTH on lines 1 and 2") != std::string::npos);
    CHECK(summary.find("duplicate symbol Toolbar::BASE_HEIGHT on lines 3 and 4") != std::string::npos);
}

TEST_CASE("House-style contract parser rejects malformed value rows", "[ui][housestyle]") {
    std::istringstream fixture(
        "| Width | 201 px | `Sidebar::BASE_WIDTH` |\n"
        "| Width | 200 | `Sidebar::BASE_WIDTH` |\n");
    const auto parsed = ParseContractStream(fixture);
    const std::string summary = JoinErrors(parsed.errors);
    CAPTURE(summary);
    REQUIRE(parsed.errors.size() >= 2);
    CHECK(summary.find("line 1: malformed value '201 px' for Sidebar::BASE_WIDTH") != std::string::npos);
    CHECK(summary.find("duplicate symbol Sidebar::BASE_WIDTH on lines 1 and 2") != std::string::npos);
}

TEST_CASE("House-style contract parser captures numbered symbols and rejects malformed symbols", "[ui][housestyle]") {
    std::istringstream fixture(
        "| Token | Value | Constant |\n"
        "| --- | ---: | --- |\n"
        "| Width | 200 | `Sidebar::BASE_WIDTH` |\n"
        "| Large 2x | 64 | `ListView::BASE_ICON_2X` |\n");
    const auto parsed = ParseContractStream(fixture);
    INFO("parse errors: " << JoinErrors(parsed.errors));
    REQUIRE(parsed.errors.empty());
    REQUIRE(parsed.values.size() == 2);
    CHECK(parsed.values.at("Sidebar::BASE_WIDTH") == 200);
    CHECK(parsed.values.at("ListView::BASE_ICON_2X") == 64);
    CHECK(Tokens().count("ListView::BASE_ICON_2X") == 0);

    std::istringstream badSym("| Broken | 10 | `not-a-symbol` |\n");
    const auto bad = ParseContractStream(badSym);
    const std::string summary = JoinErrors(bad.errors);
    CAPTURE(summary);
    REQUIRE_FALSE(bad.errors.empty());
    CHECK(summary.find("line 1: malformed symbol '`not-a-symbol`'") != std::string::npos);
}
