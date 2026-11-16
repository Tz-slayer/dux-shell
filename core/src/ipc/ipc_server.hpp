#pragma once

#include "ipc/ipc_router.hpp"
#include "ipc/ipc_types.hpp"

#include <QLocalServer>
#include <QLocalSocket>
#include <QObject>

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace dms::ipc {

/// Event-driven Unix domain socket server speaking DMS NDJSON request/subscription protocol.
/// Designed for 24/7 operation with bounded per-client buffers, single-serialization fan-out,
/// and zero-polling QSocketNotifier/QLocalServer dispatch.
class IpcServer : public QObject {
    Q_OBJECT

public:
    using BuildDataFn = std::function<yyjson_mut_val*(JsonMutDoc& doc)>;
    using SubscriptionLifecycleCb = std::function<void(std::string_view service, size_t subscriberCount)>;

    struct Config {
        std::string cliVersion = "cpp-dev";
        size_t maxLineBytes = 4ULL * 1024ULL * 1024ULL;
        qint64 maxWriteBacklogBytes = 2LL * 1024LL * 1024LL;
    };

    explicit IpcServer(QObject* parent = nullptr);
    explicit IpcServer(Config config, QObject* parent = nullptr);
    ~IpcServer() override;

    bool listen(const std::string& socketPath);
    void close();

    [[nodiscard]] bool isListening() const { return server_.isListening(); }
    [[nodiscard]] std::string socketPath() const { return socketPath_; }

    IpcRouter& router() noexcept { return router_; }
    const IpcRouter& router() const noexcept { return router_; }

    void setCapabilities(std::vector<std::string> capabilities);
    void addCapability(std::string capability);
    [[nodiscard]] ServerInfo serverInfo() const;

    /// Registers a snapshot builder called immediately when a client subscribes to `service`.
    void registerSubscriptionService(std::string service, BuildDataFn snapshotFn);

    /// Optional hook invoked whenever the subscriber count for a service changes (enables Ref-style gating).
    void setSubscriptionLifecycleCallback(SubscriptionLifecycleCb cb);

    /// Broadcasts a service event to all matching subscribers, serializing JSON once per event.
    void publishEvent(const std::string& service, const BuildDataFn& buildData);

    /// Thread-safe event publish queued onto the server's QObject thread.
    void postEvent(std::string service, BuildDataFn buildData);

    /// Sends a deferred JSON result/error to a still-connected client by connectionId().
    bool respondAsync(uint64_t connId, const RequestId& id, const BuildDataFn& buildResult);
    bool respondAsyncError(uint64_t connId, const RequestId& id, std::string_view message);
    void postRespondAsync(uint64_t connId, RequestId id, BuildDataFn buildResult);

    /// Broadcasts updated server capabilities/info to all active subscribers on the "server" service.
    void notifyCapabilityChange();

    [[nodiscard]] size_t subscriberCount() const noexcept { return subscribers_.size(); }
    [[nodiscard]] size_t subscriberCountFor(std::string_view service) const noexcept;

signals:
    void shellReadyReceived(quint32 pid);

private:
    class SocketConnWriter;
    struct ClientState;
    struct SubscriberEntry {
        ClientState* client = nullptr;
        RequestId id;
        bool subscribeAll = false;
        std::vector<std::string> services;
    };

    void installBuiltinRoutes();
    void onNewConnection();
    void onClientReadyRead(ClientState* client);
    void onClientDisconnected(ClientState* client);
    void processLine(ClientState* client, std::string_view line);
    void handleSubscribe(ClientState* client, const Request& req);
    void sendServiceEvent(ClientState* client, const RequestId& id, std::string_view service, const BuildDataFn& buildData);

    static bool matchesService(const SubscriberEntry& sub, std::string_view service) noexcept;
    static std::string serializeServiceEvent(const RequestId& id, std::string_view service, const BuildDataFn& buildData);
    static void appendServerInfo(JsonMutDoc& doc, yyjson_mut_val* obj, const ServerInfo& info);

    Config config_;
    QLocalServer server_;
    std::string socketPath_;
    IpcRouter router_;
    std::vector<std::string> capabilities_;
    uint64_t nextConnId_ = 1;
    std::unordered_map<QLocalSocket*, std::unique_ptr<ClientState>> clients_;
    std::unordered_map<uint64_t, ClientState*> clientsById_;
    std::vector<SubscriberEntry> subscribers_;
    std::unordered_map<std::string, BuildDataFn, TransparentStringHash, std::equal_to<>> snapshotBuilders_;
    SubscriptionLifecycleCb lifecycleCb_;
};

}  // namespace dms::ipc
