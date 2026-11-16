#include "dgop/low_prio_worker.hpp"
#include "dgop/proc_sampler.hpp"
#include "ipc/ipc_server.hpp"
#include "ipc/json_codec.hpp"

#include <QCoreApplication>
#include <QTemporaryDir>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <sys/socket.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>

namespace {

long readSelfVmRssKb() {
    std::ifstream in("/proc/self/status");
    std::string line;
    while (std::getline(in, line)) {
        if (line.starts_with("VmRSS:")) {
            long kb = 0;
            if (std::sscanf(line.c_str(), "VmRSS: %ld kB", &kb) == 1) {
                return kb;
            }
        }
    }
    return -1;
}

int connectUnixSocket(const std::string& path) {
    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return -1;
    }
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    if (path.size() >= sizeof(addr.sun_path)) {
        ::close(fd);
        return -1;
    }
    std::memcpy(addr.sun_path, path.data(), path.size());
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

std::string roundTripRaw(int fd, const std::string& req) {
    std::string payload = req;
    payload.push_back('\n');
    size_t sent = 0;
    while (sent < payload.size()) {
        const ssize_t n = ::write(fd, payload.data() + sent, payload.size() - sent);
        if (n <= 0) {
            return {};
        }
        sent += static_cast<size_t>(n);
    }

    std::string line;
    char buf[4096];
    while (true) {
        const ssize_t n = ::read(fd, buf, sizeof(buf));
        if (n <= 0) {
            return {};
        }
        line.append(buf, static_cast<size_t>(n));
        if (!line.empty() && line.back() == '\n') {
            return line;
        }
    }
}

}  // namespace

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    QTemporaryDir dir;
    if (!dir.isValid()) {
        return 1;
    }

    const std::string sockPath = (dir.path() + "/bench.sock").toStdString();
    dms::ipc::IpcServer server;
    dms::dgop::LowPrioWorker worker;
    dms::dgop::ProcSampler sampler;
    sampler.registerRoutes(server.router(), worker);
    if (!server.listen(sockPath)) {
        std::fprintf(stderr, "Failed to listen on %s\n", sockPath.c_str());
        return 1;
    }

    int exitCode = 0;
    std::thread clientThread([&]() {
        const int fd = connectUnixSocket(sockPath);
        if (fd < 0) {
            std::fprintf(stderr, "Failed to connect\n");
            exitCode = 1;
            QMetaObject::invokeMethod(&app, &QCoreApplication::quit, Qt::QueuedConnection);
            return;
        }

        constexpr int kPingIters = 10000;
        const auto pingStart = std::chrono::steady_clock::now();
        for (int i = 0; i < kPingIters; ++i) {
            const std::string resp = roundTripRaw(fd, R"({"id":1,"method":"ping"})");
            if (resp.find("pong") == std::string::npos) {
                std::fprintf(stderr, "Unexpected ping response: %s\n", resp.c_str());
                exitCode = 1;
                break;
            }
        }
        const auto pingUs =
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - pingStart).count();

        constexpr int kMetaIters = 2000;
        const auto metaStart = std::chrono::steady_clock::now();
        for (int i = 0; i < kMetaIters; ++i) {
            const std::string resp =
                roundTripRaw(fd, R"({"id":2,"method":"dgop.meta","params":{"modules":["cpu","memory"]}})");
            auto doc = dms::ipc::JsonDoc::parse(resp);
            if (!doc.valid() || yyjson_obj_get(doc.root(), "result") == nullptr) {
                std::fprintf(stderr, "Invalid dgop.meta response\n");
                exitCode = 1;
                break;
            }
        }
        const auto metaUs =
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - metaStart).count();

        const long rssKb = readSelfVmRssKb();
        std::printf(
            "ping: %d iters in %.2f ms (%.1f us/op, %.0f req/s)\n",
            kPingIters,
            static_cast<double>(pingUs) / 1000.0,
            static_cast<double>(pingUs) / kPingIters,
            (static_cast<double>(kPingIters) * 1e6) / static_cast<double>(pingUs));
        std::printf(
            "dgop.meta(cpu+memory): %d iters in %.2f ms (%.1f us/op, %.0f req/s)\n",
            kMetaIters,
            static_cast<double>(metaUs) / 1000.0,
            static_cast<double>(metaUs) / kMetaIters,
            (static_cast<double>(kMetaIters) * 1e6) / static_cast<double>(metaUs));
        std::printf("process VmRSS: %ld kB\n", rssKb);

        ::close(fd);
        QMetaObject::invokeMethod(&app, &QCoreApplication::quit, Qt::QueuedConnection);
    });

    app.exec();
    clientThread.join();
    return exitCode;
}
