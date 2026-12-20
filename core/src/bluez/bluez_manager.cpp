#include "bluez/bluez_manager.hpp"

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDBusVariant>

#include <algorithm>
#include <mutex>

namespace dms::bluez {

namespace {

constexpr const char* kBluezDest = "org.bluez";
constexpr const char* kObjMgrIface = "org.freedesktop.DBus.ObjectManager";
constexpr const char* kAdapterIface = "org.bluez.Adapter1";
constexpr const char* kDeviceIface = "org.bluez.Device1";
constexpr const char* kBatteryIface = "org.bluez.Battery1";
constexpr const char* kPropsIface = "org.freedesktop.DBus.Properties";

using InterfaceMap = QMap<QString, QVariantMap>;
using ManagedObjectsMap = QMap<QDBusObjectPath, InterfaceMap>;

void serializeAccessory(ipc::JsonMutDoc& doc, yyjson_mut_val* parent, const sony::SonyBatteryState& acc) {
    yyjson_mut_val* obj = doc.newObj();
    auto addOptInt = [&](const char* key, const std::optional<int>& val) {
        if (val.has_value()) {
            doc.addInt(obj, key, *val);
        }
    };
    doc.addStr(obj, "deviceType", acc.deviceType);
    addOptInt("left", acc.left);
    doc.addBool(obj, "leftCharging", acc.leftCharging);
    addOptInt("right", acc.right);
    doc.addBool(obj, "rightCharging", acc.rightCharging);
    addOptInt("case", acc.caseLevel);
    doc.addBool(obj, "caseCharging", acc.caseCharging);
    addOptInt("main", acc.main);
    doc.addBool(obj, "mainCharging", acc.mainCharging);
    doc.addVal(parent, "accessory", obj);
}

void serializeDevice(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const Device& d) {
    doc.addStr(obj, "path", d.path);
    doc.addStr(obj, "address", d.address);
    doc.addStr(obj, "name", d.name);
    doc.addStr(obj, "alias", d.alias);
    doc.addBool(obj, "paired", d.paired);
    doc.addBool(obj, "trusted", d.trusted);
    doc.addBool(obj, "blocked", d.blocked);
    doc.addBool(obj, "connected", d.connected);
    doc.addUInt(obj, "class", d.deviceClass);
    doc.addStr(obj, "icon", d.icon);
    doc.addInt(obj, "rssi", d.rssi);
    doc.addBool(obj, "legacyPairing", d.legacyPairing);
    if (d.batteryPercentage.has_value()) {
        doc.addInt(obj, "battery", *d.batteryPercentage);
    }
    if (!d.uuids.empty()) {
        yyjson_mut_val* uuids = doc.newArr();
        for (const auto& u : d.uuids) {
            doc.arrAddStr(uuids, u);
        }
        doc.addVal(obj, "uuids", uuids);
    }
    if (d.accessory.has_value()) {
        serializeAccessory(doc, obj, *d.accessory);
    }
}

}  // namespace

BluezDbusBackend::BluezDbusBackend(QObject* parent) : IBluezBackend(parent) {
    auto bus = QDBusConnection::systemBus();
    if (!bus.isConnected()) {
        return;
    }
    available_ = bus.interface() != nullptr && bus.interface()->isServiceRegistered(QString::fromLatin1(kBluezDest));
    if (!available_) {
        return;
    }

    bus.connect(
        kBluezDest,
        QStringLiteral("/"),
        kObjMgrIface,
        QStringLiteral("InterfacesAdded"),
        this,
        SLOT(onInterfacesAdded(QDBusObjectPath, QVariantMap)));
    bus.connect(
        kBluezDest,
        QStringLiteral("/"),
        kObjMgrIface,
        QStringLiteral("InterfacesRemoved"),
        this,
        SLOT(onInterfacesRemoved(QDBusObjectPath, QStringList)));
    bus.connect(
        kBluezDest,
        QString(),
        kPropsIface,
        QStringLiteral("PropertiesChanged"),
        this,
        SLOT(onPropertiesChanged(QString, QVariantMap, QStringList)));
}

BluetoothState BluezDbusBackend::fetchState() {
    BluetoothState st;
    auto bus = QDBusConnection::systemBus();
    if (!bus.isConnected()) {
        return st;
    }

    QDBusMessage msg = QDBusMessage::createMethodCall(
        kBluezDest, QStringLiteral("/"), kObjMgrIface, QStringLiteral("GetManagedObjects"));
    QDBusMessage reply = bus.call(msg);
    if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty()) {
        return st;
    }

