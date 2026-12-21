#include "firewall/firewall_manager.hpp"

#include "firewall/firewall_rules.hpp"

#include <QDBusConnection>
#include <QDBusServiceWatcher>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QJsonDocument>

namespace dms::firewall {

namespace {

constexpr auto service = "org.fedoraproject.FirewallD1";
constexpr int maxPending = 16;

yyjson_mut_val* jsonValue(ipc::JsonMutDoc& doc, const QJsonValue& value) {
    const auto bytes = value.isArray() ? QJsonDocument(value.toArray()).toJson(QJsonDocument::Compact)
                                      : QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact);
    const auto parsed = ipc::JsonDoc::parse({bytes.constData(), static_cast<size_t>(bytes.size())});
    return yyjson_val_mut_copy(doc.raw(), parsed.root());
}

QString validateRequest(const QString& method, const QJsonObject& args) {
    if (method == "getState" || method == "listServices" || method == "unlock")
        return {};
    const auto zone = args.value("zone").toString();
    if (!zone.isEmpty() && !validZone(zone))
        return "Invalid firewall zone";
    if (method == "addRule" || method == "updateRule") {
        if (const auto err = RuleSpec::fromJson(args).validationError(); !err.isEmpty())
            return err;
    }
    if (method == "removeRule" || method == "updateRule") {
        const auto id = args.value("id").toString();
        if (id.isEmpty() || id.size() > 4096 || id.contains(u'\0'))
            return "Invalid firewall rule ID";
    }
    if (method == "setInterfaceZone" && (!validInterface(args.value("interface").toString()) || zone.isEmpty()))
        return "Invalid firewall interface or zone";
    if ((method == "addZone" || method == "removeZone" || method == "renameZone")
            && !validZone(args.value("name").toString()))
        return "Invalid firewall zone name";
    if (method == "renameZone" && !validZone(args.value("newName").toString()))
        return "Invalid new firewall zone name";
    if (method == "setDefaults") {
        for (const auto* direction : {"incoming", "outgoing"}) {
            const auto action = args.value(direction).toString();
            if (!action.isEmpty() && !validAction(action))
                return "Invalid firewall policy";
        }
    }
    static const QStringList methods{"addRule", "updateRule", "removeRule", "setDefaults", "setInterfaceZone",
                                     "addZone", "renameZone", "removeZone"};
    return methods.contains(method) ? QString{} : QString("Unknown firewall method");
}

}  // namespace

QJsonValue success(bool done) {
    return QJsonObject{{"success", done}, {"message", done ? "ok" : "dismissed"}};
}

QString systemExecutable(const QString& name) {
    for (const auto* dir : {"/usr/sbin/", "/usr/bin/", "/sbin/", "/bin/"}) {
        const QFileInfo file(QString::fromLatin1(dir) + name);
        if (file.isFile() && file.isExecutable())
            return file.absoluteFilePath();
    }
    return {};
}

class FirewallManager::Worker final : public QObject {
public:
    Worker(std::unique_ptr<Backend> firewalld, std::unique_ptr<Backend> ufw)
        : firewalld(std::move(firewalld)), ufw(std::move(ufw)) {}

    Backend* active() const {
        return firewalld && firewalld->running() ? firewalld.get() : ufw ? ufw.get() : firewalld.get();
    }

    QJsonObject snapshot() const {
        auto* backend = active();
        auto state = emptyState(backend->name());
        try {
            state = backend->state();
        } catch (const Error& error) {
            state["error"] = error.message;
        }
        QJsonArray installed;
        if (firewalld)
            installed.append(firewalld->name());
        if (ufw)
            installed.append(ufw->name());
        state["installed"] = installed;
        state["conflict"] = firewalld && ufw && firewalld->running() && ufw->running();
        return state;
    }

    std::unique_ptr<Backend> firewalld;
    std::unique_ptr<Backend> ufw;
};

