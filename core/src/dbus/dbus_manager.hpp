#pragma once

#include "ipc/ipc_server.hpp"

#include <QDBusMessage>
#include <QObject>
#include <QVariant>

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace dms::dbus {

struct SignalSub {
    std::string id;
    std::string bus;
    std::string sender;
    std::string path;
    std::string interface;
    std::string member;
    std::string clientId;
    uint64_t connId = 0;
};

/// Generic D-Bus RPC & signal subscription bridge for QML plugins and services.
class DbusManager : public QObject {
    Q_OBJECT

public:
    explicit DbusManager(QObject* parent = nullptr);

    void registerIpc(ipc::IpcServer& server);

    static yyjson_mut_val* variantToJson(ipc::JsonMutDoc& doc, const QVariant& v);
    static QVariant jsonToVariant(yyjson_val* v);

public slots:
    void onSystemSignal(const QDBusMessage& msg);
    void onSessionSignal(const QDBusMessage& msg);

private:
    void dispatchSignal(const std::string& busName, const QDBusMessage& msg);

    uint64_t nextSubId_ = 1;
    std::unordered_map<std::string, SignalSub> subs_;
    ipc::IpcServer* ipcServer_ = nullptr;
};

}  // namespace dms::dbus
