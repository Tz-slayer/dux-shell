#pragma once

#include "ipc/ipc_server.hpp"

#include <QDBusObjectPath>
#include <QObject>
#include <QTimer>
#include <QVariantMap>

#include <cstdint>
#include <memory>
#include <optional>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <vector>

namespace dms::network {

struct WiFiNetwork {
    std::string ssid;
    std::string bssid;
    uint8_t signal = 0;
    bool secured = false;
    bool enterprise = false;
    bool connected = false;
    bool saved = false;
    bool autoconnect = false;
    bool hidden = false;
    bool outOfRange = false;
    uint32_t frequency = 0;
    std::string mode = "infrastructure";
    uint32_t rate = 0;
    uint32_t channel = 0;
    std::string device;
};

struct WiFiDevice {
    std::string name;
    std::string hwAddress;
    std::string state;
    bool connected = false;
    std::string ssid;
    std::string bssid;
    uint8_t signal = 0;
    std::string ip;
    std::vector<WiFiNetwork> networks;
};

struct EthernetDevice {
    std::string name;
    std::string hwAddress;
    std::string state;
    bool connected = false;
    std::string ip;
    uint32_t speed = 0;
    std::string driver;
    std::string connectionUuid;
    std::vector<std::string> profileUuids;
};

struct WiredIpInfo {
    std::vector<std::string> addresses;
    std::string gateway;
    std::string dns;
};

struct WiredNetworkInfo {
    std::string iface;
    std::string driver;
    std::string hwAddress;
    uint32_t speed = 0;
    WiredIpInfo ipv4;
    WiredIpInfo ipv6;
};

struct WiredConnection {
    std::string path;
    std::string id;
    std::string uuid;
    std::string device;
    bool active = false;
};

struct VPNProfile {
    std::string name;
    std::string uuid;
    std::string type;
    std::string serviceType;
    bool autoconnect = false;
};

struct VPNActive {
    std::string name;
    std::string uuid;
    std::string device;
    std::string state;
    std::string type;
    std::string serviceType;
};

struct NetworkState {
    std::string backend = "networkmanager";
    std::string networkStatus = "disconnected";
    std::string primaryConnection;
    std::string preference = "auto";
    std::string ethernetIP;
    std::string ethernetDevice;
    bool ethernetConnected = false;
    std::vector<EthernetDevice> ethernetDevices;
    std::string ethernetConnectionUuid;
    std::vector<WiredConnection> wiredConnections;
    std::string wifiIP;
    std::string wifiDevice;
    std::string wifiDevicePath;
    std::string activeAccessPointPath;
    std::string wifiConnectionUuid;
    bool wifiConnected = false;
    bool wifiEnabled = false;
    std::string wifiSSID;
    std::string wifiBSSID;
    uint8_t wifiSignal = 0;
    std::vector<WiFiNetwork> wifiNetworks;
    std::vector<WiFiNetwork> savedWifiNetworks;
    std::vector<WiFiDevice> wifiDevices;
    std::vector<VPNProfile> vpnProfiles;
    std::vector<VPNActive> vpnActive;
    bool isConnecting = false;
    std::string connectingSSID;
    std::string lastError;
};

struct WifiConnectParams {
    std::string ssid;
    std::string password;
    std::string device;
    bool hidden = false;
};

class INetworkBackend : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;
    ~INetworkBackend() override = default;

    [[nodiscard]] virtual bool isAvailable() const = 0;
    [[nodiscard]] virtual NetworkState fetchState() = 0;
    virtual bool setWifiEnabled(bool enabled, std::string* errOut = nullptr) = 0;
    virtual bool requestWifiScan(const std::string& deviceName, std::string* errOut = nullptr) = 0;
    virtual bool disconnectDevice(const std::string& deviceName, std::string* errOut = nullptr) = 0;
    virtual bool deactivateAllVpns(std::string* errOut = nullptr) = 0;

