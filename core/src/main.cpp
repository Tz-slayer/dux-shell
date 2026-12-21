#include "cli/cli_commands.hpp"
#include "dgop/sysmon_helper.hpp"
#include "launcher/qtbase_runner.hpp"
#include "server/backend_runtime.hpp"

#include <QCoreApplication>
#include <QSocketNotifier>
#include <QStandardPaths>

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

namespace {

int gSignalFds[2] = {-1, -1};

void handleSignalCode(int sig) {
    char code = 'T';
    if (sig == SIGUSR1) {
        code = 'R';
    } else if (sig == SIGCHLD) {
        code = 'C';
    }
    const ssize_t ignored = ::write(gSignalFds[0], &code, 1);
    (void)ignored;
}

std::string serveSocketPath() {
    const char* runtime = std::getenv("XDG_RUNTIME_DIR");
    const std::string base = (runtime != nullptr && runtime[0] != '\0') ? runtime : "/tmp";
    return base + "/dms-" + std::to_string(::getpid()) + ".sock";
}

pid_t spawnUiChild(const dms::launcher::LaunchOptions& opts) {
    std::error_code ec;
    const fs::path selfExe = fs::read_symlink("/proc/self/exe", ec);
    const std::string exeDir = (!ec && selfExe.has_parent_path()) ? selfExe.parent_path().string() : ".";
    const std::string resolvedShell = dms::launcher::resolveShellDir(opts.shellDir, exeDir);

    dms::launcher::prepareShellEnvironment(opts, resolvedShell, exeDir);

    bool useUpstreamQs = opts.useQsChild;
    if (const char* envQs = std::getenv("DMS_QS_CHILD"); envQs != nullptr && std::string_view(envQs) == "1") {
        useUpstreamQs = true;
    }

    std::string targetExe;
    if (useUpstreamQs) {
        const QString qsExe = QStandardPaths::findExecutable(QStringLiteral("qs"));
        if (qsExe.isEmpty()) {
            std::fprintf(stderr, "dms: upstream 'qs' binary not found in PATH\n");
            return -1;
        }
        targetExe = qsExe.toStdString();
    } else {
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

    const pid_t pid = ::fork();
    if (pid == 0) {
        ::prctl(PR_SET_PDEATHSIG, SIGTERM);
        ::execv(targetExe.c_str(), argv.data());
        _exit(127);
    }
    return pid;
}

}  // namespace

int main(int argc, char* argv[]) {
    // Prevent client disconnects mid-write from terminating the 24/7 backend or supervisor.
    std::signal(SIGPIPE, SIG_IGN);

    // Handle `qs` and `sysmon-helper` before constructing QCoreApplication so the runtime entry point or NDJSON pipe owns the loop cleanly.
    if (argc >= 2 && std::string_view(argv[1]) == "qs") {
        return dms::launcher::runEmbeddedQtBase(argc - 1, argv + 1);
    }
    if (argc >= 2 && std::string_view(argv[1]) == "sysmon-helper") {
        return dms::dgop::runSysmonHelper();
    }

    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("dms"));
    QCoreApplication::setApplicationVersion(QStringLiteral("0.5.0-cpp"));

    if (argc >= 2 && std::string_view(argv[1]) == "firewall-helper") {
        return argc == 2 ? dms::firewall::runUfwHelper() : 2;
    }

