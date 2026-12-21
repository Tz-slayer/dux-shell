#include "firewall/firewall_manager.hpp"
#include "firewall/firewall_rules.hpp"

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusReply>

#include <optional>
#include <QUuid>

namespace dms::firewall {

struct PolkitSubject {
    QString kind;
    QVariantMap details;
};

QDBusArgument& operator<<(QDBusArgument& arg, const PolkitSubject& subject) {
    arg.beginStructure();
    arg << subject.kind << subject.details;
    arg.endStructure();
    return arg;
}

const QDBusArgument& operator>>(const QDBusArgument& arg, PolkitSubject& subject) {
    arg.beginStructure();
    arg >> subject.kind >> subject.details;
    arg.endStructure();
    return arg;
}

struct PolkitResult {
    bool authorized = false;
    bool challenge = false;
    QMap<QString, QString> details;
};

QDBusArgument& operator<<(QDBusArgument& arg, const PolkitResult& result) {
    arg.beginStructure();
    arg << result.authorized << result.challenge << result.details;
    arg.endStructure();
    return arg;
}

const QDBusArgument& operator>>(const QDBusArgument& arg, PolkitResult& result) {
    arg.beginStructure();
    arg >> result.authorized >> result.challenge >> result.details;
    arg.endStructure();
    return arg;
}

}  // namespace dms::firewall

Q_DECLARE_METATYPE(dms::firewall::PolkitSubject)
Q_DECLARE_METATYPE(dms::firewall::PolkitResult)
using NmSettingsDict = QMap<QString, QVariantMap>;
Q_DECLARE_METATYPE(NmSettingsDict)

namespace dms::firewall {
namespace {

const QString fw = "org.fedoraproject.FirewallD1";
const QString fwPath = "/org/fedoraproject/FirewallD1";
const QString zoneApi = fw + ".zone";
const QString configApi = fw + ".config";
const QString configZone = configApi + ".zone";
const QString configPath = fwPath + "/config";
const QString authority = "org.freedesktop.PolicyKit1";
const QString authorityPath = "/org/freedesktop/PolicyKit1/Authority";
const QString authorityApi = authority + ".Authority";
const QString nm = "org.freedesktop.NetworkManager";
const QString nmPath = "/org/freedesktop/NetworkManager";

constexpr int dbusTimeout = 4000;
constexpr int authorizationTimeout = 290000;
using ActiveZones = QMap<QString, QMap<QString, QStringList>>;

struct Item {
    QString kind;
    QString value;
    QString proto;

    QString method(bool adding) const {
        const QString operation = adding ? "add" : "remove";
        if (kind == "service")
            return operation + "Service";
        return operation + (kind == "port" ? "Port" : "RichRule");
    }

    QVariantList args() const {
        return kind == "port" ? QVariantList{value, proto} : QVariantList{value};
    }
};

QList<Item> items(const RuleSpec& spec) {
    QList<Item> result;
    for (const auto& proto : spec.protocols()) {
        if (spec.action != "allow" || !spec.source.isEmpty())
            result.append(Item{"raw", spec.richRule(proto), {}});
        else
            result.append(Item{spec.kind, spec.target, proto});
    }
    return result;
}

Item itemFromId(const QString& id) {
    const auto separator = id.indexOf(u':');
    if (separator <= 0 || separator == id.size() - 1)
        throw Error{"Invalid firewalld rule ID"};
    const auto kind = id.first(separator);
    const auto value = id.sliced(separator + 1);
    if (kind == "service" || kind == "raw")
        return {kind, value, {}};
    if (kind == "port") {
        const auto slash = value.indexOf(u'/');
        if (slash > 0)
            return {kind, value.first(slash), value.sliced(slash + 1)};
    }
    throw Error{"Invalid firewalld rule ID"};
}

QList<QPair<QString, QString>> portPairs(const QVariant& value) {
    QList<QPair<QString, QString>> ports;
    if (value.metaType() != QMetaType::fromType<QDBusArgument>())
        return ports;
    const auto arg = qvariant_cast<QDBusArgument>(value);
    arg.beginArray();
    while (!arg.atEnd()) {
        QString port, protocol;
        arg.beginStructure();
        arg >> port >> protocol;
        arg.endStructure();
        ports.append({port, protocol});
    }
    arg.endArray();
    return ports;
}

QDBusMessage message(const QString& serviceName, const QString& path, const QString& iface,
                     const QString& method, const QVariantList& args) {
    auto message = QDBusMessage::createMethodCall(serviceName, path, iface, method);
    message.setArguments(args);
    message.setAutoStartService(false);
    return message;
}

template<typename T>
T replyValue(const QDBusMessage& result) {
    const QDBusReply<T> reply(result);
    if (!reply.isValid())
        throw Error{reply.error().message()};
    return reply.value();
}

class FirewalldBackend final : public Backend {
public:
    FirewalldBackend() {
        qDBusRegisterMetaType<PolkitSubject>();
        qDBusRegisterMetaType<PolkitResult>();
        qDBusRegisterMetaType<ActiveZones>();
        qDBusRegisterMetaType<NmSettingsDict>();
    }

