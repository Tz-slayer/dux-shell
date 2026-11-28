#pragma once

#include <iostream>
#include <string>
#include <vector>

namespace dms::cli {

struct IncludeStatus {
    bool exists{false};
    bool included{false};
};

/// Checks whether `<configRoot>/<compositor>/dms/<filename>` exists and is reachable from the
/// compositor's main config via transitive includes. Compositor: niri | hyprland | mangowc.
/// Mango ignores XDG_CONFIG_HOME upstream; here `configRoot` is the root for all three so tests
/// can point at a temp tree (the CLI passes $HOME/.config for mango).
[[nodiscard]] IncludeStatus resolveInclude(
    const std::string& compositor,
    const std::string& filename,
    const std::string& configRoot);

/// Runs `dms config` subcommands; args[0] must be "config".
int runConfigCli(
    const std::vector<std::string>& args,
    std::ostream& out = std::cout,
    std::ostream& err = std::cerr);

}  // namespace dms::cli