    const QVariant arg0 = reply.arguments().at(0);
    if (!arg0.canConvert<QDBusArgument>()) {
        return st;
    }

    const auto rootArg = arg0.value<QDBusArgument>();
    rootArg.beginMap();
    while (!rootArg.atEnd()) {
        QDBusObjectPath objPath;
        QMap<QString, QVariantMap> ifaces;
        rootArg.beginMapEntry();
        rootArg >> objPath >> ifaces;
        rootArg.endMapEntry();

        const std::string pathStr = objPath.path().toStdString();
        if (ifaces.contains(QLatin1String(kAdapterIface))) {
            const QVariantMap& p = ifaces.value(QLatin1String(kAdapterIface));
            AdapterInfo a;
            a.path = pathStr;
            a.name = p.value("Name").toString().toStdString();
            a.address = p.value("Address").toString().toStdString();
            a.powered = p.value("Powered").toBool();
            a.discovering = p.value("Discovering").toBool();
            st.adapters.push_back(std::move(a));
        }
        if (ifaces.contains(QLatin1String(kDeviceIface))) {
            const QVariantMap& p = ifaces.value(QLatin1String(kDeviceIface));
            Device d;
            d.path = pathStr;
            d.address = p.value("Address").toString().toStdString();
            d.name = p.value("Name").toString().toStdString();
            d.alias = p.value("Alias").toString().toStdString();
            d.paired = p.value("Paired").toBool();
            d.trusted = p.value("Trusted").toBool();
            d.blocked = p.value("Blocked").toBool();
            d.connected = p.value("Connected").toBool();
            d.deviceClass = p.value("Class").toUInt();
            d.icon = p.value("Icon").toString().toStdString();
            d.rssi = static_cast<int16_t>(p.value("RSSI").toInt());
            d.legacyPairing = p.value("LegacyPairing").toBool();
            const QStringList rawUuids = p.value("UUIDs").toStringList();
            d.uuids.reserve(static_cast<size_t>(rawUuids.size()));
            for (const auto& u : rawUuids) {
                d.uuids.push_back(u.toStdString());
            }
            if (ifaces.contains(QLatin1String(kBatteryIface))) {
                const QVariantMap& bp = ifaces.value(QLatin1String(kBatteryIface));
                const QVariant pct = bp.value("Percentage");
                if (pct.isValid()) {
                    bool ok = false;
                    const int val = pct.toInt(&ok);
                    if (ok && val >= 0 && val <= 100) {
                        d.batteryPercentage = val;
                    }
                }
            }
            st.devices.push_back(std::move(d));
        }
    }
    rootArg.endMap();

    BluezManager::populateDerivedLists(st);
    return st;
}

bool BluezDbusBackend::callVoid(
    const std::string& path, const char* iface, const char* method, std::string* errOut) {
    auto bus = QDBusConnection::systemBus();
    QDBusInterface obj(kBluezDest, QString::fromStdString(path), QString::fromLatin1(iface), bus);
    QDBusReply<void> reply = obj.call(QString::fromLatin1(method));
    if (!reply.isValid()) {
        if (errOut != nullptr) {
            *errOut = reply.error().message().toStdString();
        }
        return false;
    }
    return true;
}

bool BluezDbusBackend::setProperty(
    const std::string& path, const char* iface, const char* prop, const QVariant& val, std::string* errOut) {
    auto bus = QDBusConnection::systemBus();
    QDBusMessage msg = QDBusMessage::createMethodCall(
        kBluezDest, QString::fromStdString(path), kPropsIface, QStringLiteral("Set"));
    msg << QString::fromLatin1(iface) << QString::fromLatin1(prop) << QVariant::fromValue(QDBusVariant(val));
    QDBusReply<void> reply = bus.call(msg);
    if (!reply.isValid()) {
        if (errOut != nullptr) {
            *errOut = reply.error().message().toStdString();
        }
        return false;
    }
    return true;
}

