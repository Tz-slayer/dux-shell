#pragma once

#include <string>
#include <vector>

namespace dms::launcher {

struct LaunchOptions {
    std::string shellDir;
    std::string socketPath;
    bool useQsChild = false;
    bool sessionManaged = false;
    std::vector<std::string> extraArgs;
};

/// Resolves the quickshell runtime (libdux-qt-runtime.so.0, or the pre-rename libdux-qt-base.so.0) next to the
/// executable, in the build tree, or in the standard library directories. Each location is tried with both names.
std::string findQtBaseLibrary(const std::string& exeDir);

/// True when findQtBaseLibrary() resolved an existing file rather than the bare fallback name.
bool qtBaseLibraryAvailable(const std::string& exeDir);

/// Resolves shell directory containing shell.qml when explicit dir is omitted.
std::string resolveShellDir(const std::string& explicitDir, const std::string& exeDir);

/// Injects QML_IMPORT_PATH entries for the resolved shell directory.
void injectQmlImportPath(const std::string& shellDir, const std::string& exeDir);

/// Puts the shell directory given to `dms qs -p` (or the resolved default) on QML_IMPORT_PATH.
void prepareQsEnvironment(int argc, char** argv);

/// Configures runtime environment variables (DMS_SOCKET, DMS_SHELL_DIR, QML_IMPORT_PATH, and DMS_DEFAULT_LAUNCH_PREFIX) before spawning the UI child.
void prepareShellEnvironment(const LaunchOptions& opts, const std::string& resolvedShell, const std::string& exeDir);

/// Directly invokes the quickshell runtime entry point (dqr_main, or dqb_main before the rename) for `dms qs ...`.
int runEmbeddedQtBase(int argc, char** argv);

/// Launches the QML shell either via `dms qs` (the quickshell runtime) or upstream `qs`.
int launchShellRuntime(const LaunchOptions& opts);

}  // namespace dms::launcher
