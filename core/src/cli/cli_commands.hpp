#pragma once

#include <iostream>
#include <optional>
#include <string>
#include <vector>

namespace dms::cli {

/// Discovers active DMS IPC socket: explicitOpt -> $DMS_SOCKET -> live $XDG_RUNTIME_DIR/dms-*.sock.
[[nodiscard]] std::string discoverSocketPath(const std::string& explicitSocket = {});

/// Dispatches non-daemon CLI subcommands (version, ping, call, brightness, clipboard, notify, qr, dank16, randr, dpms, doctor, backup, ipc, kill).
/// Returns nullopt if command is "serve" or "run" (handled by daemon/supervisor entrypoint).
std::optional<int> dispatchSubcommand(
    const std::vector<std::string>& args,
    const std::string& socketOverride,
    std::ostream& out = std::cout,
    std::ostream& err = std::cerr);

/// Renders UTF-8 half-block QR matrix via libqrencode.
bool renderQrTerminal(
    const std::string& text,
    char eccLevel,
    bool invert,
    std::ostream& out,
    std::string* errOut = nullptr);

struct Palette16 {
    std::string colors[16];  // #rrggbb
};

/// Generates a 16-color Base16 terminal palette derived from a primary seed color (#rrggbb).
[[nodiscard]] Palette16 generateDank16(const std::string& primaryHex, bool lightTheme);

/// Runs environment diagnostics and prints text or JSON summary.
int runDoctor(bool jsonOutput, std::ostream& out);

}  // namespace dms::cli
