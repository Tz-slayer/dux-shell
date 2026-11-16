#include "install/installer.hpp"

#include <QProcess>
#include <QStandardPaths>

#include <algorithm>
#include <fstream>
#include <unistd.h>

namespace dms::install {

DistroProfile detectDistroProfile(const std::string& osReleasePath) {
    DistroProfile prof;
    std::ifstream in(osReleasePath);
    std::string line;
    auto unquote = [](std::string s) {
        if (s.size() >= 2 && s.front() == '"' && s.back() == '"') {
            return s.substr(1, s.size() - 2);
        }
        return s;
    };
    while (std::getline(in, line)) {
        if (line.rfind("ID=", 0) == 0) {
            prof.id = unquote(line.substr(3));
        } else if (line.rfind("PRETTY_NAME=", 0) == 0) {
            prof.prettyName = unquote(line.substr(12));
        }
    }
    if (prof.id == "arch" || prof.id == "cachyos" || prof.id == "endeavouros" || prof.id == "manjaro") {
        prof.pkgManager = "pacman";
        prof.installCmdPrefix = {"pacman", "-S", "--needed"};
    } else if (prof.id == "fedora" || prof.id == "nobara") {
        prof.pkgManager = "dnf";
        prof.installCmdPrefix = {"dnf", "install"};
    } else if (prof.id == "ubuntu" || prof.id == "debian" || prof.id == "pop") {
        prof.pkgManager = "apt";
        prof.installCmdPrefix = {"apt-get", "install"};
    } else if (prof.id.rfind("opensuse", 0) == 0) {
        prof.pkgManager = "zypper";
        prof.installCmdPrefix = {"zypper", "install"};
    } else if (prof.id == "void") {
        prof.pkgManager = "xbps";
        prof.installCmdPrefix = {"xbps-install", "-S"};
    }
    return prof;
}

std::string detectPrivilegeTool(const std::string& preferred) {
    if (!preferred.empty()) {
        return !QStandardPaths::findExecutable(QString::fromStdString(preferred)).isEmpty() ? preferred : "";
    }
    for (const char* tool : {"sudo", "doas", "run0"}) {
        if (!QStandardPaths::findExecutable(QString::fromLatin1(tool)).isEmpty()) {
            return tool;
        }
    }
    return {};
}

bool isValidCompositor(std::string_view wm) noexcept {
    return wm == "niri" || wm == "hyprland" || wm == "mango";
}

bool isValidTerminal(std::string_view term) noexcept {
    return term == "ghostty" || term == "kitty" || term == "alacritty";
}

std::vector<std::string> buildPackageList(const DistroProfile&, const InstallOptions& opts) {
    std::vector<std::string> pkgs{"dms-shell", "quickshell"};
    if (isValidCompositor(opts.compositor)) {
        pkgs.push_back(opts.gitAll ? (opts.compositor + "-git") : opts.compositor);
    }
    if (isValidTerminal(opts.terminal)) {
        pkgs.push_back(opts.terminal);
    }
    if (opts.allFeatures || opts.duxSearch) pkgs.emplace_back("dux-search");
    if (opts.allFeatures || opts.duxCalendar) pkgs.emplace_back("dux-calendar");
    if (opts.allFeatures || opts.duxFiles) pkgs.emplace_back("dux-files");
    if (opts.allFeatures || opts.duxGreeter) pkgs.emplace_back("dux-greeter");
    for (const auto& inc : opts.includeDeps) {
        if (std::find(pkgs.begin(), pkgs.end(), inc) == pkgs.end()) {
            pkgs.push_back(inc);
        }
    }
    pkgs.erase(
        std::remove_if(pkgs.begin(), pkgs.end(), [&](const std::string& p) {
            return std::find(opts.excludeDeps.begin(), opts.excludeDeps.end(), p) != opts.excludeDeps.end();
        }),
        pkgs.end());
    return pkgs;
}

bool parseInstallArgs(
    const std::vector<std::string>& args, InstallOptions& opts, int& exitCodeOut, std::ostream& out, std::ostream& err) {
    bool sawHeadlessOnlyFlag = false;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::string& a = args[i];
        auto needVal = [&](std::string& dst) -> bool {
            if (i + 1 >= args.size()) {
                err << "Error: missing value for " << a << "\n";
                exitCodeOut = 2;
                return false;
            }
            dst = args[++i];
            return true;
        };
        if (a == "-h" || a == "--help") {
            out << "Usage: duxinstall [-c niri|hyprland|mango] [-t ghostty|kitty|alacritty] [options]\n"
                << "  -c, --compositor <wm>   Compositor (niri, hyprland, mango)\n"
                << "  -t, --term <term>       Terminal (ghostty, kitty, alacritty)\n"
                << "      --privesc <tool>    sudo | doas | run0\n"
                << "      --git               Use git variants where available\n"
                << "      --all-features      Install dux-search, dux-calendar, dux-files, dux-greeter\n"
                << "      --dux-search        Install dux-search\n"
                << "      --dux-calendar      Install dux-calendar\n"
                << "      --dux-files         Install dux-files\n"
                << "      --dux-greeter       Install dux-greeter\n"
                << "  -y, --yes               Auto-confirm prompts\n"
                << "      --dry-run           Print plan without executing\n";
            exitCodeOut = 0;
            return false;
        }
        if (a == "-c" || a == "--compositor") {
            if (!needVal(opts.compositor)) return false;
        } else if (a == "-t" || a == "--term") {
            if (!needVal(opts.terminal)) return false;
        } else if (a == "--privesc") {
            sawHeadlessOnlyFlag = true;
            if (!needVal(opts.privescTool)) return false;
        } else if (a == "--git") {
            sawHeadlessOnlyFlag = true;
            opts.gitAll = true;
        } else if (a == "--all-features") {
            sawHeadlessOnlyFlag = true;
            opts.allFeatures = true;
        } else if (a == "-y" || a == "--yes") {
            sawHeadlessOnlyFlag = true;
            opts.yes = true;
        } else if (a == "--replace-configs-all") {
            sawHeadlessOnlyFlag = true;
            opts.replaceConfigsAll = true;
        } else if (a == "--dux-search" || a == "--danksearch") {
            sawHeadlessOnlyFlag = true;
            opts.duxSearch = true;
        } else if (a == "--dux-calendar" || a == "--dankcalendar") {
            sawHeadlessOnlyFlag = true;
            opts.duxCalendar = true;
        } else if (a == "--dux-files") {
            sawHeadlessOnlyFlag = true;
            opts.duxFiles = true;
        } else if (a == "--dux-greeter" || a == "--dms-greeter") {
            sawHeadlessOnlyFlag = true;
            opts.duxGreeter = true;
        } else if (a == "--dry-run") {
            opts.dryRun = true;
        } else {
            err << "Unknown flag: " << a << "\n";
            exitCodeOut = 2;
            return false;
        }
    }

