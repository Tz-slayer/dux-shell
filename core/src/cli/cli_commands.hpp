#pragma once

#include <iostream>
#include <optional>
#include <string>
#include <sys/types.h>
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

/// Returns true if `dms ipc` args already specify an instance or config selector (or help flag).
[[nodiscard]] bool hasQuickshellTargetArg(const std::vector<std::string>& args);

/// Returns true if a running process under `procDir` belongs to the DMS QML shell runtime.
[[nodiscard]] bool isDmsUiProcess(
    pid_t pid,
    const std::string& procDir,
    const std::string& expectedShellDir,
    const std::string& procRoot = "/proc");

/// Finds the newest active DMS Quickshell UI PID matching `callerDisplay` (when non-empty).
[[nodiscard]] std::optional<pid_t> discoverQuickshellUiPid(
    const std::string& runtimeDir,
    const std::string& callerDisplay,
    const std::string& expectedShellDir,
    const std::string& procRoot = "/proc");

/// Builds arguments passed to `qs ipc` (or `dms qs ipc`), injecting `--pid` or fallback `-p` when omitted.
[[nodiscard]] std::vector<std::string> buildQuickshellIpcArgs(
    const std::vector<std::string>& args,
    std::optional<pid_t> uiPid,
    const std::string& fallbackShellDir);

}  // namespace dms::cli