bool BluezDbusBackend::setAdapterPowered(const std::string& adapterPath, bool powered, std::string* errOut) {
    return setProperty(adapterPath, kAdapterIface, "Powered", powered, errOut);
}

bool BluezDbusBackend::startDiscovery(const std::string& adapterPath, std::string* errOut) {
    return callVoid(adapterPath, kAdapterIface, "StartDiscovery", errOut);
}

bool BluezDbusBackend::stopDiscovery(const std::string& adapterPath, std::string* errOut) {
    return callVoid(adapterPath, kAdapterIface, "StopDiscovery", errOut);
}

bool BluezDbusBackend::pairDevice(const std::string& devicePath, std::string* errOut) {
    return callVoid(devicePath, kDeviceIface, "Pair", errOut);
}

bool BluezDbusBackend::connectDevice(const std::string& devicePath, std::string* errOut) {
    return callVoid(devicePath, kDeviceIface, "Connect", errOut);
}

bool BluezDbusBackend::disconnectDevice(const std::string& devicePath, std::string* errOut) {
    return callVoid(devicePath, kDeviceIface, "Disconnect", errOut);
}

bool BluezDbusBackend::setDeviceTrusted(const std::string& devicePath, bool trusted, std::string* errOut) {
    return setProperty(devicePath, kDeviceIface, "Trusted", trusted, errOut);
}

bool BluezDbusBackend::removeDevice(
    const std::string& adapterPath, const std::string& devicePath, std::string* errOut) {
    auto bus = QDBusConnection::systemBus();
    QDBusInterface adapter(kBluezDest, QString::fromStdString(adapterPath), kAdapterIface, bus);
    QDBusReply<void> reply = adapter.call(QStringLiteral("RemoveDevice"), QDBusObjectPath(QString::fromStdString(devicePath)));
    if (!reply.isValid()) {
        if (errOut != nullptr) {
            *errOut = reply.error().message().toStdString();
        }
        return false;
    }
    return true;
}

void BluezDbusBackend::onInterfacesAdded(const QDBusObjectPath&, const QVariantMap&) {
    emit topologyChanged();
}

void BluezDbusBackend::onInterfacesRemoved(const QDBusObjectPath&, const QStringList&) {
    emit topologyChanged();
}

void BluezDbusBackend::onPropertiesChanged(const QString& iface, const QVariantMap&, const QStringList&) {
    if (iface == QLatin1String(kAdapterIface) || iface == QLatin1String(kDeviceIface) ||
        iface == QLatin1String(kBatteryIface)) {
        emit topologyChanged();
    }
}

BluezManager::BluezManager(
    std::unique_ptr<IBluezBackend> backend,
    std::unique_ptr<sony::IAccessoryBatterySource> accessorySource,
    QObject* parent)
    : QObject(parent), backend_(std::move(backend)), accessorySource_(std::move(accessorySource)) {
    if (backend_ == nullptr || !backend_->isAvailable()) {
        return;
    }
    if (accessorySource_ == nullptr) {
        accessorySource_ = std::make_unique<sony::SonySessionManager>();
    }
    connect(
        accessorySource_.get(),
        &sony::IAccessoryBatterySource::batteryChanged,
        this,
        &BluezManager::onAccessoryBatteryChanged);
    connect(backend_.get(), &IBluezBackend::topologyChanged, this, &BluezManager::refreshState);
    refreshState();
}

void BluezManager::populateDerivedLists(BluetoothState& st) {
    st.powered = false;
    st.discovering = false;
    for (const auto& a : st.adapters) {
        st.powered = st.powered || a.powered;
        st.discovering = st.discovering || a.discovering;
    }
    std::sort(st.devices.begin(), st.devices.end(), [](const Device& a, const Device& b) {
        if (a.connected != b.connected) {
            return a.connected > b.connected;
        }
        if (a.paired != b.paired) {
            return a.paired > b.paired;
        }
        return a.alias < b.alias;
    });
    st.pairedDevices.clear();
    st.connectedDevices.clear();
    for (const auto& d : st.devices) {
        if (d.paired) {
            st.pairedDevices.push_back(d);
        }
        if (d.connected) {
            st.connectedDevices.push_back(d);
        }
    }
}

