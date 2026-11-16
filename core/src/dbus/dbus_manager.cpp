#include "dbus/dbus_manager.hpp"

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusInterface>
#include <QDBusObjectPath>
#include <QDBusReply>
#include <QDBusSignature>
#include <QDBusVariant>

namespace dms::dbus {

namespace {

QDBusConnection busFromName(std::string_view name, std::string* errOut) {
    if (name == "system") {
        auto c = QDBusConnection::systemBus();
        if (!c.isConnected() && errOut != nullptr) {
            *errOut = "system bus not connected";
        }
        return c;
    }
    if (name == "session") {
        auto c = QDBusConnection::sessionBus();
        if (!c.isConnected() && errOut != nullptr) {
            *errOut = "session bus not connected";
        }
        return c;
    }
    if (errOut != nullptr) {
        *errOut = "invalid bus: " + std::string(name) + " (must be 'system' or 'session')";
    }
    return QDBusConnection(QString());
}

}  // namespace

DbusManager::DbusManager(QObject* parent) : QObject(parent) {}

yyjson_mut_val* DbusManager::variantToJson(ipc::JsonMutDoc& doc, const QVariant& v) {
    if (!v.isValid() || v.isNull()) {
        return yyjson_mut_null(doc.raw());
    }
    if (v.canConvert<QDBusVariant>()) {
        return variantToJson(doc, v.value<QDBusVariant>().variant());
    }
    if (v.canConvert<QDBusObjectPath>()) {
        const std::string s = v.value<QDBusObjectPath>().path().toStdString();
        return yyjson_mut_strncpy(doc.raw(), s.data(), s.size());
    }
    if (v.canConvert<QDBusSignature>()) {
        const std::string s = v.value<QDBusSignature>().signature().toStdString();
        return yyjson_mut_strncpy(doc.raw(), s.data(), s.size());
    }

    switch (v.typeId()) {
        case QMetaType::Bool:
            return yyjson_mut_bool(doc.raw(), v.toBool());
        case QMetaType::Int:
        case QMetaType::Short:
        case QMetaType::SChar:
        case QMetaType::LongLong:
            return yyjson_mut_sint(doc.raw(), v.toLongLong());
        case QMetaType::UInt:
        case QMetaType::UShort:
        case QMetaType::UChar:
        case QMetaType::ULongLong:
            return yyjson_mut_uint(doc.raw(), v.toULongLong());
        case QMetaType::Double:
        case QMetaType::Float:
            return yyjson_mut_real(doc.raw(), v.toDouble());
        case QMetaType::QString: {
            const std::string s = v.toString().toStdString();
            return yyjson_mut_strncpy(doc.raw(), s.data(), s.size());
        }
        case QMetaType::QStringList: {
            yyjson_mut_val* arr = doc.newArr();
            for (const auto& item : v.toStringList()) {
                doc.arrAddStr(arr, item.toStdString());
            }
            return arr;
        }
        case QMetaType::QVariantList: {
            yyjson_mut_val* arr = doc.newArr();
            for (const auto& item : v.toList()) {
                doc.arrAddVal(arr, variantToJson(doc, item));
            }
            return arr;
        }
        case QMetaType::QVariantMap: {
            yyjson_mut_val* obj = doc.newObj();
            const QVariantMap map = v.toMap();
            for (auto it = map.cbegin(); it != map.cend(); ++it) {
                const std::string k = it.key().toStdString();
                yyjson_mut_obj_add(
                    obj,
                    yyjson_mut_strncpy(doc.raw(), k.data(), k.size()),
                    variantToJson(doc, it.value()));
            }
            return obj;
        }
        default:
            break;
    }

    if (v.canConvert<QDBusArgument>()) {
        const auto arg = v.value<QDBusArgument>();
        if (arg.currentType() == QDBusArgument::ArrayType) {
            yyjson_mut_val* arr = doc.newArr();
            arg.beginArray();
            while (!arg.atEnd()) {
                doc.arrAddVal(arr, variantToJson(doc, arg.asVariant()));
            }
            arg.endArray();
            return arr;
        }
        if (arg.currentType() == QDBusArgument::MapType) {
            yyjson_mut_val* obj = doc.newObj();
            arg.beginMap();
            while (!arg.atEnd()) {
                arg.beginMapEntry();
                const QVariant mk = arg.asVariant();
                const QVariant mv = arg.asVariant();
                arg.endMapEntry();
                const std::string k = mk.toString().toStdString();
                yyjson_mut_obj_add(
                    obj,
                    yyjson_mut_strncpy(doc.raw(), k.data(), k.size()),
                    variantToJson(doc, mv));
            }
            arg.endMap();
            return obj;
        }
        if (arg.currentType() == QDBusArgument::StructureType) {
            yyjson_mut_val* arr = doc.newArr();
            arg.beginStructure();
            while (!arg.atEnd()) {
                doc.arrAddVal(arr, variantToJson(doc, arg.asVariant()));
            }
            arg.endStructure();
            return arr;
        }
    }

    const std::string fallback = v.toString().toStdString();
    return yyjson_mut_strncpy(doc.raw(), fallback.data(), fallback.size());
}

QVariant DbusManager::jsonToVariant(yyjson_val* v) {
    if (v == nullptr || yyjson_is_null(v)) {
        return {};
    }
    if (yyjson_is_bool(v)) {
        return yyjson_get_bool(v);
    }
    if (yyjson_is_sint(v)) {
        const int64_t n = yyjson_get_sint(v);
        if (n >= INT32_MIN && n <= INT32_MAX) {
            return static_cast<int32_t>(n);
        }
        return static_cast<qlonglong>(n);
    }
    if (yyjson_is_uint(v)) {
        const uint64_t u = yyjson_get_uint(v);
        if (u <= UINT32_MAX) {
            return static_cast<uint32_t>(u);
        }
        return static_cast<qulonglong>(u);
    }
    if (yyjson_is_real(v)) {
        return yyjson_get_real(v);
    }
    if (yyjson_is_str(v)) {
        return QString::fromUtf8(yyjson_get_str(v), static_cast<qsizetype>(yyjson_get_len(v)));
    }
    if (yyjson_is_arr(v)) {
        QVariantList list;
        size_t idx = 0, max = 0;
        yyjson_val* item = nullptr;
        yyjson_arr_foreach(v, idx, max, item) {
            list.push_back(jsonToVariant(item));
        }
        return list;
    }
    if (yyjson_is_obj(v)) {
        QVariantMap map;
        yyjson_obj_iter it = yyjson_obj_iter_with(v);
        yyjson_val* k = nullptr;
        while ((k = yyjson_obj_iter_next(&it)) != nullptr) {
            yyjson_val* val = yyjson_obj_iter_get_val(k);
            map.insert(
                QString::fromUtf8(yyjson_get_str(k), static_cast<qsizetype>(yyjson_get_len(k))),
                jsonToVariant(val));
        }
        return map;
    }
    return {};
}

void DbusManager::onSystemSignal(const QDBusMessage& msg) {
    dispatchSignal("system", msg);
}

void DbusManager::onSessionSignal(const QDBusMessage& msg) {
    dispatchSignal("session", msg);
}

void DbusManager::dispatchSignal(const std::string& busName, const QDBusMessage& msg) {
    if (ipcServer_ == nullptr) {
        return;
    }
    const std::string path = msg.path().toStdString();
    const std::string iface = msg.interface().toStdString();
    const std::string member = msg.member().toStdString();
    const std::string sender = msg.service().toStdString();

    for (const auto& [subId, sub] : subs_) {
        if (sub.bus != busName) {
            continue;
        }
        if (!sub.path.empty() && sub.path != path) {
            continue;
        }
        if (!sub.interface.empty() && sub.interface != iface) {
            continue;
        }
        if (!sub.member.empty() && sub.member != member) {
            continue;
        }
        ipcServer_->publishEvent("dbus", [&](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            doc.addStr(obj, "subscriptionId", subId);
            doc.addStr(obj, "sender", sender);
            doc.addStr(obj, "path", path);
            doc.addStr(obj, "interface", iface);
            doc.addStr(obj, "member", member);
            yyjson_mut_val* body = doc.newArr();
            for (const auto& arg : msg.arguments()) {
                doc.arrAddVal(body, variantToJson(doc, arg));
            }
            doc.addVal(obj, "body", body);
            return obj;
        });
    }
}

void DbusManager::registerIpc(ipc::IpcServer& server) {
    ipcServer_ = &server;
    server.addCapability("dbus");

    server.router().handlePrefix("dbus.", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        const auto busName = ipc::json::getStr(req.params, "bus");
        if (req.method == "dbus.unsubscribe") {
            const auto subId = ipc::json::getStr(req.params, "subscriptionId");
            if (!subId.has_value() || subId->empty()) {
                conn.respondError(req.id, "subscriptionId is required");
                return;
            }
            subs_.erase(std::string(*subId));
            conn.respondSuccess(req.id);
            return;
        }

        if (!busName.has_value()) {
            conn.respondError(req.id, "bus is required");
            return;
        }
        std::string err;
        QDBusConnection bus = busFromName(*busName, &err);
        if (!err.empty()) {
            conn.respondError(req.id, err);
            return;
        }

        if (req.method == "dbus.listNames") {
            if (!bus.interface() || !bus.interface()->isValid()) {
                conn.respondError(req.id, "dbus interface unavailable");
                return;
            }
            QDBusReply<QStringList> reply = bus.interface()->registeredServiceNames();
            if (!reply.isValid()) {
                conn.respondError(req.id, reply.error().message().toStdString());
                return;
            }
            const QStringList names = reply.value();
            conn.respondWith(req.id, [&names](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                yyjson_mut_val* arr = doc.newArr();
                for (const auto& n : names) {
                    doc.arrAddStr(arr, n.toStdString());
                }
                doc.addVal(obj, "names", arr);
                return obj;
            });
            return;
        }

        if (req.method == "dbus.introspect") {
            const auto dest = ipc::json::getStr(req.params, "dest");
            if (!dest.has_value()) {
                conn.respondError(req.id, "dest is required");
                return;
            }
            const std::string path(ipc::json::getStr(req.params, "path").value_or("/"));
            QDBusMessage msg = QDBusMessage::createMethodCall(
                QString::fromUtf8(dest->data(), static_cast<qsizetype>(dest->size())),
                QString::fromStdString(path),
                QStringLiteral("org.freedesktop.DBus.Introspectable"),
                QStringLiteral("Introspect"));
            QDBusReply<QString> reply = bus.call(msg);
            if (!reply.isValid()) {
                conn.respondError(req.id, reply.error().message().toStdString());
                return;
            }
            const std::string xml = reply.value().toStdString();
            conn.respondWith(req.id, [&xml](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                doc.addStr(obj, "xml", xml);
                return obj;
            });
            return;
        }

        if (req.method == "dbus.subscribe") {
            SignalSub sub;
            sub.id = "sub-" + std::to_string(nextSubId_++);
            sub.bus.assign(*busName);
            sub.sender = std::string(ipc::json::getStr(req.params, "sender").value_or(""));
            sub.path = std::string(ipc::json::getStr(req.params, "path").value_or(""));
            sub.interface = std::string(ipc::json::getStr(req.params, "interface").value_or(""));
            sub.member = std::string(ipc::json::getStr(req.params, "member").value_or(""));
            sub.connId = conn.connectionId();

            const char* slot = (sub.bus == "system")
                                   ? SLOT(onSystemSignal(QDBusMessage))
                                   : SLOT(onSessionSignal(QDBusMessage));
            bus.connect(
                QString::fromStdString(sub.sender),
                QString::fromStdString(sub.path),
                QString::fromStdString(sub.interface),
                QString::fromStdString(sub.member),
                this,
                slot);

            const std::string subId = sub.id;
            subs_.emplace(subId, std::move(sub));
            conn.respondWith(req.id, [&subId](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                doc.addStr(obj, "subscriptionId", subId);
                return obj;
            });
            return;
        }

        const auto dest = ipc::json::getStr(req.params, "dest");
        const auto path = ipc::json::getStr(req.params, "path");
        const auto iface = ipc::json::getStr(req.params, "interface");
        if (!dest || !path || !iface) {
            conn.respondError(req.id, "dest, path, and interface are required");
            return;
        }

        const QString qDest = QString::fromUtf8(dest->data(), static_cast<qsizetype>(dest->size()));
        const QString qPath = QString::fromUtf8(path->data(), static_cast<qsizetype>(path->size()));
        const QString qIface = QString::fromUtf8(iface->data(), static_cast<qsizetype>(iface->size()));

        if (req.method == "dbus.call") {
            const auto method = ipc::json::getStr(req.params, "method");
            if (!method.has_value()) {
                conn.respondError(req.id, "method is required");
                return;
            }
            QDBusMessage msg = QDBusMessage::createMethodCall(
                qDest, qPath, qIface, QString::fromUtf8(method->data(), static_cast<qsizetype>(method->size())));
            if (yyjson_val* argsArr = yyjson_obj_get(req.params, "args"); argsArr && yyjson_is_arr(argsArr)) {
                QVariantList args;
                size_t idx = 0, max = 0;
                yyjson_val* item = nullptr;
                yyjson_arr_foreach(argsArr, idx, max, item) {
                    args.push_back(jsonToVariant(item));
                }
                msg.setArguments(args);
            }
            QDBusMessage reply = bus.call(msg);
            if (reply.type() == QDBusMessage::ErrorMessage) {
                conn.respondError(req.id, reply.errorMessage().toStdString());
                return;
            }
            conn.respondWith(req.id, [&reply](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                yyjson_mut_val* vals = doc.newArr();
                for (const auto& a : reply.arguments()) {
                    doc.arrAddVal(vals, variantToJson(doc, a));
                }
                doc.addVal(obj, "values", vals);
                return obj;
            });
            return;
        }

        if (req.method == "dbus.getProperty") {
            const auto prop = ipc::json::getStr(req.params, "property");
            if (!prop.has_value()) {
                conn.respondError(req.id, "property is required");
                return;
            }
            QDBusMessage msg = QDBusMessage::createMethodCall(
                qDest, qPath, QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("Get"));
            msg << qIface << QString::fromUtf8(prop->data(), static_cast<qsizetype>(prop->size()));
            QDBusReply<QDBusVariant> reply = bus.call(msg);
            if (!reply.isValid()) {
                conn.respondError(req.id, reply.error().message().toStdString());
                return;
            }
            conn.respondWith(req.id, [&reply](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                doc.addVal(obj, "value", variantToJson(doc, reply.value().variant()));
                return obj;
            });
            return;
        }

        if (req.method == "dbus.setProperty") {
            const auto prop = ipc::json::getStr(req.params, "property");
            yyjson_val* val = yyjson_obj_get(req.params, "value");
            if (!prop.has_value() || val == nullptr) {
                conn.respondError(req.id, "property and value are required");
                return;
            }
            QDBusMessage msg = QDBusMessage::createMethodCall(
                qDest, qPath, QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("Set"));
            msg << qIface << QString::fromUtf8(prop->data(), static_cast<qsizetype>(prop->size()))
                << QVariant::fromValue(QDBusVariant(jsonToVariant(val)));
            QDBusReply<void> reply = bus.call(msg);
            if (!reply.isValid()) {
                conn.respondError(req.id, reply.error().message().toStdString());
                return;
            }
            conn.respondSuccess(req.id);
            return;
        }

        if (req.method == "dbus.getAllProperties") {
            QDBusMessage msg = QDBusMessage::createMethodCall(
                qDest, qPath, QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("GetAll"));
            msg << qIface;
            QDBusReply<QVariantMap> reply = bus.call(msg);
            if (!reply.isValid()) {
                conn.respondError(req.id, reply.error().message().toStdString());
                return;
            }
            const QVariantMap props = reply.value();
            conn.respondWith(req.id, [&props](ipc::JsonMutDoc& doc) {
                return variantToJson(doc, QVariant(props));
            });
            return;
        }

        conn.respondError(req.id, "unknown method: " + std::string(req.method));
    });
}

}  // namespace dms::dbus
