#pragma once

#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace dms::install {

struct InstallOptions {
    std::string compositor;     // niri | hyprland | mango
    std::string terminal;       // ghostty | kitty | alacritty
    std::string privescTool;    // sudo | doas | run0 (empty = auto)
    bool gitAll = false;
    bool allFeatures = false;
    bool yes = false;
    bool replaceConfigsAll = false;
    bool duxSearch = false;
    bool duxCalendar = false;
    bool duxFiles = false;
    bool duxGreeter = false;
    bool dryRun = false;
    std::vector<std::string> includeDeps;
    std::vector<std::string> excludeDeps;
};

struct DistroProfile {
    std::string id;
    std::string prettyName;
    std::string pkgManager;  // pacman | dnf | apt | zypper | xbps
    std::vector<std::string> installCmdPrefix;
};

[[nodiscard]] DistroProfile detectDistroProfile(const std::string& osReleasePath = "/etc/os-release");
[[nodiscard]] std::string detectPrivilegeTool(const std::string& preferred = {});
[[nodiscard]] bool isValidCompositor(std::string_view wm) noexcept;
[[nodiscard]] bool isValidTerminal(std::string_view term) noexcept;
[[nodiscard]] std::vector<std::string> buildPackageList(const DistroProfile& profile, const InstallOptions& opts);

/// Parses duxinstall CLI args; returns exit code >= 0 on validation/help error or 0 when populated for run.
bool parseInstallArgs(
    const std::vector<std::string>& args, InstallOptions& opts, int& exitCodeOut, std::ostream& out, std::ostream& err);

/// Executes interactive prompt (when compositor/terminal unset) or unattended installation.
int runInstaller(InstallOptions opts, std::istream& in, std::ostream& out, std::ostream& err, uint32_t effectiveUid);

}  // namespace dms::install
