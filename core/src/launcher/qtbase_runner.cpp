#include "launcher/qtbase_runner.hpp"

#include "ipc/json_codec.hpp"

#include <QDir>
#include <QProcess>
#include <QStandardPaths>

#include <cstdio>
#include <cstdlib>
#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <map>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace dms::launcher {

namespace {

using DqbMainFn = int (*)(int, char**);

std::string resolveExeDir() {
    std::error_code ec;
    const fs::path selfExe = fs::read_symlink("/proc/self/exe", ec);
    return (!ec && selfExe.has_parent_path()) ? selfExe.parent_path().string() : ".";
}

struct ShellLaunchFlags {
    std::string wallpaperFillMode;
    bool qmlCacheEnabled = true;
    bool renderControlEnabled = true;
};

void mergeSettingsFile(const fs::path& path, ShellLaunchFlags& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        return;
    }
    const std::string data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    yyjson_doc* doc = yyjson_read(data.data(), data.size(), 0);
    if (doc == nullptr) {
        return;
    }
    yyjson_val* root = yyjson_doc_get_root(doc);
    if (yyjson_is_obj(root)) {
        if (auto v = ipc::json::getStr(root, "wallpaperFillMode"); v.has_value()) {
            out.wallpaperFillMode = std::string(*v);
        }
        if (auto v = ipc::json::getBool(root, "qmlCacheEnabled"); v.has_value()) {
            out.qmlCacheEnabled = *v;
        }
        if (auto v = ipc::json::getBool(root, "renderControlEnabled"); v.has_value()) {
            out.renderControlEnabled = *v;
        }
    }
    yyjson_doc_free(doc);
}

ShellLaunchFlags readMergedSettings() {
    ShellLaunchFlags flags;
    const QString cfgRoot = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    if (cfgRoot.isEmpty()) {
        return flags;
    }
    const fs::path dmsDir = fs::path(cfgRoot.toStdString()) / "dms";
    std::vector<fs::path> files;
    files.push_back(dmsDir / "settings.json");

    std::error_code ec;
    const fs::path dropinDir = dmsDir / "config.d";
    if (fs::exists(dropinDir, ec) && fs::is_directory(dropinDir, ec)) {
        std::vector<fs::path> dropins;
        for (const auto& entry : fs::directory_iterator(dropinDir, ec)) {
            if (!entry.is_regular_file()) {
                continue;
            }
            const std::string name = entry.path().filename().string();
            if (name.empty() || name[0] == '.' || entry.path().extension() != ".json") {
                continue;
            }
            dropins.push_back(entry.path());
        }
        std::sort(dropins.begin(), dropins.end());
        files.insert(files.end(), dropins.begin(), dropins.end());
    }

    for (const auto& path : files) {
        mergeSettingsFile(path, flags);
    }
    return flags;
}

}  // namespace

std::string resolveShellDir(const std::string& explicitDir, const std::string& exeDir) {
    std::error_code ec;
    if (!explicitDir.empty()) {
        return fs::weakly_canonical(explicitDir, ec).string();
    }
    const std::vector<fs::path> candidates = {
        fs::path(exeDir) / ".." / ".." / "quickshell",
        fs::path(exeDir) / ".." / "share" / "quickshell" / "dms",
        "/etc/xdg/quickshell/dms",
        "/usr/local/share/quickshell/dms",
        "/usr/share/quickshell/dms",
    };
    for (const auto& dir : candidates) {
        if (fs::exists(dir / "shell.qml", ec)) {
            return fs::weakly_canonical(dir, ec).string();
        }
    }
    return {};
}

void injectQmlImportPath(const std::string& shellDir, const std::string& exeDir) {
    std::vector<std::string> paths;
    std::error_code ec;
    auto addIfExists = [&](const fs::path& p) {
        if (!p.empty() && fs::exists(p, ec)) {
            paths.push_back(p.string());
        }
    };
    if (!shellDir.empty()) {
        addIfExists(shellDir);
        addIfExists(fs::path(shellDir) / "native" / "Depthscape" / "SandTransition");
        addIfExists(fs::path(shellDir) / "native");
    }
    addIfExists(fs::path(exeDir) / "sandtransition");

    if (const char* existing = std::getenv("QML_IMPORT_PATH"); existing != nullptr && existing[0] != '\0') {
        paths.emplace_back(existing);
    }
    if (paths.empty()) {
        return;
    }
    std::string joined;
    for (size_t i = 0; i < paths.size(); ++i) {
        if (i > 0) joined.push_back(':');
        joined += paths[i];
    }
    ::setenv("QML_IMPORT_PATH", joined.c_str(), 1);
}

