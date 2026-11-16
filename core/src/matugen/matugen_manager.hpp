#pragma once

#include "ipc/ipc_server.hpp"

#include <QObject>
#include <QProcess>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace dms::matugen {

struct Options {
    std::string kind;
    std::string value;
    std::string mode;
    std::string matugenType;
    double contrast = 0.0;
};

struct Waiter {
    uint64_t connId = 0;
    ipc::RequestId reqId;
};

/// Single-flight / latest-wins async matugen runner with non-blocking IPC queueing.
class MatugenManager : public QObject {
    Q_OBJECT

public:
    using RunFn = std::function<void(const Options& opts, std::function<void(bool ok, std::string err)> done)>;

    explicit MatugenManager(RunFn runner = {}, QObject* parent = nullptr);
    ~MatugenManager() override;

    [[nodiscard]] bool isRunning() const noexcept { return running_; }
    [[nodiscard]] bool hasPending() const noexcept { return pending_.has_value(); }
    [[nodiscard]] bool supportsSmart() const noexcept { return smartSupported_; }

    void submit(const Options& opts, std::optional<Waiter> waiter);
    void registerIpc(ipc::IpcServer& server);

private:
    void startNext();
    void finishCurrent(bool ok, const std::string& err);

    RunFn runner_;
    bool smartSupported_ = false;
    bool running_ = false;
    std::vector<Waiter> activeWaiters_;
    std::optional<Options> pending_;
    std::vector<Waiter> pendingWaiters_;
    QProcess* activeProc_ = nullptr;
    ipc::IpcServer* ipcServer_ = nullptr;
};

}  // namespace dms::matugen