void BluezManager::applyAccessoryState(BluetoothState& st) {
    if (accessorySource_ == nullptr) {
        return;
    }
    for (auto& d : st.devices) {
        const auto reading = accessorySource_->readingFor(d.address);
        if (!reading.has_value() || !reading->hasReading()) {
            continue;
        }
        d.accessory = reading;
        if (!d.batteryPercentage.has_value() && reading->main.has_value()) {
            d.batteryPercentage = reading->main;
        }
    }
}

void BluezManager::onAccessoryBatteryChanged() {
    BluetoothState next;
    {
        std::unique_lock lock(stateMu_);
        next = state_;
        for (auto& d : next.devices) {
            d.accessory.reset();
        }
        applyAccessoryState(next);
        populateDerivedLists(next);
        state_ = next;
    }
    if (ipcServer_ != nullptr) {
        ipcServer_->publishEvent("bluetooth", [&next](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            serializeState(doc, obj, next);
            return obj;
        });
    }
}

void BluezManager::refreshState() {
    if (backend_ == nullptr) {
        return;
    }
    BluetoothState next = backend_->fetchState();
    if (accessorySource_ != nullptr) {
        std::vector<sony::SonyDeviceTarget> targets;
        for (const auto& d : next.devices) {
            if (!d.connected) {
                continue;
            }
            const std::string& displayName = d.name.empty() ? d.alias : d.name;
            if (sony::matchesSonyAudioDevice(displayName, d.deviceClass, d.icon, d.uuids)) {
                targets.push_back(sony::SonyDeviceTarget{
                    .address = d.address,
                    .name = displayName,
                    .uuids = d.uuids,
                });
            }
        }
        accessorySource_->syncDevices(targets);
    }
    applyAccessoryState(next);
    populateDerivedLists(next);
    {
        std::unique_lock lock(stateMu_);
        state_ = next;
        available_ = !state_.adapters.empty();
    }
    if (ipcServer_ != nullptr) {
        ipcServer_->publishEvent("bluetooth", [&next](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            serializeState(doc, obj, next);
            return obj;
        });
    }
}

BluetoothState BluezManager::getState() const {
    std::shared_lock lock(stateMu_);
    return state_;
}

std::string BluezManager::primaryAdapterPath() const {
    std::shared_lock lock(stateMu_);
    if (state_.adapters.empty()) {
        return {};
    }
    return state_.adapters.front().path;
}

std::string BluezManager::adapterForDevice(const std::string& devicePath) const {
    const size_t pos = devicePath.find("/dev_");
    if (pos != std::string::npos) {
        return devicePath.substr(0, pos);
    }
    return primaryAdapterPath();
}

bool BluezManager::setPowered(bool powered, std::string* errOut) {
    const std::string adapter = primaryAdapterPath();
    if (adapter.empty() || backend_ == nullptr) {
        if (errOut != nullptr) {
            *errOut = "no bluetooth adapter available";
        }
        return false;
    }
    if (!backend_->setAdapterPowered(adapter, powered, errOut)) {
        return false;
    }
    refreshState();
    return true;
}

bool BluezManager::togglePowered(std::string* errOut) {
    return setPowered(!getState().powered, errOut);
}

bool BluezManager::startDiscovery(std::string* errOut) {
    const std::string adapter = primaryAdapterPath();
    if (adapter.empty() || backend_ == nullptr) {
        if (errOut != nullptr) {
            *errOut = "no bluetooth adapter available";
        }
        return false;
    }
    if (!backend_->startDiscovery(adapter, errOut)) {
        return false;
    }
    refreshState();
    return true;
}

