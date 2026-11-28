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

/// Resolves libdux-qt-base.so.0 next to executable, in build tree, or in standard library directories.
std::string findQtBaseLibrary(const std::string& exeDir);

/// Resolves shell directory containing shell.qml when explicit dir is omitted.
std::string resolveShellDir(const std::string& explicitDir, const std::string& exeDir);

/// Injects QML_IMPORT_PATH entries for the resolved shell directory.
void injectQmlImportPath(const std::string& shellDir, const std::string& exeDir);

/// Configures runtime environment variables (DMS_SOCKET, DMS_SHELL_DIR, QML_IMPORT_PATH, and DMS_DEFAULT_LAUNCH_PREFIX) before spawning the UI child.
void prepareShellEnvironment(const LaunchOptions& opts, const std::string& resolvedShell, const std::string& exeDir);

/// Directly invokes dqb_main from libdux-qt-base.so.0 for `dms qs ...`.
int runEmbeddedQtBase(int argc, char** argv);

/// Launches the QML shell either via `dms qs` (libdux-qt-base.so.0) or upstream `qs`.
int launchShellRuntime(const LaunchOptions& opts);

}  // namespace dms::launcher