    const bool headless = !opts.compositor.empty() || !opts.terminal.empty();
    if (!headless && sawHeadlessOnlyFlag) {
        err << "Error: headless flags require both --compositor and --term\n";
        exitCodeOut = 1;
        return false;
    }
    if (headless && (!isValidCompositor(opts.compositor) || !isValidTerminal(opts.terminal))) {
        err << "Error: --compositor must be niri|hyprland|mango and --term must be ghostty|kitty|alacritty\n";
        exitCodeOut = 1;
        return false;
    }
    return true;
}

int runInstaller(
    InstallOptions opts, std::istream& in, std::ostream& out, std::ostream& err, uint32_t effectiveUid) {
    if (effectiveUid == 0) {
        err << "Error: duxinstall must not be run as root\n";
        return 1;
    }

    const DistroProfile profile = detectDistroProfile();
    out << "Dux Modular Shell Installer (C++20)\n";
    out << "Detected distribution: " << (profile.prettyName.empty() ? "Unknown" : profile.prettyName) << "\n";

    if (opts.compositor.empty() || opts.terminal.empty()) {
        out << "\nSelect compositor [1] niri  [2] hyprland  [3] mango: ";
        std::string choice;
        if (!std::getline(in, choice)) {
            err << "Input aborted\n";
            return 1;
        }
        opts.compositor = (choice == "2" || choice == "hyprland") ? "hyprland"
                        : (choice == "3" || choice == "mango")    ? "mango"
                                                                  : "niri";

        out << "Select terminal [1] ghostty  [2] kitty  [3] alacritty: ";
        if (!std::getline(in, choice)) {
            err << "Input aborted\n";
            return 1;
        }
        opts.terminal = (choice == "2" || choice == "kitty")     ? "kitty"
                      : (choice == "3" || choice == "alacritty") ? "alacritty"
                                                                 : "ghostty";
    }

    const std::string priv = detectPrivilegeTool(opts.privescTool);
    const auto pkgs = buildPackageList(profile, opts);
    out << "Packages (" << (profile.pkgManager.empty() ? "manual" : profile.pkgManager) << "):";
    for (const auto& p : pkgs) {
        out << ' ' << p;
    }
    out << '\n';

    if (opts.dryRun || profile.installCmdPrefix.empty() || priv.empty()) {
        if (!opts.dryRun && profile.installCmdPrefix.empty()) {
            err << "Unsupported package manager for automatic install\n";
            return 1;
        }
        return 0;
    }

    if (!opts.yes) {
        out << "Proceed with installation? [y/N]: ";
        std::string ans;
        if (!std::getline(in, ans) || (ans != "y" && ans != "Y" && ans != "yes")) {
            out << "Cancelled.\n";
            return 0;
        }
    }

    QStringList qArgs;
    for (const auto& c : profile.installCmdPrefix) {
        qArgs << QString::fromStdString(c);
    }
    if (opts.yes && profile.pkgManager == "pacman") {
        qArgs << QStringLiteral("--noconfirm");
    } else if (opts.yes && (profile.pkgManager == "dnf" || profile.pkgManager == "apt")) {
        qArgs << QStringLiteral("-y");
    }
    for (const auto& p : pkgs) {
        qArgs << QString::fromStdString(p);
    }
    return QProcess::execute(QString::fromStdString(priv), qArgs);
}

}  // namespace dms::install
