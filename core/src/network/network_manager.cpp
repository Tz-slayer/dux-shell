#include "network/network_manager.hpp"

#include "network/network_ext.hpp"

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusReply>
#include <QDBusVariant>
#include <QHash>
#include <QHostAddress>
#include <QUuid>

#include <algorithm>
#include <mutex>
#include <unordered_map>

using NmSettingsDict = QMap<QString, QVariantMap>;
Q_DECLARE_METATYPE(NmSettingsDict)

namespace dms::network {

namespace {

constexpr const char* kNmDest = "org.freedesktop.NetworkManager";
constexpr const char* kNmPath = "/org/freedesktop/NetworkManager";
constexpr const char* kNmIface = "org.freedesktop.NetworkManager";
constexpr const char* kNmDevIface = "org.freedesktop.NetworkManager.Device";
constexpr const char* kNmWiredIface = "org.freedesktop.NetworkManager.Device.Wired";
constexpr const char* kNmWifiIface = "org.freedesktop.NetworkManager.Device.Wireless";
constexpr const char* kNmApIface = "org.freedesktop.NetworkManager.AccessPoint";
constexpr const char* kNmIp4Iface = "org.freedesktop.NetworkManager.IP4Config";
constexpr const char* kNmIp6Iface = "org.freedesktop.NetworkManager.IP6Config";
constexpr const char* kNmActiveIface = "org.freedesktop.NetworkManager.Connection.Active";
constexpr const char* kNmSettingsPath = "/org/freedesktop/NetworkManager/Settings";
constexpr const char* kNmSettingsIface = "org.freedesktop.NetworkManager.Settings";
constexpr const char* kNmConnIface = "org.freedesktop.NetworkManager.Settings.Connection";
constexpr const char* kPropsIface = "org.freedesktop.DBus.Properties";

// NetworkManager device type constants (NMDeviceType).
constexpr uint32_t kNmDeviceEthernet = 1;
constexpr uint32_t kNmDeviceWifi = 2;
// NMDeviceStateActivated = 100
constexpr uint32_t kNmDeviceStateActivated = 100;

QVariantMap getAllProps(QDBusConnection& bus, const QString& path, const char* iface) {
    QDBusMessage msg = QDBusMessage::createMethodCall(kNmDest, path, kPropsIface, QStringLiteral("GetAll"));
    msg << QString::fromLatin1(iface);
    QDBusReply<QVariantMap> reply = bus.call(msg);
    return reply.isValid() ? reply.value() : QVariantMap{};
}

std::string deviceStateString(uint32_t s) {
    switch (s) {
        case 100:
            return "activated";
        case 30:
            return "disconnected";
        case 20:
            return "unavailable";
        case 40:
        case 50:
        case 60:
        case 70:
        case 80:
        case 90:
            return "connecting";
        default:
            return "unknown";
    }
}

std::string extractFirstIp4(QDBusConnection& bus, const QString& ip4Path) {
    if (ip4Path.isEmpty() || ip4Path == QLatin1String("/")) {
        return {};
    }
    const QVariantMap props = getAllProps(bus, ip4Path, kNmIp4Iface);
    const QVariant addrVar = props.value("AddressData");
    if (!addrVar.canConvert<QDBusArgument>()) {
        return {};
    }
    const auto arr = addrVar.value<QDBusArgument>();
    arr.beginArray();
    std::string out;
    if (!arr.atEnd()) {
        QVariantMap entry;
        arr >> entry;
        out = entry.value("address").toString().toStdString();
    }
    arr.endArray();
    return out;
}

WiredIpInfo readWiredIpInfo(QDBusConnection& bus, const QVariant& object, bool ipv6) {
    const auto path = object.value<QDBusObjectPath>().path();
    if (path.isEmpty() || path == QLatin1String("/")) return {};
    const auto props = getAllProps(bus, path, ipv6 ? kNmIp6Iface : kNmIp4Iface);
    WiredIpInfo result;
    result.gateway = props.value(QStringLiteral("Gateway")).toString().toStdString();
    for (const auto& address : qdbus_cast<QList<QVariantMap>>(props.value(QStringLiteral("AddressData")))) {
        const auto ip = address.value(QStringLiteral("address")).toString();
        if (QHostAddress(ip).isNull()) continue;
        bool valid = false;
        const auto prefix = address.value(QStringLiteral("prefix")).toUInt(&valid);
        if (valid && prefix <= (ipv6 ? 128U : 32U)) {
            result.addresses.push_back(ip.toStdString() + "/" + std::to_string(prefix));
        }
    }

    QStringList dns;
    for (const auto& nameserver : qdbus_cast<QList<QVariantMap>>(props.value(QStringLiteral("NameserverData")))) {
        const auto ip = nameserver.value(QStringLiteral("address")).toString();
        if (!QHostAddress(ip).isNull()) dns.push_back(ip);
    }
    if (ipv6 && dns.empty()) {
        for (const auto& nameserver : qdbus_cast<QList<QByteArray>>(props.value(QStringLiteral("Nameservers")))) {
            if (nameserver.size() != 16) continue;
            const auto* packed = reinterpret_cast<const quint8*>(nameserver.constData());
            dns.push_back(QHostAddress(packed).toString());
        }
    }
    result.dns = dns.join(QStringLiteral("; ")).toStdString();
    return result;
}

void serializeWiredIpInfo(ipc::JsonMutDoc& doc, yyjson_mut_val* parent, const char* key, const WiredIpInfo& info) {
    auto* object = doc.newObj();
    auto* addresses = doc.newArr();
    for (const auto& address : info.addresses) doc.arrAddStr(addresses, address);
    doc.addVal(object, "ips", addresses);
    doc.addStr(object, "gateway", info.gateway);
    doc.addStr(object, "dns", info.dns);
    doc.addVal(parent, key, object);
}

uint32_t freqToChannel(uint32_t mhz) noexcept {
    if (mhz >= 2412 && mhz <= 2472) {
        return (mhz - 2407) / 5;
    }
    if (mhz == 2484) {
        return 14;
    }
    if (mhz >= 5180 && mhz <= 5825) {
        return (mhz - 5000) / 5;
    }
    return 0;
}

void serializeWifiNet(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const WiFiNetwork& n) {
    doc.addStr(obj, "ssid", n.ssid);
    doc.addStr(obj, "bssid", n.bssid);
    doc.addUInt(obj, "signal", n.signal);
    doc.addBool(obj, "secured", n.secured);
    doc.addBool(obj, "enterprise", n.enterprise);
    doc.addBool(obj, "connected", n.connected);
    doc.addBool(obj, "saved", n.saved);
    doc.addBool(obj, "autoconnect", n.autoconnect);
    doc.addBool(obj, "hidden", n.hidden);
    doc.addBool(obj, "outOfRange", n.outOfRange);
    doc.addUInt(obj, "frequency", n.frequency);
    doc.addStr(obj, "mode", n.mode);
    doc.addUInt(obj, "rate", n.rate);
    doc.addUInt(obj, "channel", n.channel);
    if (!n.device.empty()) {
        doc.addStr(obj, "device", n.device);
    }
}

}  // namespace

NetworkManagerDbusBackend::NetworkManagerDbusBackend(QObject* parent) : INetworkBackend(parent) {
    qDBusRegisterMetaType<NmSettingsDict>();
    dirtyTimer_.setSingleShot(true);
    dirtyTimer_.setInterval(150);
    connect(&dirtyTimer_, &QTimer::timeout, this, &NetworkManagerDbusBackend::stateDirty);

    auto bus = QDBusConnection::systemBus();
    if (!bus.isConnected()) {
        return;
    }
    // Note: NetworkManager D-Bus policy denies org.freedesktop.DBus.Peer.Ping to unprivileged users;
    // check service ownership on the bus daemon instead.
    available_ = bus.interface() != nullptr && bus.interface()->isServiceRegistered(QString::fromLatin1(kNmDest));
    if (!available_) {
        return;
    }

    bus.connect(
        kNmDest,
        kNmPath,
        kNmIface,
        QStringLiteral("StateChanged"),
        this,
        SLOT(onNmStateChanged(uint32_t)));
    bus.connect(
        kNmDest,
        QString(),
        kPropsIface,
        QStringLiteral("PropertiesChanged"),
        this,
        SLOT(onNmPropertiesChanged(QString, QVariantMap, QStringList)));
}

void NetworkManagerDbusBackend::scheduleDirty() {
    if (!dirtyTimer_.isActive()) {
        dirtyTimer_.start();
    }
}

NetworkState NetworkManagerDbusBackend::fetchState() {
    NetworkState st;
    auto bus = QDBusConnection::systemBus();
    if (!bus.isConnected()) {
        return st;
    }

    const QVariantMap nmProps = getAllProps(bus, QString::fromLatin1(kNmPath), kNmIface);
    st.wifiEnabled = nmProps.value("WirelessEnabled").toBool();

    // Fetch saved connections (WiFi SSIDs & autoconnect flags, plus VPN profiles).
    std::unordered_map<std::string, bool> savedSsids;
    std::unordered_map<std::string, bool> savedAutoconnect;
    QDBusInterface settingsMgr(kNmDest, kNmSettingsPath, kNmSettingsIface, bus);
    QDBusReply<QList<QDBusObjectPath>> connPaths = settingsMgr.call(QStringLiteral("ListConnections"));
    if (connPaths.isValid()) {
        for (const auto& cp : connPaths.value()) {
            QDBusMessage getSet = QDBusMessage::createMethodCall(
                kNmDest, cp.path(), kNmConnIface, QStringLiteral("GetSettings"));
            QDBusMessage setReply = bus.call(getSet);
            if (setReply.type() != QDBusMessage::ReplyMessage || setReply.arguments().isEmpty()) {
                continue;
            }
            const QVariant arg0 = setReply.arguments().at(0);
            if (!arg0.canConvert<QDBusArgument>()) {
                continue;
            }
            QMap<QString, QVariantMap> settings;
            arg0.value<QDBusArgument>() >> settings;
            const QVariantMap& conn = settings.value("connection");
            const std::string cType = conn.value("type").toString().toStdString();
            if (cType == "802-11-wireless") {
                const QByteArray ssidBytes = settings.value("802-11-wireless").value("ssid").toByteArray();
                if (!ssidBytes.isEmpty()) {
                    const std::string ssid = ssidBytes.toStdString();
                    savedSsids[ssid] = true;
                    savedAutoconnect[ssid] = conn.value("autoconnect", true).toBool();
                }
            } else if (cType == "802-3-ethernet" && conn.value("controller").toString().isEmpty() &&
                       conn.value("master").toString().isEmpty()) {
                st.wiredConnections.push_back(WiredConnection{
                    .path = cp.path().toStdString(),
                    .id = conn.value("id").toString().toStdString(),
                    .uuid = conn.value("uuid").toString().toStdString(),
                    .device = {},
                });
            } else if (cType == "vpn" || cType == "wireguard") {
                VPNProfile vp;
                vp.name = conn.value("id").toString().toStdString();
                vp.uuid = conn.value("uuid").toString().toStdString();
                vp.type = cType;
                vp.serviceType = settings.value("vpn").value("service-type").toString().toStdString();
                vp.autoconnect = conn.value("autoconnect").toBool();
                st.vpnProfiles.push_back(std::move(vp));
            }
        }
    }

    // Active connections (VPNs + primary connection)
    const QString primaryPath = nmProps.value("PrimaryConnection").value<QDBusObjectPath>().path();
    const auto activePaths = qdbus_cast<QList<QDBusObjectPath>>(nmProps.value("ActiveConnections"));
    QHash<QString, std::string> ethernetByActivePath;
    for (const auto& ap : activePaths) {
        const QVariantMap actProps = getAllProps(bus, ap.path(), kNmActiveIface);
        const std::string actType = actProps.value("Type").toString().toStdString();
        if (ap.path() == primaryPath && !actType.empty()) {
            st.primaryConnection = actProps.value("Id").toString().toStdString();
        }
        if (actType == "802-3-ethernet") {
            ethernetByActivePath.insert(ap.path(), actProps.value("Uuid").toString().toStdString());
        }
        if (actType == "vpn" || actType == "wireguard") {
            VPNActive va;
            va.name = actProps.value("Id").toString().toStdString();
            va.uuid = actProps.value("Uuid").toString().toStdString();
            va.type = actType;
            va.state = "activated";
            st.vpnActive.push_back(std::move(va));
        }
    }

    // Devices
    QDBusInterface nm(kNmDest, kNmPath, kNmIface, bus);
    QDBusReply<QList<QDBusObjectPath>> devReply = nm.call(QStringLiteral("GetDevices"));
    if (!devReply.isValid()) {
        return st;
    }

    auto readAp = [&](const QString& apPathStr, const QString& activeApPath, const std::string& devName, bool devConnected, uint32_t deviceRate) -> std::optional<WiFiNetwork> {
        const QVariantMap apProps = getAllProps(bus, apPathStr, kNmApIface);
        const QByteArray ssidRaw = apProps.value("Ssid").toByteArray();
        if (ssidRaw.isEmpty()) {
            return std::nullopt;
        }
        WiFiNetwork net;
        net.ssid = ssidRaw.toStdString();
        net.bssid = apProps.value("HwAddress").toString().toStdString();
        net.signal = static_cast<uint8_t>(apProps.value("Strength").toUInt());
        net.frequency = apProps.value("Frequency").toUInt();
        net.channel = freqToChannel(net.frequency);
        net.rate = apProps.value("MaxBitrate").toUInt() / 1000;
        const uint32_t flags = apProps.value("Flags").toUInt();
        const uint32_t wpa = apProps.value("WpaFlags").toUInt();
        const uint32_t rsn = apProps.value("RsnFlags").toUInt();
        net.secured = (flags != 0 || wpa != 0 || rsn != 0);
        net.enterprise = ((wpa & 0x200U) != 0 || (rsn & 0x200U) != 0);
        net.saved = savedSsids.find(net.ssid) != savedSsids.end();
        if (auto acIt = savedAutoconnect.find(net.ssid); acIt != savedAutoconnect.end()) {
            net.autoconnect = acIt->second;
        }
        net.connected = (apPathStr == activeApPath && devConnected);
        if (net.connected && deviceRate > 0) net.rate = deviceRate / 1000;
        net.device = devName;
        return net;
    };

    for (const auto& dp : devReply.value()) {
        const QVariantMap dProps = getAllProps(bus, dp.path(), kNmDevIface);
        const uint32_t devType = dProps.value("DeviceType").toUInt();
        const uint32_t devState = dProps.value("State").toUInt();
        const std::string ifaceName = dProps.value("Interface").toString().toStdString();
        if (devType == kNmDeviceEthernet) {
            if (devState <= 10 || ifaceName.rfind("veth", 0) == 0) {
                continue;
            }
            const std::string ip4 = extractFirstIp4(bus, dProps.value("Ip4Config").value<QDBusObjectPath>().path());
            const QVariantMap wProps = getAllProps(bus, dp.path(), kNmWiredIface);
            EthernetDevice ed;
            ed.name = ifaceName;
            ed.hwAddress = wProps.value("HwAddress").toString().toStdString();
            ed.state = deviceStateString(devState);
            ed.connected = (devState == kNmDeviceStateActivated);
            ed.ip = ip4;
            ed.speed = wProps.value("Speed").toUInt();
            ed.driver = dProps.value("Driver").toString().toStdString();
            const QString active = dProps.value("ActiveConnection").value<QDBusObjectPath>().path();
            ed.connectionUuid = ethernetByActivePath.value(active);
            const auto availableProfiles = qdbus_cast<QList<QDBusObjectPath>>(dProps.value("AvailableConnections"));
            for (auto& profile : st.wiredConnections) {
                if (ed.connected && profile.uuid == ed.connectionUuid && !profile.uuid.empty()) {
                    profile.device = ed.name;
                    profile.active = true;
                }
                if (availableProfiles.contains(QDBusObjectPath(QString::fromStdString(profile.path)))) {
                    ed.profileUuids.push_back(profile.uuid);
                }
            }
            if (ed.connected && (st.ethernetDevice.empty() || active == primaryPath)) {
                st.ethernetConnected = true;
                st.ethernetDevice = ed.name;
                st.ethernetIP = ed.ip;
                st.ethernetConnectionUuid = ed.connectionUuid;
            }
            st.ethernetDevices.push_back(std::move(ed));
        } else if (devType == kNmDeviceWifi) {
            const std::string ip4 = extractFirstIp4(bus, dProps.value("Ip4Config").value<QDBusObjectPath>().path());
            const QVariantMap wfProps = getAllProps(bus, dp.path(), kNmWifiIface);
            const QString activeApPath = wfProps.value("ActiveAccessPoint").value<QDBusObjectPath>().path();
            const auto deviceRate = wfProps.value("Bitrate").toUInt();

            WiFiDevice wd;
            wd.name = ifaceName;
            wd.hwAddress = wfProps.value("HwAddress").toString().toStdString();
            wd.state = deviceStateString(devState);
            wd.connected = (devState == kNmDeviceStateActivated);
            wd.ip = ip4;

            QDBusInterface wf(kNmDest, dp.path(), kNmWifiIface, bus);
            QDBusReply<QList<QDBusObjectPath>> aps = wf.call(QStringLiteral("GetAllAccessPoints"));
            bool matchedActiveAp = false;
            if (aps.isValid()) {
                for (const auto& apPath : aps.value()) {
                    auto net = readAp(apPath.path(), activeApPath, wd.name, wd.connected, deviceRate);
                    if (!net.has_value()) {
                        continue;
                    }
                    if (net->connected) {
                        matchedActiveAp = true;
                        wd.ssid = net->ssid;
                        wd.bssid = net->bssid;
                        wd.signal = net->signal;
                    }
                    wd.networks.push_back(std::move(*net));
                }
            }
            if (!matchedActiveAp && wd.connected && !activeApPath.isEmpty() && activeApPath != QLatin1String("/")) {
                if (auto net = readAp(activeApPath, activeApPath, wd.name, true, deviceRate)) {
                    wd.ssid = net->ssid;
                    wd.bssid = net->bssid;
                    wd.signal = net->signal;
                    wd.networks.push_back(std::move(*net));
                }
            }

            if (st.wifiDevicePath.empty() || wd.connected) {
                st.wifiDevicePath = dp.path().toStdString();
                st.activeAccessPointPath = (activeApPath != QLatin1String("/")) ? activeApPath.toStdString() : std::string{};
            }
            if (wd.connected) {
                st.wifiConnected = true;
                st.wifiDevice = wd.name;
                st.wifiIP = wd.ip;
                st.wifiSSID = wd.ssid;
                st.wifiBSSID = wd.bssid;
                st.wifiSignal = wd.signal;
                const QString acPath = dProps.value("ActiveConnection").value<QDBusObjectPath>().path();
                if (!acPath.isEmpty() && acPath != QLatin1String("/")) {
                    st.wifiConnectionUuid = getAllProps(bus, acPath, kNmActiveIface).value("Uuid").toString().toStdString();
                }
            }
            st.wifiDevices.push_back(std::move(wd));
        }
    }

    for (const auto& [ssid, _] : savedSsids) {
        WiFiNetwork saved;
        saved.ssid = ssid;
        saved.saved = true;
        saved.autoconnect = savedAutoconnect[ssid];
        saved.outOfRange = true;
        st.savedWifiNetworks.push_back(std::move(saved));
    }

    return st;
}

bool NetworkManagerDbusBackend::setWifiEnabled(bool enabled, std::string* errOut) {
    auto bus = QDBusConnection::systemBus();
    QDBusMessage msg = QDBusMessage::createMethodCall(kNmDest, kNmPath, kPropsIface, QStringLiteral("Set"));
    msg << QString::fromLatin1(kNmIface) << QStringLiteral("WirelessEnabled")
        << QVariant::fromValue(QDBusVariant(enabled));
    QDBusReply<void> reply = bus.call(msg);
    if (!reply.isValid()) {
        if (errOut != nullptr) {
            *errOut = reply.error().message().toStdString();
        }
        return false;
    }
    return true;
}


bool NetworkManagerDbusBackend::requestWifiScan(const std::string& deviceName, std::string* errOut) {
    auto bus = QDBusConnection::systemBus();
    QDBusInterface nm(kNmDest, kNmPath, kNmIface, bus);
    QDBusReply<QList<QDBusObjectPath>> devReply = nm.call(QStringLiteral("GetDevices"));
    if (!devReply.isValid()) {
        if (errOut != nullptr) {
            *errOut = devReply.error().message().toStdString();
        }
        return false;
    }

    for (const auto& dp : devReply.value()) {
        const QVariantMap dProps = getAllProps(bus, dp.path(), kNmDevIface);
        if (dProps.value("DeviceType").toUInt() != kNmDeviceWifi) {
            continue;
        }
        if (!deviceName.empty() && dProps.value("Interface").toString().toStdString() != deviceName) {
            continue;
        }
        QDBusInterface wf(kNmDest, dp.path(), kNmWifiIface, bus);
        wf.call(QStringLiteral("RequestScan"), QVariantMap{});
    }
    return true;
}


bool NetworkManagerDbusBackend::disconnectDevice(const std::string& deviceName, std::string* errOut) {
    auto bus = QDBusConnection::systemBus();
    QDBusInterface nm(kNmDest, kNmPath, kNmIface, bus);
    QDBusReply<QDBusObjectPath> devPath = nm.call(
        QStringLiteral("GetDeviceByIpIface"), QString::fromStdString(deviceName));
    if (!devPath.isValid()) {
        if (errOut != nullptr) {
            *errOut = devPath.error().message().toStdString();
        }
        return false;
    }
    QDBusInterface dev(kNmDest, devPath.value().path(), kNmDevIface, bus);
    QDBusReply<void> reply = dev.call(QStringLiteral("Disconnect"));
    if (!reply.isValid()) {
        if (errOut != nullptr) {
            *errOut = reply.error().message().toStdString();
        }
        return false;
    }
    return true;
}


bool NetworkManagerDbusBackend::deactivateAllVpns(std::string* errOut) {
    auto bus = QDBusConnection::systemBus();
    const QVariantMap nmProps = getAllProps(bus, QString::fromLatin1(kNmPath), kNmIface);
    QDBusInterface nm(kNmDest, kNmPath, kNmIface, bus);
    const auto activePaths = nmProps.value("ActiveConnections").value<QList<QDBusObjectPath>>();
    for (const auto& ap : activePaths) {
        const QVariantMap actProps = getAllProps(bus, ap.path(), kNmActiveIface);
        const QString t = actProps.value("Type").toString();
        if (t == QLatin1String("vpn") || t == QLatin1String("wireguard")) {
            QDBusReply<void> r = nm.call(QStringLiteral("DeactivateConnection"), QVariant::fromValue(ap));
            if (!r.isValid() && errOut != nullptr) {
                *errOut = r.error().message().toStdString();
                return false;
            }
        }
    }
    return true;
}

namespace {

QString findDevicePathByIface(QDBusConnection& bus, uint32_t targetType, const std::string& name) {
    QDBusInterface nm(kNmDest, kNmPath, kNmIface, bus);
    QDBusReply<QList<QDBusObjectPath>> devReply = nm.call(QStringLiteral("GetDevices"));
    if (!devReply.isValid()) {
        return QStringLiteral("/");
    }
    for (const auto& dp : devReply.value()) {
        const QVariantMap dProps = getAllProps(bus, dp.path(), kNmDevIface);
        if (dProps.value("DeviceType").toUInt() != targetType) {
            continue;
        }
        if (name.empty() || dProps.value("Interface").toString().toStdString() == name) {
            return dp.path();
        }
    }
    return QStringLiteral("/");
}

}  // namespace

bool NetworkManagerDbusBackend::connectWifi(const WifiConnectParams& p, std::string* errOut) {
    if (p.ssid.empty()) {
        if (errOut) *errOut = "ssid is required";
        return false;
    }
    qDBusRegisterMetaType<NmSettingsDict>();
    auto bus = QDBusConnection::systemBus();
    const QString devPath = findDevicePathByIface(bus, kNmDeviceWifi, p.device);

    if (p.password.empty()) {
        QDBusInterface settings(kNmDest, kNmSettingsPath, kNmSettingsIface, bus);
        QDBusReply<QList<QDBusObjectPath>> conns = settings.call(QStringLiteral("ListConnections"));
        for (const auto& cp : conns.value()) {
            QDBusInterface cIface(kNmDest, cp.path(), kNmConnIface, bus);
            QDBusReply<NmSettingsDict> cDict = cIface.call(QStringLiteral("GetSettings"));
            if (!cDict.isValid()) continue;
            const QVariantMap wifi = cDict.value().value(QStringLiteral("802-11-wireless"));
            if (wifi.value(QStringLiteral("ssid")).toByteArray().toStdString() == p.ssid) {
                QDBusInterface nm(kNmDest, kNmPath, kNmIface, bus);
                QDBusReply<QDBusObjectPath> r = nm.call(
                    QStringLiteral("ActivateConnection"),
                    QVariant::fromValue(cp),
                    QVariant::fromValue(QDBusObjectPath(devPath)),
                    QVariant::fromValue(QDBusObjectPath(QStringLiteral("/"))));
                if (!r.isValid()) {
                    if (errOut) *errOut = r.error().message().toStdString();
                    return false;
                }
                return true;
            }
        }
    }

    NmSettingsDict conn;
    QVariantMap base;
    base.insert(QStringLiteral("id"), QString::fromStdString(p.ssid));
    base.insert(QStringLiteral("type"), QStringLiteral("802-11-wireless"));
    base.insert(QStringLiteral("uuid"), QUuid::createUuid().toString(QUuid::WithoutBraces));
    conn.insert(QStringLiteral("connection"), base);

    QVariantMap wireless;
    wireless.insert(QStringLiteral("ssid"), QByteArray::fromStdString(p.ssid));
    wireless.insert(QStringLiteral("mode"), QStringLiteral("infrastructure"));
    if (p.hidden) {
        wireless.insert(QStringLiteral("hidden"), true);
    }
    conn.insert(QStringLiteral("802-11-wireless"), wireless);

    if (!p.password.empty()) {
        QVariantMap sec;
        sec.insert(QStringLiteral("key-mgmt"), QStringLiteral("wpa-psk"));
        sec.insert(QStringLiteral("psk"), QString::fromStdString(p.password));
        conn.insert(QStringLiteral("802-11-wireless-security"), sec);
    }

    QDBusInterface nm(kNmDest, kNmPath, kNmIface, bus);
    QDBusMessage reply = nm.call(
        QStringLiteral("AddAndActivateConnection"),
        QVariant::fromValue(conn),
        QVariant::fromValue(QDBusObjectPath(devPath)),
        QVariant::fromValue(QDBusObjectPath(QStringLiteral("/"))));
    if (reply.type() == QDBusMessage::ErrorMessage) {
        if (errOut) *errOut = reply.errorMessage().toStdString();
        return false;
    }
    return true;
}

bool NetworkManagerDbusBackend::forgetWifi(const std::string& ssid, std::string* errOut) {
    qDBusRegisterMetaType<NmSettingsDict>();
    auto bus = QDBusConnection::systemBus();
    QDBusInterface settings(kNmDest, kNmSettingsPath, kNmSettingsIface, bus);
    QDBusReply<QList<QDBusObjectPath>> conns = settings.call(QStringLiteral("ListConnections"));
    bool found = false;
    for (const auto& cp : conns.value()) {
        QDBusInterface cIface(kNmDest, cp.path(), kNmConnIface, bus);
        QDBusReply<NmSettingsDict> cDict = cIface.call(QStringLiteral("GetSettings"));
        if (!cDict.isValid()) continue;
        const QVariantMap wifi = cDict.value().value(QStringLiteral("802-11-wireless"));
        if (wifi.value(QStringLiteral("ssid")).toByteArray().toStdString() == ssid) {
            QDBusReply<void> del = cIface.call(QStringLiteral("Delete"));
            if (!del.isValid()) {
                if (errOut) *errOut = del.error().message().toStdString();
                return false;
            }
            found = true;
        }
    }
    if (!found && errOut) *errOut = "saved wifi profile not found: " + ssid;
    return found;
}

bool NetworkManagerDbusBackend::setWifiAutoconnect(const std::string& ssid, bool autoconnect, std::string* errOut) {
    qDBusRegisterMetaType<NmSettingsDict>();
    auto bus = QDBusConnection::systemBus();
    QDBusInterface settings(kNmDest, kNmSettingsPath, kNmSettingsIface, bus);
    QDBusReply<QList<QDBusObjectPath>> conns = settings.call(QStringLiteral("ListConnections"));
    for (const auto& cp : conns.value()) {
        QDBusInterface cIface(kNmDest, cp.path(), kNmConnIface, bus);
        QDBusReply<NmSettingsDict> cDict = cIface.call(QStringLiteral("GetSettings"));
        if (!cDict.isValid()) continue;
        auto dict = cDict.value();
        if (dict.value(QStringLiteral("802-11-wireless")).value(QStringLiteral("ssid")).toByteArray().toStdString() == ssid) {
            dict[QStringLiteral("connection")][QStringLiteral("autoconnect")] = autoconnect;
            QDBusReply<void> upd = cIface.call(QStringLiteral("Update"), QVariant::fromValue(dict));
            if (!upd.isValid()) {
                if (errOut) *errOut = upd.error().message().toStdString();
                return false;
            }
            return true;
        }
    }
    if (errOut) *errOut = "saved wifi profile not found: " + ssid;
    return false;
}

std::optional<WiredNetworkInfo> NetworkManagerDbusBackend::wiredInfo(std::string_view uuid) {
    auto bus = QDBusConnection::systemBus();
    const auto props = getAllProps(bus, QString::fromLatin1(kNmPath), kNmIface);
    const auto wantedUuid = QString::fromUtf8(uuid.data(), static_cast<qsizetype>(uuid.size()));
    for (const auto& active : qdbus_cast<QList<QDBusObjectPath>>(props.value(QStringLiteral("ActiveConnections")))) {
        const auto connection = getAllProps(bus, active.path(), kNmActiveIface);
        if (connection.value(QStringLiteral("Uuid")).toString() != wantedUuid ||
            connection.value(QStringLiteral("Type")).toString() != QLatin1String("802-3-ethernet")) continue;
        for (const auto& device : qdbus_cast<QList<QDBusObjectPath>>(connection.value(QStringLiteral("Devices")))) {
            const auto dev = getAllProps(bus, device.path(), kNmDevIface);
            if (dev.value(QStringLiteral("DeviceType")).toUInt() != kNmDeviceEthernet ||
                dev.value(QStringLiteral("State")).toUInt() != kNmDeviceStateActivated) continue;
            const auto wired = getAllProps(bus, device.path(), kNmWiredIface);
            return WiredNetworkInfo{
                .iface = dev.value(QStringLiteral("Interface")).toString().toStdString(),
                .driver = dev.value(QStringLiteral("Driver")).toString().toStdString(),
                .hwAddress = wired.value(QStringLiteral("HwAddress")).toString().toStdString(),
                .speed = wired.value(QStringLiteral("Speed")).toUInt(),
                .ipv4 = readWiredIpInfo(bus, connection.value(QStringLiteral("Ip4Config")), false),
                .ipv6 = readWiredIpInfo(bus, connection.value(QStringLiteral("Ip6Config")), true),
            };
        }
    }
    return std::nullopt;
}

bool NetworkManagerDbusBackend::activateWiredProfile(
    const std::string& uuid, const std::string& deviceName, std::string* errOut) {
    auto bus = QDBusConnection::systemBus();
    const QString devPath = deviceName.empty() ? QStringLiteral("/") : findDevicePathByIface(bus, kNmDeviceEthernet, deviceName);
    if (!deviceName.empty() && devPath == QLatin1String("/")) {
        if (errOut) *errOut = "ethernet device not found";
        return false;
    }
    QDBusInterface settings(kNmDest, kNmSettingsPath, kNmSettingsIface, bus);
    const QDBusReply<QDBusObjectPath> profile = settings.call(QStringLiteral("GetConnectionByUuid"), QString::fromStdString(uuid));
    if (!profile.isValid()) {
        if (errOut) *errOut = profile.error().message().toStdString();
        return false;
    }
    QDBusInterface profileIface(kNmDest, profile.value().path(), kNmConnIface, bus);
    const QDBusReply<NmSettingsDict> properties = profileIface.call(QStringLiteral("GetSettings"));
    if (!properties.isValid() || properties.value().value("connection").value("type").toString() != QLatin1String("802-3-ethernet")) {
        if (errOut) *errOut = "ethernet profile not found";
        return false;
    }
    QDBusInterface network(kNmDest, kNmPath, kNmIface, bus);
    const QDBusReply<QDBusObjectPath> reply = network.call(QStringLiteral("ActivateConnection"),
        QVariant::fromValue(profile.value()),
        QVariant::fromValue(QDBusObjectPath(devPath)),
        QVariant::fromValue(QDBusObjectPath(QStringLiteral("/"))));
    if (!reply.isValid()) {
        if (errOut) *errOut = reply.error().message().toStdString();
        return false;
    }
    return true;
}

bool NetworkManagerDbusBackend::connectEthernet(const std::string& deviceName, std::string* errOut) {
    auto bus = QDBusConnection::systemBus();
    const QString devPath = findDevicePathByIface(bus, kNmDeviceEthernet, deviceName);
    if (devPath == QLatin1String("/")) {
        if (errOut) *errOut = "ethernet device not found";
        return false;
    }
    QDBusInterface nm(kNmDest, kNmPath, kNmIface, bus);
    QDBusReply<QDBusObjectPath> r = nm.call(
        QStringLiteral("ActivateConnection"),
        QVariant::fromValue(QDBusObjectPath(QStringLiteral("/"))),
        QVariant::fromValue(QDBusObjectPath(devPath)),
        QVariant::fromValue(QDBusObjectPath(QStringLiteral("/"))));
    if (!r.isValid()) {
        if (errOut) *errOut = r.error().message().toStdString();
        return false;
    }
    return true;
}

bool NetworkManagerDbusBackend::connectVpn(const std::string& uuidOrName, std::string* errOut) {
    qDBusRegisterMetaType<NmSettingsDict>();
    auto bus = QDBusConnection::systemBus();
    QDBusInterface settings(kNmDest, kNmSettingsPath, kNmSettingsIface, bus);
    QDBusReply<QList<QDBusObjectPath>> conns = settings.call(QStringLiteral("ListConnections"));
    for (const auto& cp : conns.value()) {
        QDBusInterface cIface(kNmDest, cp.path(), kNmConnIface, bus);
        QDBusReply<NmSettingsDict> cDict = cIface.call(QStringLiteral("GetSettings"));
        if (!cDict.isValid()) continue;
        const QVariantMap base = cDict.value().value(QStringLiteral("connection"));
        if (base.value(QStringLiteral("uuid")).toString().toStdString() == uuidOrName ||
            base.value(QStringLiteral("id")).toString().toStdString() == uuidOrName) {
            QDBusInterface nm(kNmDest, kNmPath, kNmIface, bus);
            QDBusReply<QDBusObjectPath> r = nm.call(
                QStringLiteral("ActivateConnection"),
                QVariant::fromValue(cp),
                QVariant::fromValue(QDBusObjectPath(QStringLiteral("/"))),
                QVariant::fromValue(QDBusObjectPath(QStringLiteral("/"))));
            if (!r.isValid()) {
                if (errOut) *errOut = r.error().message().toStdString();
                return false;
            }
            return true;
        }
    }
    if (errOut) *errOut = "vpn profile not found: " + uuidOrName;
    return false;
}

bool NetworkManagerDbusBackend::disconnectVpn(const std::string& uuidOrName, std::string* errOut) {
    auto bus = QDBusConnection::systemBus();
    const QVariantMap nmProps = getAllProps(bus, QString::fromLatin1(kNmPath), kNmIface);
    QDBusInterface nm(kNmDest, kNmPath, kNmIface, bus);
    for (const auto& ap : nmProps.value("ActiveConnections").value<QList<QDBusObjectPath>>()) {
        const QVariantMap actProps = getAllProps(bus, ap.path(), kNmActiveIface);
        if (actProps.value("Uuid").toString().toStdString() == uuidOrName ||
            actProps.value("Id").toString().toStdString() == uuidOrName) {
            QDBusReply<void> r = nm.call(QStringLiteral("DeactivateConnection"), QVariant::fromValue(ap));
            if (!r.isValid()) {
                if (errOut) *errOut = r.error().message().toStdString();
                return false;
            }
            return true;
        }
    }
    if (errOut) *errOut = "active vpn not found: " + uuidOrName;
    return false;
}

bool NetworkManagerDbusBackend::deleteVpn(const std::string& uuidOrName, std::string* errOut) {
    qDBusRegisterMetaType<NmSettingsDict>();
    auto bus = QDBusConnection::systemBus();
    QDBusInterface settings(kNmDest, kNmSettingsPath, kNmSettingsIface, bus);
    QDBusReply<QList<QDBusObjectPath>> conns = settings.call(QStringLiteral("ListConnections"));
    for (const auto& cp : conns.value()) {
        QDBusInterface cIface(kNmDest, cp.path(), kNmConnIface, bus);
        QDBusReply<NmSettingsDict> cDict = cIface.call(QStringLiteral("GetSettings"));
        if (!cDict.isValid()) continue;
        const QVariantMap base = cDict.value().value(QStringLiteral("connection"));
        if (base.value(QStringLiteral("uuid")).toString().toStdString() == uuidOrName ||
            base.value(QStringLiteral("id")).toString().toStdString() == uuidOrName) {
            QDBusReply<void> r = cIface.call(QStringLiteral("Delete"));
            if (!r.isValid()) {
                if (errOut) *errOut = r.error().message().toStdString();
                return false;
            }
            return true;
        }
    }
    if (errOut) *errOut = "vpn profile not found: " + uuidOrName;
    return false;
}

bool NetworkManagerDbusBackend::startHotspot(
    const std::string& ssid, const std::string& password, const std::string& device, std::string* errOut) {
    qDBusRegisterMetaType<NmSettingsDict>();
    auto bus = QDBusConnection::systemBus();
    const QString devPath = findDevicePathByIface(bus, kNmDeviceWifi, device);
    if (devPath == QLatin1String("/")) {
        if (errOut) *errOut = "no wifi device available for hotspot";
        return false;
    }
    NmSettingsDict conn;
    QVariantMap base;
    base.insert(QStringLiteral("id"), QStringLiteral("Hotspot"));
    base.insert(QStringLiteral("type"), QStringLiteral("802-11-wireless"));
    base.insert(QStringLiteral("uuid"), QUuid::createUuid().toString(QUuid::WithoutBraces));
    conn.insert(QStringLiteral("connection"), base);

    QVariantMap wireless;
    wireless.insert(QStringLiteral("ssid"), QByteArray::fromStdString(ssid.empty() ? "DMS-Hotspot" : ssid));
    wireless.insert(QStringLiteral("mode"), QStringLiteral("ap"));
    conn.insert(QStringLiteral("802-11-wireless"), wireless);

    if (!password.empty()) {
        QVariantMap sec;
        sec.insert(QStringLiteral("key-mgmt"), QStringLiteral("wpa-psk"));
        sec.insert(QStringLiteral("psk"), QString::fromStdString(password));
        conn.insert(QStringLiteral("802-11-wireless-security"), sec);
    }

    QVariantMap ipv4;
    ipv4.insert(QStringLiteral("method"), QStringLiteral("shared"));
    conn.insert(QStringLiteral("ipv4"), ipv4);

    QDBusInterface nm(kNmDest, kNmPath, kNmIface, bus);
    QDBusMessage reply = nm.call(
        QStringLiteral("AddAndActivateConnection"),
        QVariant::fromValue(conn),
        QVariant::fromValue(QDBusObjectPath(devPath)),
        QVariant::fromValue(QDBusObjectPath(QStringLiteral("/"))));
    if (reply.type() == QDBusMessage::ErrorMessage) {
        if (errOut) *errOut = reply.errorMessage().toStdString();
        return false;
    }
    return true;
}

bool NetworkManagerDbusBackend::stopHotspot(std::string* errOut) {
    auto bus = QDBusConnection::systemBus();
    const QVariantMap nmProps = getAllProps(bus, QString::fromLatin1(kNmPath), kNmIface);
    QDBusInterface nm(kNmDest, kNmPath, kNmIface, bus);
    for (const auto& ap : nmProps.value("ActiveConnections").value<QList<QDBusObjectPath>>()) {
        const QVariantMap actProps = getAllProps(bus, ap.path(), kNmActiveIface);
        if (actProps.value("Id").toString() == QLatin1String("Hotspot")) {
            QDBusReply<void> r = nm.call(QStringLiteral("DeactivateConnection"), QVariant::fromValue(ap));
            if (!r.isValid()) {
                if (errOut) *errOut = r.error().message().toStdString();
                return false;
            }
            return true;
        }
    }
    return true;
}

void NetworkManagerDbusBackend::onNmPropertiesChanged(const QString& iface, const QVariantMap&, const QStringList&) {
    if (iface.startsWith(QLatin1String("org.freedesktop.NetworkManager"))) {
        scheduleDirty();
    }
}

void NetworkManagerDbusBackend::onNmStateChanged(uint32_t) {
    scheduleDirty();
}

NetworkManager::NetworkManager(std::unique_ptr<INetworkBackend> backend, QObject* parent)
    : QObject(parent), backend_(std::move(backend)) {
    if (backend_ == nullptr || !backend_->isAvailable()) {
        return;
    }
    available_ = true;
    state_ = backend_->fetchState();
    normalizeState(state_, preference_);
    connect(backend_.get(), &INetworkBackend::stateDirty, this, &NetworkManager::refreshState);
}

void NetworkManager::normalizeState(NetworkState& st, const std::string& preference) {
    st.preference = preference;

    auto preferLink = [&st](const WiFiNetwork& candidate, const WiFiNetwork& current) {
        if (candidate.connected != current.connected) return candidate.connected;
        if (candidate.connected) {
            const auto primary = [&st](const WiFiNetwork& network) {
                return network.device == st.wifiDevice && network.bssid == st.wifiBSSID;
            };
            return primary(candidate) && !primary(current);
        }
        return candidate.signal > current.signal;
    };
    const auto sortLinks = [](const WiFiNetwork& a, const WiFiNetwork& b) {
        if (a.connected != b.connected) return a.connected;
        if (a.signal != b.signal) return a.signal > b.signal;
        return a.ssid < b.ssid;
    };
    std::unordered_map<std::string, WiFiNetwork> dedup;
    for (auto& wd : st.wifiDevices) {
        std::unordered_map<std::string, size_t> positions;
        std::vector<WiFiNetwork> links;
        links.reserve(wd.networks.size());
        for (auto& net : wd.networks) {
            const auto [position, inserted] = positions.try_emplace(net.ssid, links.size());
            if (inserted) {
                links.push_back(std::move(net));
            } else if (preferLink(net, links[position->second])) {
                links[position->second] = std::move(net);
            }
        }
        std::ranges::sort(links, sortLinks);
        wd.networks = std::move(links);
        for (const auto& net : wd.networks) {
            const auto [position, inserted] = dedup.try_emplace(net.ssid, net);
            if (!inserted && preferLink(net, position->second)) position->second = net;
        }
    }
    st.wifiNetworks.clear();
    st.wifiNetworks.reserve(dedup.size());
    for (const auto& [_, n] : dedup) {
        st.wifiNetworks.push_back(n);
    }
    std::ranges::sort(st.wifiNetworks, sortLinks);

    for (auto& saved : st.savedWifiNetworks) {
        if (auto it = dedup.find(saved.ssid); it != dedup.end()) {
            const bool ac = saved.autoconnect;
            saved = it->second;
            saved.saved = true;
            saved.autoconnect = ac;
            saved.outOfRange = false;
        } else {
            saved.saved = true;
            saved.outOfRange = true;
        }
    }
    std::sort(st.savedWifiNetworks.begin(), st.savedWifiNetworks.end(), [](const WiFiNetwork& a, const WiFiNetwork& b) {
        if (a.connected != b.connected) {
            return a.connected > b.connected;
        }
        if (a.outOfRange != b.outOfRange) {
            return a.outOfRange < b.outOfRange;
        }
        return a.ssid < b.ssid;
    });

    if (!st.vpnActive.empty()) {
        st.networkStatus = "vpn";
    } else if (preference == "wifi" && st.wifiConnected) {
        st.networkStatus = "wifi";
    } else if (preference == "ethernet" && st.ethernetConnected) {
        st.networkStatus = "ethernet";
    } else if (st.ethernetConnected) {
        st.networkStatus = "ethernet";
    } else if (st.wifiConnected) {
        st.networkStatus = "wifi";
    } else {
        st.networkStatus = "disconnected";
    }
}

void NetworkManager::refreshState() {
    if (backend_ == nullptr) {
        return;
    }
    NetworkState next = backend_->fetchState();
    std::string pref;
    {
        std::unique_lock lock(stateMu_);
        pref = preference_;
        normalizeState(next, pref);
        state_ = next;
    }
    if (ipcServer_ != nullptr) {
        ipcServer_->publishEvent("network", [&next](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            serializeState(doc, obj, next);
            return obj;
        });
    }
}

NetworkState NetworkManager::getState() const {
    std::shared_lock lock(stateMu_);
    return state_;
}

bool NetworkManager::setPreference(const std::string& pref, std::string* errOut) {
    if (pref != "auto" && pref != "wifi" && pref != "ethernet" && pref != "cellular") {
        if (errOut != nullptr) {
            *errOut = "invalid preference: " + pref;
        }
        return false;
    }
    {
        std::unique_lock lock(stateMu_);
        preference_ = pref;
        normalizeState(state_, preference_);
    }
    if (ipcServer_ != nullptr) {
        const NetworkState snapshot = getState();
        ipcServer_->publishEvent("network", [&snapshot](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            serializeState(doc, obj, snapshot);
            return obj;
        });
    }
    return true;
}


bool NetworkManager::setWifiEnabled(bool enabled, std::string* errOut) {
    if (backend_ == nullptr) {
        if (errOut != nullptr) {
            *errOut = "network backend unavailable";
        }
        return false;
    }
    if (!backend_->setWifiEnabled(enabled, errOut)) {
        return false;
    }
    refreshState();
    return true;
}


bool NetworkManager::toggleWifi(std::string* errOut) {
    return setWifiEnabled(!getState().wifiEnabled, errOut);
}

bool NetworkManager::scanWifi(const std::string& deviceName, std::string* errOut) {
    if (backend_ == nullptr) {
        if (errOut != nullptr) {
            *errOut = "network backend unavailable";
        }
        return false;
    }
    if (!backend_->requestWifiScan(deviceName, errOut)) {
        return false;
    }
    refreshState();
    return true;
}


std::string NetworkManager::buildWifiQrContent(
    const std::string& ssid, const std::string& password, const std::string& security, bool hidden) {
    auto escapeField = [](std::string_view s) {
        std::string out;
        out.reserve(s.size());
        for (char c : s) {
            if (c == '\\' || c == ';' || c == ',' || c == ':') {
                out.push_back('\\');
            }
            out.push_back(c);
        }
        return out;
    };
    const std::string sec = password.empty() ? "nopass" : (security.empty() ? "WPA" : security);
    std::string out = "WIFI:T:" + sec + ";S:" + escapeField(ssid) + ";";
    if (!password.empty()) {
        out += "P:" + escapeField(password) + ";";
    }
    if (hidden) {
        out += "H:true;";
    }
    out += ";";
    return out;
}

void NetworkManager::serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const NetworkState& st) {
    doc.addStr(obj, "backend", st.backend);
    doc.addStr(obj, "networkStatus", st.networkStatus);
    doc.addStr(obj, "primaryConnection", st.primaryConnection);
    doc.addStr(obj, "preference", st.preference);
    doc.addStr(obj, "ethernetIP", st.ethernetIP);
    doc.addStr(obj, "ethernetDevice", st.ethernetDevice);
    doc.addBool(obj, "ethernetConnected", st.ethernetConnected);
    doc.addStr(obj, "ethernetConnectionUuid", st.ethernetConnectionUuid);

    yyjson_mut_val* ethArr = doc.newArr();
    for (const auto& ed : st.ethernetDevices) {
        yyjson_mut_val* item = doc.newObj();
        doc.addStr(item, "name", ed.name);
        doc.addStr(item, "hwAddress", ed.hwAddress);
        doc.addStr(item, "state", ed.state);
        doc.addBool(item, "connected", ed.connected);
        if (!ed.ip.empty()) {
            doc.addStr(item, "ip", ed.ip);
        }
        if (ed.speed > 0) {
            doc.addUInt(item, "speed", ed.speed);
        }
        if (!ed.driver.empty()) {
            doc.addStr(item, "driver", ed.driver);
        }
        if (!ed.connectionUuid.empty()) doc.addStr(item, "connectionUuid", ed.connectionUuid);
        auto* profiles = doc.newArr();
        for (const auto& uuid : ed.profileUuids) doc.arrAddStr(profiles, uuid);
        doc.addVal(item, "profileUuids", profiles);
        doc.arrAddVal(ethArr, item);
    }
    doc.addVal(obj, "ethernetDevices", ethArr);

    auto* wiredProfiles = doc.newArr();
    for (const auto& profile : st.wiredConnections) {
        auto* item = doc.newObj();
        doc.addStr(item, "path", profile.path);
        doc.addStr(item, "id", profile.id);
        doc.addStr(item, "uuid", profile.uuid);
        doc.addStr(item, "type", "802-3-ethernet");
        doc.addBool(item, "isActive", profile.active);
        if (!profile.device.empty()) doc.addStr(item, "device", profile.device);
        doc.arrAddVal(wiredProfiles, item);
    }
    doc.addVal(obj, "wiredConnections", wiredProfiles);

    doc.addStr(obj, "wifiIP", st.wifiIP);
    doc.addStr(obj, "wifiDevice", st.wifiDevice);
    doc.addStr(obj, "wifiDevicePath", st.wifiDevicePath);
    doc.addStr(obj, "activeAccessPointPath", st.activeAccessPointPath);
    doc.addStr(obj, "wifiConnectionUuid", st.wifiConnectionUuid);
    doc.addBool(obj, "wifiConnected", st.wifiConnected);
    doc.addBool(obj, "wifiEnabled", st.wifiEnabled);
    doc.addStr(obj, "wifiSSID", st.wifiSSID);
    doc.addStr(obj, "wifiBSSID", st.wifiBSSID);
    doc.addUInt(obj, "wifiSignal", st.wifiSignal);

    yyjson_mut_val* nets = doc.newArr();
    for (const auto& n : st.wifiNetworks) {
        yyjson_mut_val* item = doc.newObj();
        serializeWifiNet(doc, item, n);
        doc.arrAddVal(nets, item);
    }
    doc.addVal(obj, "wifiNetworks", nets);

    yyjson_mut_val* savedNets = doc.newArr();
    for (const auto& n : st.savedWifiNetworks) {
        yyjson_mut_val* item = doc.newObj();
        serializeWifiNet(doc, item, n);
        doc.arrAddVal(savedNets, item);
    }
    doc.addVal(obj, "savedWifiNetworks", savedNets);
    doc.addBool(obj, "hotspotSupported", false);

    yyjson_mut_val* devs = doc.newArr();
    for (const auto& wd : st.wifiDevices) {
        yyjson_mut_val* item = doc.newObj();
        doc.addStr(item, "name", wd.name);
        doc.addStr(item, "hwAddress", wd.hwAddress);
        doc.addStr(item, "state", wd.state);
        doc.addBool(item, "connected", wd.connected);
        if (!wd.ssid.empty()) {
            doc.addStr(item, "ssid", wd.ssid);
        }
        if (!wd.ip.empty()) {
            doc.addStr(item, "ip", wd.ip);
        }
        yyjson_mut_val* dnets = doc.newArr();
        for (const auto& n : wd.networks) {
            yyjson_mut_val* nItem = doc.newObj();
            serializeWifiNet(doc, nItem, n);
            doc.arrAddVal(dnets, nItem);
        }
        doc.addVal(item, "networks", dnets);
        doc.arrAddVal(devs, item);
    }
    doc.addVal(obj, "wifiDevices", devs);

    yyjson_mut_val* vpns = doc.newArr();
    for (const auto& vp : st.vpnProfiles) {
        yyjson_mut_val* item = doc.newObj();
        doc.addStr(item, "name", vp.name);
        doc.addStr(item, "uuid", vp.uuid);
        doc.addStr(item, "type", vp.type);
        doc.addStr(item, "serviceType", vp.serviceType);
        doc.addBool(item, "autoconnect", vp.autoconnect);
        doc.arrAddVal(vpns, item);
    }
    doc.addVal(obj, "vpnProfiles", vpns);

    yyjson_mut_val* actVpns = doc.newArr();
    for (const auto& va : st.vpnActive) {
        yyjson_mut_val* item = doc.newObj();
        doc.addStr(item, "name", va.name);
        doc.addStr(item, "uuid", va.uuid);
        doc.addStr(item, "type", va.type);
        doc.addStr(item, "state", va.state);
        doc.arrAddVal(actVpns, item);
    }
    doc.addVal(obj, "vpnActive", actVpns);

    doc.addBool(obj, "isConnecting", st.isConnecting);
    doc.addStr(obj, "connectingSSID", st.connectingSSID);
    doc.addStr(obj, "lastError", st.lastError);
}

