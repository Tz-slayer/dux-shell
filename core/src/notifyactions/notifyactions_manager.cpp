#include "notifyactions/notifyactions_manager.hpp"

#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusReply>
#include <QProcess>
#include <QVariantMap>

#include <filesystem>

namespace dms::notifyactions {

namespace {

constexpr const char* kNotifyDest = "org.freedesktop.Notifications";
constexpr const char* kNotifyPath = "/org/freedesktop/Notifications";
constexpr const char* kNotifyIface = "org.freedesktop.Notifications";

}  // namespace

DbusNotificationClient::DbusNotificationClient(QObject* parent) : INotificationClient(parent) {
    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        return;
    }
    bus.connect(
        kNotifyDest,
        kNotifyPath,
        kNotifyIface,
        QStringLiteral("ActionInvoked"),
        this,
        SIGNAL(actionInvoked(uint32_t, QString)));
    bus.connect(
        kNotifyDest,
        kNotifyPath,
        kNotifyIface,
        QStringLiteral("NotificationClosed"),
        this,
        SIGNAL(notificationClosed(uint32_t, uint32_t)));
}

uint32_t DbusNotificationClient::send(const NotificationRequest& req, std::string* errOut) {
    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        if (errOut != nullptr) {
            *errOut = "session dbus unavailable";
        }
        return 0;
    }

    QStringList actions;
    for (const auto& a : req.actions) {
        actions << QString::fromStdString(a);
    }

    QDBusInterface iface(kNotifyDest, kNotifyPath, kNotifyIface, bus);
    QDBusReply<uint> reply = iface.call(
        QStringLiteral("Notify"),
        QStringLiteral("dms"),
        static_cast<uint>(0),
        QString::fromStdString(req.icon),
        QString::fromStdString(req.summary),
        QString::fromStdString(req.body),
        actions,
        QVariantMap{},
        req.timeoutMs);
    if (!reply.isValid()) {
        if (errOut != nullptr) {
            *errOut = reply.error().message().toStdString();
        }
        return 0;
    }
    return reply.value();
}

NotifyActionsManager::NotifyActionsManager(
    std::unique_ptr<INotificationClient> client, LaunchFn launcher, QObject* parent)
    : QObject(parent),
      client_(std::move(client)),
      launcher_(std::move(launcher)) {
    if (!launcher_) {
        launcher_ = [](const std::string& prog, const std::vector<std::string>& args) {
            QStringList qargs;
            for (const auto& a : args) {
                qargs << QString::fromStdString(a);
            }
            QProcess::startDetached(QString::fromStdString(prog), qargs);
        };
    }
    if (client_ != nullptr) {
        connect(client_.get(), &INotificationClient::actionInvoked, this, &NotifyActionsManager::onActionInvoked);
        connect(
            client_.get(),
            &INotificationClient::notificationClosed,
            this,
            &NotifyActionsManager::onNotificationClosed);
    }
}

void NotifyActionsManager::watchPath(uint32_t id, std::string path) {
    watched_[id] = PendingAction{.path = std::move(path), .argv = {}};
}

void NotifyActionsManager::watchCommand(uint32_t id, std::vector<std::string> argv) {
    watched_[id] = PendingAction{.path = {}, .argv = std::move(argv)};
}

void NotifyActionsManager::onActionInvoked(uint32_t id, const QString&) {
    auto it = watched_.find(id);
    if (it == watched_.end()) {
        return;
    }
    const PendingAction action = std::move(it->second);
    watched_.erase(it);

    if (!action.path.empty()) {
        launcher_("xdg-open", {action.path});
    } else if (!action.argv.empty()) {
        std::vector<std::string> args(action.argv.begin() + 1, action.argv.end());
        launcher_(action.argv.front(), args);
    }
}

void NotifyActionsManager::onNotificationClosed(uint32_t id, uint32_t) {
    watched_.erase(id);
}

void NotifyActionsManager::registerIpc(ipc::IpcServer& server) {
    server.router().handlePrefix("notify.", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        if (req.method == "notify.watchAction") {
            const auto id = ipc::json::getInt(req.params, "id");
            const auto path = ipc::json::getStr(req.params, "path");
            if (!id.has_value() || *id <= 0) {
                conn.respondError(req.id, "invalid id parameter");
                return;
            }
            if (!path.has_value() || path->empty()) {
                conn.respondError(req.id, "invalid path parameter");
                return;
            }
            watchPath(static_cast<uint32_t>(*id), std::string(*path));
            conn.respondWith(req.id, [](ipc::JsonMutDoc& doc) { return yyjson_mut_str(doc.raw(), "ok"); });
            return;
        }

        if (req.method == "notify.send") {
            if (client_ == nullptr) {
                conn.respondError(req.id, "notification client unavailable");
                return;
            }
            const auto summary = ipc::json::getStr(req.params, "summary");
            if (!summary.has_value() || summary->empty()) {
                conn.respondError(req.id, "invalid summary parameter");
                return;
            }
            NotificationRequest nreq;
            nreq.summary.assign(*summary);
            nreq.body = std::string(ipc::json::getStr(req.params, "body").value_or(""));
            nreq.icon = std::string(ipc::json::getStr(req.params, "icon").value_or(""));
            const auto label = ipc::json::getStr(req.params, "actionLabel");
            std::vector<std::string> actionArgs;
            if (req.params != nullptr && yyjson_is_obj(req.params)) {
                if (yyjson_val* arr = yyjson_obj_get(req.params, "actionArgs"); arr != nullptr && yyjson_is_arr(arr)) {
                    size_t idx = 0, max = 0;
                    yyjson_val* item = nullptr;
                    yyjson_arr_foreach(arr, idx, max, item) {
                        if (yyjson_is_str(item) && yyjson_get_len(item) > 0) {
                            actionArgs.emplace_back(yyjson_get_str(item), yyjson_get_len(item));
                        }
                    }
                }
            }

            std::vector<std::string> fullArgv;
            if (label.has_value() && !label->empty() && !actionArgs.empty()) {
                std::error_code ec;
                const auto selfExe = std::filesystem::read_symlink("/proc/self/exe", ec);
                fullArgv.push_back((!ec && !selfExe.empty()) ? selfExe.string() : std::string("dms-backend"));
                fullArgv.insert(fullArgv.end(), actionArgs.begin(), actionArgs.end());
                nreq.actions = {"default", std::string(*label)};
            }

            std::string err;
            const uint32_t nid = client_->send(nreq, &err);
            if (!err.empty()) {
                conn.respondError(req.id, err);
                return;
            }
            if (!fullArgv.empty() && nid != 0) {
                watchCommand(nid, std::move(fullArgv));
            }
            conn.respondWith(req.id, [nid](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                doc.addUInt(obj, "id", nid);
                return obj;
            });
            return;
        }

        conn.respondError(req.id, "unknown method");
    });
}

}  // namespace dms::notifyactions
