#pragma once

#include <string>

namespace rui::fw {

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
};

struct DescriptorValidation {
    bool ok = true;
    std::wstring error;
};

[[nodiscard]] DescriptorValidation ValidateToolDescriptor(const ToolDescriptor& desc);

}  // namespace rui::fw