void NetworkManager::registerIpc(ipc::IpcServer& server) {
    ipcServer_ = &server;
    if (!available_) {
        return;
    }
    server.addCapability("network");
    server.registerSubscriptionService("network", [this](ipc::JsonMutDoc& doc) {
        const NetworkState st = getState();
        yyjson_mut_val* obj = doc.newObj();
        serializeState(doc, obj, st);
        return obj;
    });

    server.router().handlePrefix("network.", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        if (req.method == "network.getState") {
            const NetworkState st = getState();
            conn.respondWith(req.id, [&st](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                serializeState(doc, obj, st);
                return obj;
            });
            return;
        }
        if (req.method == "network.ethernet.info") {
            const auto uuid = ipc::json::getStr(req.params, "uuid");
            if (!uuid || uuid->empty()) {
                conn.respondError(req.id, "uuid is required");
                return;
            }
            const auto info = backend_->wiredInfo(*uuid);
            if (!info) {
                conn.respondError(req.id, "no active ethernet device found for connection");
                return;
            }
            conn.respondWith(req.id, [&info, uuid](ipc::JsonMutDoc& doc) {
                auto* obj = doc.newObj();
                doc.addStr(obj, "uuid", *uuid);
                doc.addStr(obj, "iface", info->iface);
                doc.addStr(obj, "driver", info->driver);
                doc.addStr(obj, "hwAddr", info->hwAddress);
                doc.addStr(obj, "speed", std::to_string(info->speed));
                serializeWiredIpInfo(doc, obj, "IPv4s", info->ipv4);
                serializeWiredIpInfo(doc, obj, "IPv6s", info->ipv6);
                return obj;
            });
            return;
        }
        if (req.method == "network.wifi.networks") {
            const NetworkState st = getState();
            conn.respondWith(req.id, [&st](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* arr = doc.newArr();
                for (const auto& n : st.wifiNetworks) {
                    yyjson_mut_val* item = doc.newObj();
                    serializeWifiNet(doc, item, n);
                    doc.arrAddVal(arr, item);
                }
                return arr;
            });
            return;
        }
        if (req.method == "network.vpn.profiles") {
            const NetworkState st = getState();
            conn.respondWith(req.id, [&st](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* arr = doc.newArr();
                for (const auto& vp : st.vpnProfiles) {
                    yyjson_mut_val* item = doc.newObj();
                    doc.addStr(item, "name", vp.name);
                    doc.addStr(item, "uuid", vp.uuid);
                    doc.addStr(item, "type", vp.type);
                    doc.addStr(item, "serviceType", vp.serviceType);
                    doc.addBool(item, "autoconnect", vp.autoconnect);
                    doc.arrAddVal(arr, item);
                }
                return arr;
            });
            return;
        }
        if (req.method == "network.vpn.active") {
            const NetworkState st = getState();
            conn.respondWith(req.id, [&st](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* arr = doc.newArr();
                for (const auto& va : st.vpnActive) {
                    yyjson_mut_val* item = doc.newObj();
                    doc.addStr(item, "name", va.name);
                    doc.addStr(item, "uuid", va.uuid);
                    doc.addStr(item, "type", va.type);
                    doc.addStr(item, "state", va.state);
                    doc.arrAddVal(arr, item);
                }
                return arr;
            });
            return;
        }

        if (req.method == "network.qrcode-content") {
            const NetworkState st = getState();
            const std::string ssid = std::string(ipc::json::getStr(req.params, "ssid").value_or(st.wifiSSID));
            const std::string psk = std::string(ipc::json::getStr(req.params, "password").value_or(""));
            const bool hidden = ipc::json::getBool(req.params, "hidden").value_or(false);
            const std::string content = buildWifiQrContent(ssid, psk, "WPA", hidden);
            conn.respondWith(req.id, [&content, &ssid](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                doc.addStr(obj, "content", content);
                doc.addStr(obj, "ssid", ssid);
                return obj;
            });
            return;
        }
        if (req.method == "network.vpn.plugins") {
            conn.respondWith(req.id, [](ipc::JsonMutDoc& doc) {
                return doc.newArr();
            });
            return;
        }

        std::string err;
        bool ok = false;
        if (req.method == "network.wifi.enable") {
            ok = setWifiEnabled(true, &err);
        } else if (req.method == "network.wifi.disable") {
            ok = setWifiEnabled(false, &err);
        } else if (req.method == "network.wifi.toggle") {
            ok = toggleWifi(&err);
        } else if (req.method == "network.wifi.scan") {
            const auto dev = ipc::json::getStr(req.params, "device");
            ok = scanWifi(dev ? std::string(*dev) : std::string{}, &err);
        } else if (req.method == "network.wifi.connect") {
            WifiConnectParams wp;
            wp.ssid = std::string(ipc::json::getStr(req.params, "ssid").value_or(""));
            wp.password = std::string(ipc::json::getStr(req.params, "password").value_or(""));
            wp.device = std::string(ipc::json::getStr(req.params, "device").value_or(""));
            wp.hidden = ipc::json::getBool(req.params, "hidden").value_or(false);
            ok = backend_->connectWifi(wp, &err);
            if (ok) refreshState();
        } else if (req.method == "network.wifi.forget") {
            const std::string ssid(ipc::json::getStr(req.params, "ssid").value_or(""));
            ok = backend_->forgetWifi(ssid, &err);
            if (ok) refreshState();
        } else if (req.method == "network.wifi.setAutoconnect") {
            const std::string ssid(ipc::json::getStr(req.params, "ssid").value_or(""));
            const bool autoC = ipc::json::getBool(req.params, "autoconnect").value_or(true);
            ok = backend_->setWifiAutoconnect(ssid, autoC, &err);
            if (ok) refreshState();
        } else if (req.method == "network.wifi.disconnect") {
            const auto dev = ipc::json::getStr(req.params, "device");
            const std::string target = dev ? std::string(*dev) : getState().wifiDevice;
            ok = backend_->disconnectDevice(target, &err);
            if (ok) refreshState();
        } else if (req.method == "network.ethernet.connect") {
            const std::string dev(ipc::json::getStr(req.params, "device").value_or(getState().ethernetDevice));
            ok = backend_->connectEthernet(dev, &err);
            if (ok) refreshState();
        } else if (req.method == "network.ethernet.connect.config") {
            const auto uuid = ipc::json::getStr(req.params, "uuid");
            if (!uuid || uuid->empty()) {
                conn.respondError(req.id, "uuid is required");
                return;
            }
            const auto dev = ipc::json::getStr(req.params, "device").value_or("");
            ok = backend_->activateWiredProfile(std::string(*uuid), std::string(dev), &err);
            if (ok) refreshState();
        } else if (req.method == "network.ethernet.disconnect") {
            const auto dev = ipc::json::getStr(req.params, "device");
            const std::string target = dev ? std::string(*dev) : getState().ethernetDevice;
            ok = backend_->disconnectDevice(target, &err);
            if (ok) refreshState();
        } else if (req.method == "network.vpn.connect") {
            const std::string uuid(ipc::json::getStr(req.params, "uuidOrName").value_or(
                ipc::json::getStr(req.params, "uuid").value_or(
                    ipc::json::getStr(req.params, "name").value_or(""))));
            if (uuid.empty()) {
                conn.respondError(req.id, "uuidOrName is required");
                return;
            }
            ok = backend_->connectVpn(uuid, &err);
            if (ok) refreshState();
        } else if (req.method == "network.vpn.disconnect") {
            const std::string uuid(ipc::json::getStr(req.params, "uuidOrName").value_or(
                ipc::json::getStr(req.params, "uuid").value_or(
                    ipc::json::getStr(req.params, "name").value_or(""))));
            if (uuid.empty()) {
                conn.respondError(req.id, "uuidOrName is required");
                return;
            }
            ok = backend_->disconnectVpn(uuid, &err);
            if (ok) refreshState();
        } else if (req.method == "network.vpn.delete") {
            const std::string uuid(ipc::json::getStr(req.params, "uuidOrName").value_or(
                ipc::json::getStr(req.params, "uuid").value_or(
                    ipc::json::getStr(req.params, "name").value_or(""))));
            if (uuid.empty()) {
                conn.respondError(req.id, "uuidOrName is required");
                return;
            }
            ok = backend_->deleteVpn(uuid, &err);
            if (ok) refreshState();
        } else if (req.method == "network.vpn.disconnectAll") {
            ok = backend_->deactivateAllVpns(&err);
            if (ok) refreshState();
        } else if (req.method == "network.hotspot.start") {
            const std::string ssid(ipc::json::getStr(req.params, "ssid").value_or("DMS-Hotspot"));
            const std::string pw(ipc::json::getStr(req.params, "password").value_or(""));
            const std::string dev(ipc::json::getStr(req.params, "device").value_or(getState().wifiDevice));
            ok = backend_->startHotspot(ssid, pw, dev, &err);
            if (ok) refreshState();
        } else if (req.method == "network.hotspot.stop") {
            ok = backend_->stopHotspot(&err);
            if (ok) refreshState();
        } else if (req.method == "network.credentials.submit" || req.method == "network.credentials.cancel") {
            ok = true;
        } else if (req.method == "network.preference.set") {
            const auto pref = ipc::json::getStr(req.params, "preference");
            if (!pref.has_value()) {
                conn.respondError(req.id, "preference is required");
                return;
            }
            ok = setPreference(std::string(*pref), &err);
        } else if (handleExtendedNetworkRequest(conn, req, *this)) {
            return;
        } else {
            conn.respondError(req.id, "unknown method: " + std::string(req.method));
            return;
        }

        if (!ok) {
            conn.respondError(req.id, err);
            return;
        }
        conn.respondSuccess(req.id);
    });
}

}  // namespace dms::network
