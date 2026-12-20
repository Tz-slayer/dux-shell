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
    const auto activePaths = nmProps.value("ActiveConnections").value<QList<QDBusObjectPath>>();
    for (const auto& ap : activePaths) {
        const QVariantMap actProps = getAllProps(bus, ap.path(), kNmActiveIface);
        const std::string actType = actProps.value("Type").toString().toStdString();
        if (ap.path() == primaryPath && !actType.empty()) {
            st.primaryConnection = actProps.value("Id").toString().toStdString();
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

    auto readAp = [&](const QString& apPathStr, const QString& activeApPath, const std::string& devName, bool devConnected) -> std::optional<WiFiNetwork> {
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
        net.rate = apProps.value("MaxBitrate").toUInt();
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
            if (ed.connected) {
                st.ethernetConnected = true;
                st.ethernetDevice = ed.name;
                st.ethernetIP = ed.ip;
            }
            st.ethernetDevices.push_back(std::move(ed));
        } else if (devType == kNmDeviceWifi) {
            const std::string ip4 = extractFirstIp4(bus, dProps.value("Ip4Config").value<QDBusObjectPath>().path());
            const QVariantMap wfProps = getAllProps(bus, dp.path(), kNmWifiIface);
            const QString activeApPath = wfProps.value("ActiveAccessPoint").value<QDBusObjectPath>().path();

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
                    auto net = readAp(apPath.path(), activeApPath, wd.name, wd.connected);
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
                if (auto net = readAp(activeApPath, activeApPath, wd.name, true)) {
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

    // Deduplicate WiFi networks across BSSIDs by strongest signal / connected status.
    std::unordered_map<std::string, WiFiNetwork> dedup;
    for (const auto& wd : st.wifiDevices) {
        for (const auto& net : wd.networks) {
            auto it = dedup.find(net.ssid);
            if (it == dedup.end() || (!it->second.connected && (net.connected || net.signal > it->second.signal))) {
                dedup[net.ssid] = net;
            }
        }
    }
    st.wifiNetworks.clear();
    st.wifiNetworks.reserve(dedup.size());
    for (const auto& [_, n] : dedup) {
        st.wifiNetworks.push_back(n);
    }
    std::sort(st.wifiNetworks.begin(), st.wifiNetworks.end(), [](const WiFiNetwork& a, const WiFiNetwork& b) {
        if (a.connected != b.connected) {
            return a.connected > b.connected;
        }
        return a.signal > b.signal;
    });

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
        doc.arrAddVal(ethArr, item);
    }
    doc.addVal(obj, "ethernetDevices", ethArr);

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
