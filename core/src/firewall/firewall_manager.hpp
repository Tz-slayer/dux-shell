#pragma once

#include "ipc/ipc_server.hpp"

#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QThread>
#include <QTimer>

#include <memory>

namespace dms::firewall {

struct Error {
    QString message;
    bool dismissed = false;
};

QJsonValue success(bool done = true);
QString systemExecutable(const QString& name);

class Backend {
public:
    virtual ~Backend() = default;
    virtual QString name() const = 0;
    virtual bool running() const = 0;
    virtual QJsonObject state() const = 0;
    virtual QJsonValue execute(const QString& method, const QJsonObject& args) = 0;
    virtual bool authorizationValid() const { return true; }
    virtual void clearServiceCache() {}
    virtual void cancel() {}
};

std::unique_ptr<Backend> makeFirewalldBackend();
std::unique_ptr<Backend> makeUfwBackend();
int runUfwHelper();

class FirewallManager final : public QObject {
    Q_OBJECT

public:
    FirewallManager();
    FirewallManager(std::unique_ptr<Backend> firewalld, std::unique_ptr<Backend> ufw);
    ~FirewallManager() override;

    void registerIpc(ipc::IpcServer& server);

private slots:
    void scheduleRefresh();
    void reloadServices();

private:
    class Worker;
    void queueRefresh();
    void checkAuthorization();
    void handle(ipc::ConnWriter& conn, const ipc::Request& request);
    void publish(const QJsonObject& state);

    Worker* worker_;
    QThread thread_;
    QPointer<ipc::IpcServer> server_;
    QJsonObject lastState_;
    QTimer refreshTimer_;
    QTimer relockTimer_;
    int inflight_ = 0;
    bool refreshPending_ = false;
};

}  // namespace dms::firewall