    QString name() const override { return "firewalld"; }

    bool running() const override {
        return bus_.interface() && bus_.interface()->isServiceRegistered(fw).value();
    }

    QJsonObject state() const override {
        auto result = emptyState(name());
        if (!running())
            return result;
        result["active"] = true;
        const bool unlocked = authorized(false);
        result["locked"] = !unlocked;
        try {
            const auto names = replyValue<QStringList>(call(fwPath, zoneApi, "getZones"));
            const auto active = activeZones();
            result["defaultZone"] = defaultZone();
            QJsonArray zones;
            for (const auto& name : names) {
                if (QThread::currentThread()->isInterruptionRequested())
                    break;
                zones.append(QJsonObject{
                    {"name", name}, {"active", active.contains(name)}, {"readOnly", managedZone(name)},
                    {"builtin", builtinZone(name)},
                    {"interfaces", QJsonArray::fromStringList(active.value(name).value("interfaces"))},
                    {"rules", unlocked ? readRules(name) : QJsonArray{}},
                });
            }
            result["zones"] = zones;
        } catch (const Error& error) {
            result["error"] = error.message;
        }
        return result;
    }

    QJsonValue execute(const QString& method, const QJsonObject& args) override {
        if (!running())
            throw Error{"firewalld is not running"};
        if (method == "listServices")
            return listServices();
        const QString zone = args.value("zone").toString();
        if (!zone.isEmpty() && managedZone(zone))
            throw Error{"This zone is managed by another program"};
        if (!authorized(true))
            throw Error{"Firewall authorization failed"};
        if (!authorized(false))
            throw Error{"The firewalld policy does not retain authorization"};
        if (method == "unlock")
            return success();
        if (method == "addZone" || method == "renameZone" || method == "removeZone") {
            updateZone(method, args.value("name").toString(), args.value("newName").toString());
            clearServiceCache();
        } else if (method == "setDefaults") {
            if (zone.isEmpty())
                throw Error{"A firewall zone is required"};
            call(fwPath, fw, "setDefaultZone", {zone});
        } else if (method == "setInterfaceZone") {
            assignInterface(zone, args.value("interface").toString());
        } else {
            changeRule(method, zone, args);
        }
        return success();
    }

    bool authorizationValid() const override { return authorized(false); }

    void clearServiceCache() override { cachedServices_.reset(); }

    void cancel() override {
        bus_.send(message(authority, authorityPath, authorityApi,
                          "CancelCheckAuthorization", {cancellation_}));
    }

private:
    bool authorized(bool interactive) const {
        if (bus_.baseService().isEmpty() || QThread::currentThread()->isInterruptionRequested())
            return false;
        const PolkitSubject subject{"system-bus-name", {{"name", bus_.baseService()}}};
        const auto reply = bus_.call(message(authority, authorityPath, authorityApi, "CheckAuthorization",
            {QVariant::fromValue(subject), configApi, QVariant::fromValue(QMap<QString, QString>{}),
             interactive ? 1u : 0u, interactive ? cancellation_ : QString{}}),
            QDBus::Block, interactive ? authorizationTimeout : dbusTimeout);
        if (reply.type() == QDBusMessage::ErrorMessage) {
            if (!interactive)
                return false;
            const bool dismissed = reply.errorName().endsWith(".Cancelled") || reply.errorName().endsWith(".NoReply");
            if (dismissed)
                bus_.send(message(authority, authorityPath, authorityApi, "CancelCheckAuthorization", {cancellation_}));
            throw Error{reply.errorMessage(), dismissed};
        }
        const auto result = replyValue<PolkitResult>(reply);
        if (interactive && !result.authorized && !result.details.value("polkit.dismissed").isEmpty())
            throw Error{"Authorization dismissed", true};
        return result.authorized;
    }