FirewallManager::FirewallManager()
    : FirewallManager(
          systemExecutable("firewalld").isEmpty() &&
              !QFileInfo::exists("/usr/share/dbus-1/system-services/org.fedoraproject.FirewallD1.service")
              ? nullptr : makeFirewalldBackend(),
          systemExecutable("ufw").isEmpty() ? nullptr : makeUfwBackend()) {
    if (!worker_)
        return;

    if (worker_->firewalld) {
        auto* watcher = new QDBusServiceWatcher(service, QDBusConnection::systemBus(),
            QDBusServiceWatcher::WatchForOwnerChange, this);
        connect(watcher, &QDBusServiceWatcher::serviceOwnerChanged, this, &FirewallManager::reloadServices);
        auto bus = QDBusConnection::systemBus();
        bus.connect(service, {}, service, "Reloaded", this, SLOT(reloadServices()));
        bus.connect(service, {}, service, "DefaultZoneChanged", this, SLOT(scheduleRefresh()));
        for (const auto* signalName : {"ServiceAdded", "ServiceRemoved", "PortAdded", "PortRemoved",
                "RichRuleAdded", "RichRuleRemoved", "InterfaceAdded", "InterfaceRemoved",
                "ZoneOfInterfaceChanged", "ZoneUpdated"})
            bus.connect(service, {}, QString(service) + ".zone", signalName, this, SLOT(scheduleRefresh()));
    }

    if (worker_->ufw) {
        auto* watcher = new QFileSystemWatcher(this);
        watcher->addPaths({"/etc/ufw", "/etc/default"});
        connect(watcher, &QFileSystemWatcher::directoryChanged, this, &FirewallManager::scheduleRefresh);
    }
}

FirewallManager::FirewallManager(std::unique_ptr<Backend> firewalld, std::unique_ptr<Backend> ufw)
    : worker_(firewalld || ufw ? new Worker(std::move(firewalld), std::move(ufw)) : nullptr),
      lastState_(emptyState(worker_ && worker_->firewalld ? "firewalld" : worker_ ? "ufw" : "none")) {
    if (!worker_)
        return;
    refreshTimer_.setSingleShot(true);
    refreshTimer_.setInterval(500);
    connect(&refreshTimer_, &QTimer::timeout, this, &FirewallManager::queueRefresh);
    relockTimer_.setSingleShot(true);
    relockTimer_.setInterval(15000);
    connect(&relockTimer_, &QTimer::timeout, this, &FirewallManager::checkAuthorization);
    worker_->moveToThread(&thread_);
    connect(&thread_, &QThread::finished, worker_, &QObject::deleteLater);
}

FirewallManager::~FirewallManager() {
    if (!worker_)
        return;
    if (!thread_.isRunning()) {
        thread_.start();
        thread_.quit();
        thread_.wait();
        return;
    }
    thread_.requestInterruption();
    if (worker_->firewalld)
        worker_->firewalld->cancel();
    if (worker_->ufw)
        worker_->ufw->cancel();
    thread_.quit();
    thread_.wait();
}

void FirewallManager::registerIpc(ipc::IpcServer& server) {
    if (!worker_)
        return;
    server_ = &server;
    server.addCapability("firewall");
    server.router().handlePrefix("firewall.", [this](ipc::ConnWriter& conn, const ipc::Request& request) {
        handle(conn, request);
    });
    server.registerSubscriptionService("firewall", [this](ipc::JsonMutDoc& doc) {
        queueRefresh();
        return jsonValue(doc, lastState_);
    });
}

void FirewallManager::scheduleRefresh() {
    if (server_ && server_->subscriberCountFor("firewall") != 0)
        refreshTimer_.start();
}

void FirewallManager::reloadServices() {
    if (thread_.isRunning()) {
        QMetaObject::invokeMethod(worker_, [this] { worker_->firewalld->clearServiceCache(); },
                                  Qt::QueuedConnection);
    }
    scheduleRefresh();
}

