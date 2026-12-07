#pragma once

#include <compare>
#include <cstdint>
#include <string>

namespace rui::fw {

struct WindowsVersion {
    uint32_t major = 10;
    uint32_t minor = 0;
    uint32_t build = 0;

    auto operator<=>(const WindowsVersion&) const = default;
};

// Static identity contract every Resolute tool passes to the framework shell.
// The framework owns startup, settings paths, log paths, localization lookup,
// update URLs, About, and Preferences using only these fields; tools never
// duplicate them in private helpers.
struct ToolDescriptor {
    std::wstring displayName;
    std::wstring shortName;
    std::wstring version;
    std::wstring productUrl;
    std::wstring updateShortName;
    std::wstring iconId;
    std::wstring purpose;
    WindowsVersion minWindowsVersion{10, 0, 0};
};

struct DescriptorValidation {
    bool ok = true;
    std::wstring error;
};

[[nodiscard]] DescriptorValidation ValidateToolDescriptor(const ToolDescriptor& desc);
[[nodiscard]] WindowsVersion QueryHostWindowsVersion();

}  // namespace rui::fw