    QDBusMessage call(const QString& path, const QString& iface, const QString& method,
                      const QVariantList& args = {}, const QString& benign = {}) const {
        if (QThread::currentThread()->isInterruptionRequested())
            throw Error{"Firewall request cancelled", true};
        const auto reply = bus_.call(message(fw, path, iface, method, args), QDBus::Block, dbusTimeout);
        if (reply.type() == QDBusMessage::ErrorMessage
            && (benign.isEmpty() || !reply.errorMessage().startsWith(benign)))
            throw Error{reply.errorMessage()};
        return reply;
    }

    ActiveZones activeZones() const {
        return replyValue<ActiveZones>(call(fwPath, zoneApi, "getActiveZones"));
    }

    QString defaultZone() const {
        return replyValue<QString>(call(fwPath, fw, "getDefaultZone"));
    }

    QString configZonePath(const QString& zone) const {
        return replyValue<QDBusObjectPath>(call(configPath, configApi, "getZoneByName", {zone})).path();
    }

    QJsonArray readRules(const QString& zone) const {
        const auto settings = replyValue<QVariantMap>(call(fwPath, zoneApi, "getZoneSettings2", {zone}));
        QJsonArray rules;
        for (const auto& service : qdbus_cast<QStringList>(settings.value("services"))) {
            rules.append(QJsonObject{{"id", "service:" + service}, {"kind", "service"},
                                     {"action", "allow"}, {"target", service}});
        }
        for (const auto& [port, proto] : portPairs(settings.value("ports"))) {
            rules.append(QJsonObject{{"id", "port:" + port + '/' + proto}, {"kind", "port"},
                                     {"action", "allow"}, {"target", port}, {"proto", proto}});
        }
        for (const auto& raw : qdbus_cast<QStringList>(settings.value("rules_str")))
            rules.append(parseRichRule(raw));
        return rules;
    }

    QJsonArray listServices() {
        if (!authorized(false))
            throw Error{"Unlock the firewall first"};
        if (cachedServices_)
            return *cachedServices_;
        auto names = replyValue<QStringList>(call(fwPath, fw, "listServices"));
        names.sort();
        QJsonArray services;
        for (const auto& name : names) {
            QJsonArray ports;
            try {
                const auto settings = replyValue<QVariantMap>(call(fwPath, fw, "getServiceSettings2", {name}));
                for (const auto& [port, proto] : portPairs(settings.value("ports")))
                    ports.append(port + u'/' + proto);
            } catch (const Error& error) {
                if (error.dismissed)
                    throw;
            }
            services.append(QJsonObject{{"name", name}, {"ports", ports}});
        }
        cachedServices_ = services;
        return services;
    }

    void applyItem(const QString& zone, const Item& item, bool add) const {
        const QString method = item.method(add);
        const QString benign = add ? "ALREADY_ENABLED" : "NOT_ENABLED";
        const auto config = configZonePath(zone);
        call(config, configZone, method, item.args(), benign);
        auto runtimeArgs = item.args();
        runtimeArgs.prepend(zone);
        if (add)
            runtimeArgs.append(0);
        try {
            call(fwPath, zoneApi, method, runtimeArgs, benign);
        } catch (const Error& error) {
            throw Error{"Saved, but not applied until firewalld reloads: " + error.message};
        }
    }

    void changeRule(const QString& method, const QString& zone, const QJsonObject& args) const {
        if (zone.isEmpty())
            throw Error{"A firewall zone is required"};
        const auto spec = RuleSpec::fromJson(args);
        if (!spec.name.isEmpty())
            throw Error{"firewalld rules do not support names"};

        const auto id = args.value("id").toString();
        const auto current = readRules(zone);
        bool found = false;
        for (const auto& value : current) {
            const auto rule = value.toObject();
            if (rule.value("id").toString() != id)
                continue;
            if (method == "updateRule" && rule.value("kind").toString() == "raw")
                throw Error{"This rule can only be removed"};
            found = true;
            break;
        }
        if (method != "addRule" && !found)
            throw Error{"No such firewall rule"};

        if (method == "removeRule") {
            applyItem(zone, itemFromId(id), false);
            return;
        }
        if (method == "addRule") {
            for (const auto& item : items(spec))
                applyItem(zone, item, true);
            return;
        }
        const auto old = itemFromId(id);
        applyItem(zone, old, false);
        try {
            for (const auto& replacement : items(spec))
                applyItem(zone, replacement, true);
        } catch (const Error& error) {
            try {
                applyItem(zone, old, true);
            } catch (const Error& restoreError) {
                throw Error{error.message + "; could not restore the previous rule: " + restoreError.message};
            }
            throw;
        }
    }