    const bool isRunMode = (argc >= 2 && std::string_view(argv[1]) == "run");
    std::string sockOverride;
    std::string shellDir;
    if (const char* envDir = std::getenv("DMS_SHELL_DIR"); envDir != nullptr && envDir[0] != '\0') {
        shellDir = envDir;
    }
    bool useQsChild = false;
    bool sessionManaged = false;
    std::vector<std::string> posArgs;
    std::vector<std::string> uiExtraArgs;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (!isRunMode) {
            if (arg == "-h" || arg == "--help") {
                std::fprintf(
                    stdout,
                    "Usage: dms [-s|--socket <path>] <command> [args...]\n"
                    "Commands: serve | run | qs | version | ping | call | completion | config | autostart | brightness | clipboard | notify | qr | dank16 | matugen | randr | dpms | doctor | ipc | backup | kill | restart | systemd | open | trash | plugins | themes | color | screenshot | keybinds | windowrules | greeter | update\n");
                return 0;
            }
            if (arg == "-v" || arg == "--version") {
                std::fprintf(stdout, "dms 0.5.0-cpp\n");
                return 0;
            }
        }
        if ((arg == "-s" || arg == "--socket") && i + 1 < argc) {
            sockOverride = argv[++i];
            continue;
        }
        if (arg.starts_with("--socket=")) {
            sockOverride = std::string(arg.substr(9));
            continue;
        }
        if (isRunMode) {
            if (i == 1 && arg == "run") {
                continue;
            }
            if ((arg == "-c" || arg == "--config") && i + 1 < argc) {
                shellDir = argv[++i];
                continue;
            }
            if (arg == "--qs-child") {
                useQsChild = true;
                continue;
            }
            if (arg == "--session") {
                sessionManaged = true;
                continue;
            }
            if (arg == "-d" || arg == "--daemon") {
                continue;
            }
            uiExtraArgs.emplace_back(arg);
            continue;
        }
        posArgs.emplace_back(arg);
    }

    if (!isRunMode) {
        if (auto rc = dms::cli::dispatchSubcommand(posArgs, sockOverride); rc.has_value()) {
            return *rc;
        }
    }

    const std::string sockPath = !sockOverride.empty() ? sockOverride : serveSocketPath();
    pid_t uiPid = -1;
    int exitCode = 0;

    if (::socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, gSignalFds) == 0) {
        struct sigaction sa {};
        sa.sa_handler = handleSignalCode;
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = SA_RESTART;
        ::sigaction(SIGINT, &sa, nullptr);
        ::sigaction(SIGTERM, &sa, nullptr);
        ::sigaction(SIGUSR1, &sa, nullptr);
        ::sigaction(SIGCHLD, &sa, nullptr);

        auto* sigNotifier = new QSocketNotifier(gSignalFds[1], QSocketNotifier::Read, &app);
        QObject::connect(sigNotifier, &QSocketNotifier::activated, &app, [&]() {
            char buf[32];
            while (true) {
                const ssize_t n = ::read(gSignalFds[1], buf, sizeof(buf));
                if (n <= 0) {
                    break;
                }
                for (ssize_t i = 0; i < n; ++i) {
                    if (buf[i] == 'T') {
                        app.quit();
                    } else if (buf[i] == 'R' && uiPid > 0) {
                        ::kill(uiPid, SIGUSR1);
                    } else if (buf[i] == 'C' && uiPid > 0) {
                        int st = 0;
                        if (::waitpid(uiPid, &st, WNOHANG) == uiPid) {
                            uiPid = -1;
                            if (WIFEXITED(st)) {
                                exitCode = WEXITSTATUS(st);
                            } else if (WIFSIGNALED(st)) {
                                exitCode = 128 + WTERMSIG(st);
                            }
                            app.quit();
                        }
                    }
                }
            }
        });
    }

    // Run BackendRuntime directly in MAINPID so systemd Type=notify (NotifyAccess=main) receives READY=1.
    dms::server::BackendRuntime runtime("0.5.0-cpp");
    if (!runtime.listen(sockPath)) {
        std::fprintf(stderr, "dms: failed to listen on %s\n", sockPath.c_str());
        return 1;
    }

    if (!isRunMode) {
        std::fprintf(stdout, "dms-backend listening on %s\n", sockPath.c_str());
        std::fflush(stdout);
    } else {
        uiPid = spawnUiChild(dms::launcher::LaunchOptions{
            .shellDir = shellDir,
            .socketPath = sockPath,
            .useQsChild = useQsChild,
            .sessionManaged = sessionManaged,
            .extraArgs = std::move(uiExtraArgs),
        });
        if (uiPid < 0) {
            runtime.stop();
            return 1;
        }
    }

    const int appRc = app.exec();
    if (uiPid > 0) {
        ::kill(uiPid, SIGTERM);
        int st = 0;
        ::waitpid(uiPid, &st, 0);
        uiPid = -1;
    }
    runtime.stop();
    if (gSignalFds[0] >= 0) {
        ::close(gSignalFds[0]);
    }
    if (gSignalFds[1] >= 0) {
        ::close(gSignalFds[1]);
    }
    std::error_code rmEc;
    fs::remove(sockPath, rmEc);
    return isRunMode ? exitCode : appRc;
}
