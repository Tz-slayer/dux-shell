#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace dms::matugen {

bool syncGeckoThemes(const std::filesystem::path& home,
                     const std::filesystem::path& stateDir,
                     const std::filesystem::path& configHome,
                     bool enabled,
                     bool firefox,
                     bool zen);
void syncChromiumTheme(const std::filesystem::path& stateDir, bool enabled, std::string_view color);
bool runBrowserPolicyCommand(const std::vector<std::string>& args, std::string* error);

}  // namespace dms::matugen
