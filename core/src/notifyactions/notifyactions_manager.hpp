#pragma once

#include "ipc/ipc_server.hpp"

#include <QObject>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace dms::notifyactions {

struct NotificationRequest {
    std::string summary;
    std::string body;
    std::string icon;
    int32_t timeoutMs = 5000;
    std::vector<std::string> actions;
};

class INotificationClient : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;
    ~INotificationClient() override = default;

    virtual uint32_t send(const NotificationRequest& req, std::string* errOut = nullptr) = 0;

signals:
    void actionInvoked(uint32_t id, const QString& actionKey);
    void notificationClosed(uint32_t id, uint32_t reason);
};

class DbusNotificationClient final : public INotificationClient {
    Q_OBJECT

public:
    explicit DbusNotificationClient(QObject* parent = nullptr);
    uint32_t send(const NotificationRequest& req, std::string* errOut = nullptr) override;
};

/// Sends desktop notifications via org.freedesktop.Notifications and runs watched actions when clicked.
class NotifyActionsManager : public QObject {
    Q_OBJECT

public:
    using LaunchFn = std::function<void(const std::string& targetOrProgram, const std::vector<std::string>& args)>;

    explicit NotifyActionsManager(
        std::unique_ptr<INotificationClient> client = nullptr,
        LaunchFn launcher = nullptr,
        QObject* parent = nullptr);

    void watchPath(uint32_t id, std::string path);
    void watchCommand(uint32_t id, std::vector<std::string> argv);
    void registerIpc(ipc::IpcServer& server);

private slots:
    void onActionInvoked(uint32_t id, const QString& actionKey);
    void onNotificationClosed(uint32_t id, uint32_t reason);

private:
    struct PendingAction {
        std::string path;
        std::vector<std::string> argv;
    };

    std::unique_ptr<INotificationClient> client_;
    LaunchFn launcher_;
    std::unordered_map<uint32_t, PendingAction> watched_;
};

}  // namespace dms::notifyactions