bool BluezManager::stopDiscovery(std::string* errOut) {
    const std::string adapter = primaryAdapterPath();
    if (adapter.empty() || backend_ == nullptr) {
        if (errOut != nullptr) {
            *errOut = "no bluetooth adapter available";
        }
        return false;
    }
    if (!backend_->stopDiscovery(adapter, errOut)) {
        return false;
    }
    refreshState();
    return true;
}

void BluezManager::serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const BluetoothState& st) {
    doc.addBool(obj, "powered", st.powered);
    doc.addBool(obj, "discovering", st.discovering);

    auto addAdapters = [&](const char* key, const std::vector<AdapterInfo>& list) {
        yyjson_mut_val* arr = doc.newArr();
        for (const auto& a : list) {
            yyjson_mut_val* item = doc.newObj();
            doc.addStr(item, "path", a.path);
            doc.addStr(item, "name", a.name);
            doc.addStr(item, "address", a.address);
            doc.addBool(item, "powered", a.powered);
            doc.addBool(item, "discovering", a.discovering);
            doc.arrAddVal(arr, item);
        }
        doc.addVal(obj, key, arr);
    };
    auto addDevices = [&](const char* key, const std::vector<Device>& list) {
        yyjson_mut_val* arr = doc.newArr();
        for (const auto& d : list) {
            yyjson_mut_val* item = doc.newObj();
            serializeDevice(doc, item, d);
            doc.arrAddVal(arr, item);
        }
        doc.addVal(obj, key, arr);
    };

    addAdapters("adapters", st.adapters);
    addDevices("devices", st.devices);
    addDevices("pairedDevices", st.pairedDevices);
    addDevices("connectedDevices", st.connectedDevices);
}

void BluezManager::registerIpc(ipc::IpcServer& server) {
    ipcServer_ = &server;
    if (!available_) {
        return;
    }
    server.addCapability("bluetooth");
    server.registerSubscriptionService("bluetooth", [this](ipc::JsonMutDoc& doc) {
        const BluetoothState st = getState();
        yyjson_mut_val* obj = doc.newObj();
        serializeState(doc, obj, st);
        return obj;
    });

    server.router().handlePrefix("bluetooth.", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        if (req.method == "bluetooth.getState") {
            const BluetoothState st = getState();
            conn.respondWith(req.id, [&st](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                serializeState(doc, obj, st);
                return obj;
            });
            return;
        }

        std::string err;
        bool ok = false;
        if (req.method == "bluetooth.startDiscovery") {
            ok = startDiscovery(&err);
        } else if (req.method == "bluetooth.stopDiscovery") {
            ok = stopDiscovery(&err);
        } else if (req.method == "bluetooth.setPowered") {
            const auto p = ipc::json::getBool(req.params, "powered");
            if (!p.has_value()) {
                conn.respondError(req.id, "powered is required");
                return;
            }
            ok = setPowered(*p, &err);
        } else if (req.method == "bluetooth.togglePowered") {
            ok = togglePowered(&err);
        } else {
            const auto dev = ipc::json::getStr(req.params, "device");
            if (!dev.has_value() || dev->empty()) {
                conn.respondError(req.id, "device is required");
                return;
            }
            const std::string devPath(*dev);
            if (req.method == "bluetooth.pair") {
                ok = backend_->pairDevice(devPath, &err);
            } else if (req.method == "bluetooth.connect") {
                ok = backend_->connectDevice(devPath, &err);
            } else if (req.method == "bluetooth.disconnect") {
                ok = backend_->disconnectDevice(devPath, &err);
            } else if (req.method == "bluetooth.trust") {
                ok = backend_->setDeviceTrusted(devPath, true, &err);
            } else if (req.method == "bluetooth.untrust") {
                ok = backend_->setDeviceTrusted(devPath, false, &err);
            } else if (req.method == "bluetooth.remove") {
                ok = backend_->removeDevice(adapterForDevice(devPath), devPath, &err);
            } else {
                conn.respondError(req.id, "unknown method: " + std::string(req.method));
                return;
            }
            if (ok) {
                refreshState();
            }
        }

        if (!ok) {
            conn.respondError(req.id, err);
            return;
        }
        conn.respondSuccess(req.id);
    });
}

}  // namespace dms::bluez