    virtual bool connectWifi(const WifiConnectParams& p, std::string* errOut = nullptr) {
        (void)p;
        if (errOut != nullptr) {
            *errOut = "wifi connect unsupported by backend";
        }
        return false;
    }
    virtual bool forgetWifi(const std::string& ssid, std::string* errOut = nullptr) {
        (void)ssid;
        if (errOut != nullptr) {
            *errOut = "wifi forget unsupported by backend";
        }
        return false;
    }
    virtual bool setWifiAutoconnect(const std::string& ssid, bool autoconnect, std::string* errOut = nullptr) {
        (void)ssid;
        (void)autoconnect;
        if (errOut != nullptr) {
            *errOut = "wifi autoconnect unsupported by backend";
        }
        return false;
    }
    [[nodiscard]] virtual std::optional<WiredNetworkInfo> wiredInfo(std::string_view) { return std::nullopt; }
    virtual bool connectEthernet(const std::string& deviceName, std::string* errOut = nullptr) {
        (void)deviceName;
        if (errOut != nullptr) {
            *errOut = "ethernet connect unsupported by backend";
        }
        return false;
    }
    virtual bool activateWiredProfile(const std::string&, const std::string&, std::string* errOut) {
        if (errOut) *errOut = "ethernet profiles unsupported by backend";
        return false;
    }
    virtual bool connectVpn(const std::string& uuidOrName, std::string* errOut = nullptr) {
        (void)uuidOrName;
        if (errOut != nullptr) {
            *errOut = "vpn connect unsupported by backend";
        }
        return false;
    }
    virtual bool disconnectVpn(const std::string& uuidOrName, std::string* errOut = nullptr) {
        (void)uuidOrName;
        if (errOut != nullptr) {
            *errOut = "vpn disconnect unsupported by backend";
        }
        return false;
    }
    virtual bool deleteVpn(const std::string& uuidOrName, std::string* errOut = nullptr) {
        (void)uuidOrName;
        if (errOut != nullptr) {
            *errOut = "vpn delete unsupported by backend";
        }
        return false;
    }
    virtual bool startHotspot(const std::string& ssid, const std::string& password, const std::string& device, std::string* errOut = nullptr) {
        (void)ssid;
        (void)password;
        (void)device;
        if (errOut != nullptr) {
            *errOut = "hotspot unsupported by backend";
        }
        return false;
    }
    virtual bool stopHotspot(std::string* errOut = nullptr) {
        if (errOut != nullptr) {
            *errOut = "hotspot unsupported by backend";
        }
        return false;
    }

signals:
    void stateDirty();
};

/// Real Qt6DBus client talking to org.freedesktop.NetworkManager on the system bus.
class NetworkManagerDbusBackend final : public INetworkBackend {
    Q_OBJECT

public:
    explicit NetworkManagerDbusBackend(QObject* parent = nullptr);

    [[nodiscard]] bool isAvailable() const override { return available_; }
    [[nodiscard]] NetworkState fetchState() override;
    bool setWifiEnabled(bool enabled, std::string* errOut = nullptr) override;
    bool requestWifiScan(const std::string& deviceName, std::string* errOut = nullptr) override;
    bool disconnectDevice(const std::string& deviceName, std::string* errOut = nullptr) override;
    bool deactivateAllVpns(std::string* errOut = nullptr) override;
    bool connectWifi(const WifiConnectParams& p, std::string* errOut = nullptr) override;
    bool forgetWifi(const std::string& ssid, std::string* errOut = nullptr) override;
    bool setWifiAutoconnect(const std::string& ssid, bool autoconnect, std::string* errOut = nullptr) override;
    [[nodiscard]] std::optional<WiredNetworkInfo> wiredInfo(std::string_view uuid) override;
    bool connectEthernet(const std::string& deviceName, std::string* errOut = nullptr) override;
    bool activateWiredProfile(const std::string& uuid, const std::string& deviceName, std::string* errOut) override;
    bool connectVpn(const std::string& uuidOrName, std::string* errOut = nullptr) override;
    bool disconnectVpn(const std::string& uuidOrName, std::string* errOut = nullptr) override;
    bool deleteVpn(const std::string& uuidOrName, std::string* errOut = nullptr) override;
    bool startHotspot(const std::string& ssid, const std::string& password, const std::string& device, std::string* errOut = nullptr) override;
    bool stopHotspot(std::string* errOut = nullptr) override;

private slots:
    void onNmPropertiesChanged(const QString& iface, const QVariantMap&, const QStringList&);
    void onNmStateChanged(uint32_t);

private:
    void scheduleDirty();
    bool available_ = false;
    QTimer dirtyTimer_;
};

/// Manages NetworkManager state, status summarization, preference, and network.* IPC.
class NetworkManager : public QObject {
    Q_OBJECT

public:
    explicit NetworkManager(std::unique_ptr<INetworkBackend> backend = nullptr, QObject* parent = nullptr);

    [[nodiscard]] bool isAvailable() const noexcept { return available_; }
    [[nodiscard]] NetworkState getState() const;

    bool setPreference(const std::string& pref, std::string* errOut = nullptr);
    bool setWifiEnabled(bool enabled, std::string* errOut = nullptr);
    bool toggleWifi(std::string* errOut = nullptr);
    bool scanWifi(const std::string& deviceName = {}, std::string* errOut = nullptr);

    [[nodiscard]] static std::string buildWifiQrContent(
        const std::string& ssid, const std::string& password, const std::string& security = "WPA", bool hidden = false);

    void registerIpc(ipc::IpcServer& server);
    static void normalizeState(NetworkState& st, const std::string& preference);
    static void serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const NetworkState& st);

private:
    void refreshState();

    std::unique_ptr<INetworkBackend> backend_;
    bool available_ = false;
    mutable std::shared_mutex stateMu_;
    std::string preference_ = "auto";
    NetworkState state_;
    ipc::IpcServer* ipcServer_ = nullptr;
};

}  // namespace dms::network