void FirewallManager::checkAuthorization() {
    if (!server_ || server_->subscriberCountFor("firewall") == 0)
        return;
    QMetaObject::invokeMethod(worker_, [this] {
        const bool valid = worker_->active()->authorizationValid();
        QMetaObject::invokeMethod(this, [this, valid] {
            if (!server_ || server_->subscriberCountFor("firewall") == 0)
                return;
            if (valid)
                relockTimer_.start();
            else
                queueRefresh();
        }, Qt::QueuedConnection);
    }, Qt::QueuedConnection);
}

void FirewallManager::queueRefresh() {
    if (refreshPending_)
        return;
    refreshPending_ = true;
    if (!thread_.isRunning())
        thread_.start();
    QMetaObject::invokeMethod(worker_, [this] {
        const auto snapshot = worker_->snapshot();
        QMetaObject::invokeMethod(this, [this, snapshot] {
            refreshPending_ = false;
            publish(snapshot);
        }, Qt::QueuedConnection);
    }, Qt::QueuedConnection);
}

void FirewallManager::publish(const QJsonObject& state) {
    const bool hasAccess = !state.value("locked").toBool()
        && (state.value("active").toBool() || state.contains("defaults"));
    if (hasAccess && server_ && server_->subscriberCountFor("firewall") != 0) {
        if (!relockTimer_.isActive())
            relockTimer_.start();
    } else {
        relockTimer_.stop();
    }
    if (lastState_ == state)
        return;
    lastState_ = state;
    if (server_)
        server_->publishEvent("firewall", [&state](ipc::JsonMutDoc& doc) { return jsonValue(doc, state); });
}

void FirewallManager::handle(ipc::ConnWriter& conn, const ipc::Request& request) {
    const auto method = QString::fromUtf8(request.method.data(), static_cast<qsizetype>(request.method.size())).sliced(9);
    QJsonObject args;
    for (const auto* key : {"zone", "id", "kind", "action", "target", "proto", "source", "name",
                            "newName", "interface", "incoming", "outgoing"}) {
        if (const auto value = ipc::json::getStr(request.params, key); value) {
            if (value->size() > 4096) {
                conn.respondError(request.id, "Firewall parameter is too long");
                return;
            }
            args[key] = QString::fromUtf8(value->data(), static_cast<qsizetype>(value->size()));
        } else if (yyjson_obj_get(request.params, key) != nullptr) {
            conn.respondError(request.id, "Firewall parameters must be strings");
            return;
        }
    }
    if (const auto error = validateRequest(method, args); !error.isEmpty()) {
        conn.respondError(request.id, error.toStdString());
        return;
    }
    if (inflight_ >= maxPending) {
        conn.respondError(request.id, "Too many pending firewall requests");
        return;
    }
    ++inflight_;
    if (!thread_.isRunning())
        thread_.start();
    const auto connection = conn.connectionId();
    QMetaObject::invokeMethod(worker_, [this, method, args, connection, id = request.id] {
        QJsonValue response;
        QString error;
        QJsonObject snapshot;
        try {
            if (method == "getState") {
                snapshot = worker_->snapshot();
                response = snapshot;
            } else {
                response = worker_->active()->execute(method, args);
            }
        } catch (const Error& e) {
            if (e.dismissed)
                response = success(false);
            else
                error = e.message;
        }
        if (method != "getState" && method != "listServices")
            snapshot = worker_->snapshot();
        QMetaObject::invokeMethod(this, [this, connection, id, response, error, snapshot] {
            --inflight_;
            if (!server_)
                return;
            if (!error.isEmpty())
                server_->respondAsyncError(connection, id, error.toStdString());
            else
                server_->respondAsync(connection, id, [&response](ipc::JsonMutDoc& doc) { return jsonValue(doc, response); });
            if (!snapshot.isEmpty())
                publish(snapshot);
        }, Qt::QueuedConnection);
    }, Qt::QueuedConnection);
}

}  // namespace dms::firewall