void prepareShellEnvironment(const LaunchOptions& opts, const std::string& resolvedShell, const std::string& exeDir) {
    if (!opts.socketPath.empty()) {
        ::setenv("DMS_SOCKET", opts.socketPath.c_str(), 1);
    }
    if (!resolvedShell.empty()) {
        ::setenv("DMS_SHELL_DIR", resolvedShell.c_str(), 1);
    }
    std::error_code ec;
    const fs::path selfExe = fs::read_symlink("/proc/self/exe", ec);
    if (!ec && !selfExe.empty()) {
        ::setenv("DMS_EXECUTABLE", selfExe.c_str(), 1);
    }
    if (std::getenv("MALLOC_CONF") == nullptr) {
        ::setenv("MALLOC_CONF", "thp:never,narenas:4,dirty_decay_ms:3000", 1);
    }

    const ShellLaunchFlags launchFlags = readMergedSettings();
    const char* curAnim = std::getenv("QSG_USE_SIMPLE_ANIMATION_DRIVER");
    if ((curAnim == nullptr || curAnim[0] == '\0') && launchFlags.wallpaperFillMode == "Scrolling") {
        ::setenv("QSG_USE_SIMPLE_ANIMATION_DRIVER", "1", 1);
    }
    if (!launchFlags.qmlCacheEnabled) {
        ::setenv("QS_DISABLE_DISK_CACHE", "1", 1);
    }
    if (!launchFlags.renderControlEnabled) {
        ::setenv("QS_DISABLE_RENDER_CONTROL", "1", 1);
    }

    injectQmlImportPath(resolvedShell, exeDir);

    if (opts.sessionManaged) {
        const char* curPrefix = std::getenv("DMS_DEFAULT_LAUNCH_PREFIX");
        if (curPrefix == nullptr || curPrefix[0] == '\0') {
            if (!QStandardPaths::findExecutable(QStringLiteral("systemd-run")).isEmpty()) {
                // Escape dms.service cgroup so restarting the shell does not kill launched apps.
                ::setenv("DMS_DEFAULT_LAUNCH_PREFIX", "systemd-run --user --scope", 1);
            }
        }
    }
}

std::string findQtBaseLibrary(const std::string& exeDir) {
    std::error_code ec;
    const fs::path siblingLib = fs::path(exeDir) / ".." / "lib" / "libdux-qt-base.so.0";
    std::vector<fs::path> candidates = {
        fs::path(exeDir) / "libdux-qt-base.so.0",
        fs::path(exeDir) / ".." / "build" / "dux-qt-base" / "src" / "libdux-qt-base.so.0",
    };
    // Let /usr/local/lib overrides beat the distro /usr/lib package when running from /usr/bin.
    if (!exeDir.empty() && fs::weakly_canonical(fs::path(exeDir) / ".." / "lib", ec) != "/usr/lib") {
        candidates.push_back(siblingLib);
    }
    candidates.push_back("/usr/local/lib/libdux-qt-base.so.0");
    candidates.push_back("/usr/lib/libdux-qt-base.so.0");
    candidates.push_back("/usr/lib64/libdux-qt-base.so.0");
    for (const auto& p : candidates) {
        if (fs::exists(p, ec)) {
            return p.string();
        }
    }
    return "libdux-qt-base.so.0";
}

int runEmbeddedQtBase(int argc, char** argv) {
    const std::string exeDir = resolveExeDir();
    const std::string libPath = findQtBaseLibrary(exeDir);
    void* handle = ::dlopen(libPath.c_str(), RTLD_LAZY | RTLD_LOCAL);
    if (handle == nullptr) {
        std::fprintf(stderr, "dms: failed to dlopen %s: %s\n", libPath.c_str(), ::dlerror());
        return 1;
    }

    auto* dqbMain = reinterpret_cast<DqbMainFn>(::dlsym(handle, "dqb_main"));
    if (dqbMain == nullptr) {
        std::fprintf(stderr, "dms: missing dqb_main symbol in %s\n", libPath.c_str());
        ::dlclose(handle);
        return 1;
    }

    std::vector<char*> args;
    args.reserve(static_cast<size_t>(argc + 1));
    args.push_back(const_cast<char*>("qs"));
    for (int i = 1; i < argc; ++i) {
        args.push_back(argv[i]);
    }
    args.push_back(nullptr);

    const int rc = dqbMain(static_cast<int>(args.size() - 1), args.data());
    ::dlclose(handle);
    return rc;
}

int launchShellRuntime(const LaunchOptions& opts) {
    const std::string exeDir = resolveExeDir();
    const std::string resolvedShell = resolveShellDir(opts.shellDir, exeDir);

    prepareShellEnvironment(opts, resolvedShell, exeDir);

    bool useUpstreamQs = opts.useQsChild;
    if (const char* envQs = std::getenv("DMS_QS_CHILD"); envQs != nullptr && std::string_view(envQs) == "1") {
        useUpstreamQs = true;
    }

    std::string targetExe;
    if (useUpstreamQs) {
        const QString qsExe = QStandardPaths::findExecutable(QStringLiteral("qs"));
        if (qsExe.isEmpty()) {
            std::fprintf(stderr, "dms: upstream 'qs' binary not found in PATH\n");
            return 1;
        }
        targetExe = qsExe.toStdString();
    } else {
        std::error_code ec;
        const fs::path selfExe = fs::read_symlink("/proc/self/exe", ec);
        targetExe = (!ec && !selfExe.empty()) ? selfExe.string() : "dms";
    }

    std::vector<std::string> storage;
    storage.push_back(targetExe);
    if (!useUpstreamQs) {
        storage.emplace_back("qs");
    }
    if (!resolvedShell.empty()) {
        storage.emplace_back("-p");
        storage.push_back(resolvedShell);
    }
    for (const auto& a : opts.extraArgs) {
        storage.push_back(a);
    }

    std::vector<char*> argv;
    argv.reserve(storage.size() + 1);
    for (auto& s : storage) {
        argv.push_back(s.data());
    }
    argv.push_back(nullptr);

    const pid_t uiPid = ::fork();
    if (uiPid < 0) {
        std::fprintf(stderr, "dms: failed to fork UI process\n");
        return 1;
    }
    if (uiPid == 0) {
        // Forked child executes `<self> qs -p <shell>` so pgrep / IPC PID discovery work identically to Go.
        ::execv(targetExe.c_str(), argv.data());
        _exit(127);
    }

    int status = 0;
    while (::waitpid(uiPid, &status, 0) < 0 && errno == EINTR) {
    }
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
        return 128 + WTERMSIG(status);
    }
    return 1;
}

}  // namespace dms::launcher