    void updateZone(const QString& method, const QString& name, const QString& newName) const {
        if (managedZone(name) || managedZone(newName))
            throw Error{"This zone is managed by another program"};
        const auto names = replyValue<QStringList>(call(configPath, configApi, "getZoneNames"));
        if (method == "addZone") {
            if (!names.contains(name))
                call(configPath, configApi, "addZone2", {name, QVariantMap{}});
            else if (replyValue<QStringList>(call(fwPath, zoneApi, "getZones")).contains(name))
                throw Error{"This firewall zone already exists"};
        } else {
            if (builtinZone(name) || name == defaultZone() || activeZones().contains(name))
                throw Error{"Only inactive custom zones may be renamed or removed"};
            const auto config = configZonePath(name);
            if (method == "renameZone") {
                if (names.contains(newName))
                    throw Error{"This firewall zone already exists"};
                call(config, configZone, "rename", {newName});
            } else {
                call(config, configZone, "remove");
            }
        }
        call(fwPath, fw, "reload");
    }

    bool assignNmProfile(const QString& iface, const QString& zone) const {
        const auto nmCall = [this](const QString& path, const QString& api, const QString& method,
                                   const QVariantList& args = {}) {
            return bus_.call(message(nm, path, api, method, args), QDBus::Block, dbusTimeout);
        };
        const auto nmProperty = [&nmCall](const QString& path, const QString& api, const QString& key) {
            return replyValue<QDBusVariant>(nmCall(path, "org.freedesktop.DBus.Properties", "Get", {api, key})).variant();
        };
        const QString profileApi = nm + ".Settings.Connection";
        QString profile;
        NmSettingsDict settings;
        uint flags = 0;
        try {
            const auto device = replyValue<QDBusObjectPath>(nmCall(nmPath, nm, "GetDeviceByIpIface", {iface})).path();
            const auto active = nmProperty(device, nm + ".Device", "ActiveConnection").value<QDBusObjectPath>().path();
            if (active.isEmpty() || active == "/")
                return false;
            profile = nmProperty(active, nm + ".Connection.Active", "Connection").value<QDBusObjectPath>().path();
            if (profile.isEmpty() || profile == "/")
                return false;
            flags = nmProperty(profile, profileApi, "Flags").toUInt();
            constexpr uint managed = 0x2 | 0x4 | 0x8;
            if ((flags & managed) != 0)
                return false;
            settings = replyValue<NmSettingsDict>(nmCall(profile, profileApi, "GetSettings"));
        } catch (const Error&) {
            return false;
        }
        if (!settings.contains("connection"))
            return false;
        settings["connection"]["zone"] = zone;
        for (const QString& family : {QString("ipv4"), QString("ipv6")}) {
            auto entry = settings.find(family);
            if (entry == settings.end())
                continue;
            if (entry->contains("address-data"))
                entry->remove("addresses");
            if (entry->contains("route-data"))
                entry->remove("routes");
            if (entry->contains("dns-data"))
                entry->remove("dns");
        }
        const auto reply = nmCall(profile, profileApi, "Update2",
            {QVariant::fromValue(settings), (flags & 1u) == 0 ? 1u : 0u, QVariantMap{}});
        if (reply.type() == QDBusMessage::ErrorMessage)
            throw Error{reply.errorMessage()};
        return true;
    }

    void assignInterface(const QString& zone, const QString& iface) const {
        const auto previous = replyValue<QString>(call(configPath, configApi, "getZoneOfInterface", {iface}));
        const bool managedByNm = assignNmProfile(iface, zone);
        if (!previous.isEmpty() && (managedByNm || previous != zone))
            call(configZonePath(previous), configZone, "removeInterface", {iface}, "NOT_ENABLED");
        if (!managedByNm && previous != zone) {
            try {
                call(configZonePath(zone), configZone, "addInterface", {iface}, "ALREADY_ENABLED");
            } catch (const Error& error) {
                if (!previous.isEmpty()) {
                    try {
                        call(configZonePath(previous), configZone, "addInterface", {iface}, "ALREADY_ENABLED");
                    } catch (const Error& restoreError) {
                        throw Error{error.message + "; could not restore the previous zone: " + restoreError.message};
                    }
                }
                throw;
            }
        }
        try {
            call(fwPath, zoneApi, "changeZoneOfInterface", {zone, iface});
        } catch (const Error& error) {
            throw Error{"Saved, but not applied until firewalld reloads: " + error.message};
        }
    }

    QDBusConnection bus_ = QDBusConnection::systemBus();
    std::optional<QJsonArray> cachedServices_;
    const QString cancellation_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
};

}  // namespace

std::unique_ptr<Backend> makeFirewalldBackend() {
    return std::make_unique<FirewalldBackend>();
}

}  // namespace dms::firewall
