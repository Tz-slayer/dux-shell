#pragma once

#include "ipc/ipc_server.hpp"

#include <QObject>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace dms::depthscape {

struct AnalyzeRequest {
    std::string output;
    std::string wallpaper;
    double threshold = 0.3;
    double feather = 0.08;
    std::string model = "small";
    bool spatial = false;
    std::string spatialModel = "isnet-anime";
    int maxDimension = 0;
};

struct OutputState {
    AnalyzeRequest request;
    std::string status = "pending";
    std::string resultJson;
    std::string error;
    uint64_t generation = 0;
};

struct State {
    std::map<std::string, OutputState> outputs;
};

struct EngineInfo {
    std::string path;
    bool spatialSupported = false;
};

/// Single-flight per-output wallpaper depth/spatial analyzer managing depthscape-engine subprocesses.
class DepthscapeManager : public QObject {
    Q_OBJECT

public:
    using CancelSignal = std::function<bool()>;
    using RunnerFn = std::function<bool(
        const AnalyzeRequest& req,
        const std::atomic<bool>& canceled,
        int cancelReadFd,
        std::string* resultJsonOut,
        std::string* errOut)>;
    using CommandFn = std::function<bool(
        const std::vector<std::string>& args,
        const std::atomic<bool>& canceled,
        int cancelReadFd,
        std::string* resultJsonOut,
        std::string* errOut)>;

    explicit DepthscapeManager(
        RunnerFn runner = {},
        CommandFn commandRunner = {},
        QObject* parent = nullptr);
    ~DepthscapeManager() override;

    static std::optional<EngineInfo> resolveEngine(std::string* errOut = nullptr);
    static bool engineAvailable();
    static bool spatialAvailable();
    static std::vector<std::string> engineCandidates(
        std::string_view dataHome,
        std::string_view configHome,
        std::string_view homeDir,
        const std::function<std::string(std::string_view)>& pathLookup);
    static bool validateRequest(const AnalyzeRequest& req, std::string* errOut);

    bool submit(AnalyzeRequest req, std::string* errOut = nullptr);
    void cancel(std::string_view output);
    void stop();
    [[nodiscard]] State getState() const;

    void registerIpc(ipc::IpcServer& server);
    static void serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const State& st);

private:
    struct AuxJob {
        uint64_t connId = 0;
        ipc::RequestId reqId;
        std::vector<std::string> args;
    };

    void workerLoop();
    void auxLoop();
    void notifyCancelPipe();
    void publishState();

    RunnerFn runner_;
    CommandFn commandRunner_;

    mutable std::mutex mu_;
    std::condition_variable cv_;
    State state_;
    std::map<std::string, AnalyzeRequest> pending_;
    std::deque<std::string> order_;
    std::string activeOutput_;
    uint64_t generation_ = 0;
    bool closed_ = false;

    std::atomic<bool> activeCancel_{false};
    int cancelPipe_[2] = {-1, -1};

    std::mutex auxMu_;
    std::condition_variable auxCv_;
    std::deque<AuxJob> auxQueue_;
    bool auxClosed_ = false;
    std::atomic<bool> auxCancel_{false};
    int auxCancelPipe_[2] = {-1, -1};

    std::thread workerThread_;
    std::thread auxThread_;
    ipc::IpcServer* ipcServer_ = nullptr;
};

}  // namespace dms::depthscape
