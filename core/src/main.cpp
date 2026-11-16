#include "cli/cli_commands.hpp"
#include "ipc/json_codec.hpp"
#include "launcher/qtbase_runner.hpp"
#include "server/backend_runtime.hpp"

#include <QCoreApplication>
#include <QLocalSocket>
#include <QSocketNotifier>
#include <QStandardPaths>

#include <chrono>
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
#include <thread>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

namespace {

int gSignalFds[2] = {-1, -1};

void handlePosixSignal(int) {
    const char byte = 1;
    const ssize_t ignored = ::write(gSignalFds[0], &byte, sizeof(byte));
    (void)ignored;
}

std::string serveSocketPath() {
    const char* runtime = std::getenv("XDG_RUNTIME_DIR");
    const std::string base = (runtime != nullptr && runtime[0] != '\0') ? runtime : "/tmp";
    return base + "/dms-" + std::to_string(::getpid()) + ".sock";
}

int runSupervisorMode(int argc, char* argv[]) {
    std::string sockPath = serveSocketPath();
    std::string shellDir;
    if (const char* envDir = std::getenv("DMS_SHELL_DIR"); envDir != nullptr && envDir[0] != '\0') {
        shellDir = envDir;
    }
    bool useQsChild = false;
    std::vector<std::string> extraArgs;

    for (int i = 2; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if ((arg == "-s" || arg == "--socket") && i + 1 < argc) {
            sockPath = argv[++i];
        } else if ((arg == "-c" || arg == "--config") && i + 1 < argc) {
            shellDir = argv[++i];
        } else if (arg == "--qs-child") {
            useQsChild = true;
        } else {
            extraArgs.emplace_back(arg);
        }
    }

    std::error_code ec;
    const fs::path selfExe = fs::read_symlink("/proc/self/exe", ec);
    const std::string exePath = (!ec && !selfExe.empty()) ? selfExe.string() : std::string(argv[0]);

    const pid_t child = ::fork();
    if (child < 0) {
        std::fprintf(stderr, "dms-backend: fork failed\n");
        return 1;
    }
    if (child == 0) {
        // Ensure the headless backend daemon exits cleanly if the UI host dies unexpectedly.
        ::prctl(PR_SET_PDEATHSIG, SIGTERM);
        char* childArgv[] = {
            const_cast<char*>(exePath.c_str()),
            const_cast<char*>("serve"),
            const_cast<char*>("--socket"),
            const_cast<char*>(sockPath.c_str()),
            nullptr,
        };
        ::execv(exePath.c_str(), childArgv);
        _exit(127);
    }

    bool ready = false;
    for (int attempt = 0; attempt < 200; ++attempt) {
        if (fs::exists(sockPath, ec)) {
            ready = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (!ready) {
        std::fprintf(stderr, "dms-backend: backend socket did not appear at %s\n", sockPath.c_str());
        ::kill(child, SIGTERM);
        ::waitpid(child, nullptr, 0);
        return 1;
    }

    const int rc = dms::launcher::launchShellRuntime(dms::launcher::LaunchOptions{
        .shellDir = shellDir,
        .socketPath = sockPath,
        .useQsChild = useQsChild,
        .extraArgs = std::move(extraArgs),
    });

    ::kill(child, SIGTERM);
    ::waitpid(child, nullptr, 0);
    return rc;
}

}  // namespace

int main(int argc, char* argv[]) {
    // Prevent client disconnects mid-write from terminating the 24/7 backend or supervisor.
    std::signal(SIGPIPE, SIG_IGN);

    // Handle `qs` and `run` before constructing QCoreApplication so dqb_main can own QGuiApplication.
    if (argc >= 2 && std::string_view(argv[1]) == "qs") {
        return dms::launcher::runEmbeddedQtBase(argc - 1, argv + 1);
    }
    if (argc >= 2 && std::string_view(argv[1]) == "run") {
        return runSupervisorMode(argc, argv);
    }

    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("dms-backend"));
    QCoreApplication::setApplicationVersion(QStringLiteral("0.5.0-cpp"));

    std::string sockOverride;
    std::vector<std::string> posArgs;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "-h" || arg == "--help") {
            std::fprintf(
                stdout,
                "Usage: dms-backend [-s|--socket <path>] <command> [args...]\n"
                "Commands: serve | run | version | ping | call | brightness | clipboard | notify | qr | dank16 | randr | dpms | doctor | ipc | backup | kill\n");
            return 0;
        }
        if (arg == "-v" || arg == "--version") {
            std::fprintf(stdout, "dms-backend 0.5.0-cpp\n");
            return 0;
        }
        if ((arg == "-s" || arg == "--socket") && i + 1 < argc) {
            sockOverride = argv[++i];
            continue;
        }
        if (arg.starts_with("--socket=")) {
            sockOverride = std::string(arg.substr(9));
            continue;
        }
        posArgs.emplace_back(arg);
    }

    if (auto rc = dms::cli::dispatchSubcommand(posArgs, sockOverride); rc.has_value()) {
        return *rc;
    }
    const std::string sockPath = !sockOverride.empty() ? sockOverride : serveSocketPath();

    if (::socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, gSignalFds) == 0) {
        struct sigaction sa {};
        sa.sa_handler = handlePosixSignal;
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = SA_RESTART;
        ::sigaction(SIGINT, &sa, nullptr);
        ::sigaction(SIGTERM, &sa, nullptr);
        auto* sigNotifier = new QSocketNotifier(gSignalFds[1], QSocketNotifier::Read, &app);
        QObject::connect(sigNotifier, &QSocketNotifier::activated, &app, [&app]() {
            char buf[16];
            while (::read(gSignalFds[1], buf, sizeof(buf)) > 0) {
            }
            app.quit();
        });
    }

    dms::server::BackendRuntime runtime("0.5.0-cpp");
    if (!runtime.listen(sockPath)) {
        std::fprintf(stderr, "dms-backend: failed to listen on %s\n", sockPath.c_str());
        return 1;
    }

    std::fprintf(stdout, "dms-backend listening on %s\n", sockPath.c_str());
    std::fflush(stdout);

    const int rc = app.exec();
    runtime.stop();
    if (gSignalFds[0] >= 0) {
        ::close(gSignalFds[0]);
    }
    if (gSignalFds[1] >= 0) {
        ::close(gSignalFds[1]);
    }
    std::error_code rmEc;
    fs::remove(sockPath, rmEc);
    return rc;
}
