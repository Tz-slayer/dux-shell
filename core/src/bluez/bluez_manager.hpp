#pragma once

#include "bluez/sony_mdr.hpp"
#include "ipc/ipc_server.hpp"

#include <QDBusObjectPath>
#include <QObject>
#include <QVariantMap>

#include <cstdint>
#include <memory>
#include <optional>
#include <shared_mutex>
#include <string>
#include <vector>

namespace dms::bluez {

struct AdapterInfo {
    std::string path;
    std::string name;
    std::string address;
    bool powered = false;
    bool discovering = false;
};

struct Device {
    std::string path;
    std::string address;
    std::string name;
    std::string alias;
    bool paired = false;
    bool trusted = false;
    bool blocked = false;
    bool connected = false;
    uint32_t deviceClass = 0;
    std::string icon;
    int16_t rssi = 0;
    bool legacyPairing = false;
    std::vector<std::string> uuids;
    std::optional<int> batteryPercentage;
    std::optional<sony::SonyBatteryState> accessory;
};

struct BluetoothState {
    bool powered = false;
    bool discovering = false;
    std::vector<AdapterInfo> adapters;
    std::vector<Device> devices;
    std::vector<Device> pairedDevices;
    std::vector<Device> connectedDevices;
};

class IBluezBackend : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;
    ~IBluezBackend() override = default;

    [[nodiscard]] virtual bool isAvailable() const = 0;
    [[nodiscard]] virtual BluetoothState fetchState() = 0;

    virtual bool setAdapterPowered(const std::string& adapterPath, bool powered, std::string* errOut = nullptr) = 0;
    virtual bool startDiscovery(const std::string& adapterPath, std::string* errOut = nullptr) = 0;
    virtual bool stopDiscovery(const std::string& adapterPath, std::string* errOut = nullptr) = 0;
    virtual bool pairDevice(const std::string& devicePath, std::string* errOut = nullptr) = 0;
    virtual bool connectDevice(const std::string& devicePath, std::string* errOut = nullptr) = 0;
    virtual bool disconnectDevice(const std::string& devicePath, std::string* errOut = nullptr) = 0;
    virtual bool setDeviceTrusted(const std::string& devicePath, bool trusted, std::string* errOut = nullptr) = 0;
    virtual bool removeDevice(
        const std::string& adapterPath, const std::string& devicePath, std::string* errOut = nullptr) = 0;

signals:
    void topologyChanged();
};

/// Real Qt6DBus client for org.bluez ObjectManager, Adapter1, and Device1.
class BluezDbusBackend final : public IBluezBackend {
    Q_OBJECT

public:
    explicit BluezDbusBackend(QObject* parent = nullptr);

    [[nodiscard]] bool isAvailable() const override { return available_; }
    [[nodiscard]] BluetoothState fetchState() override;

    bool setAdapterPowered(const std::string& adapterPath, bool powered, std::string* errOut = nullptr) override;
    bool startDiscovery(const std::string& adapterPath, std::string* errOut = nullptr) override;
    bool stopDiscovery(const std::string& adapterPath, std::string* errOut = nullptr) override;
    bool pairDevice(const std::string& devicePath, std::string* errOut = nullptr) override;
    bool connectDevice(const std::string& devicePath, std::string* errOut = nullptr) override;
    bool disconnectDevice(const std::string& devicePath, std::string* errOut = nullptr) override;
    bool setDeviceTrusted(const std::string& devicePath, bool trusted, std::string* errOut = nullptr) override;
    bool removeDevice(
        const std::string& adapterPath, const std::string& devicePath, std::string* errOut = nullptr) override;

private slots:
    void onInterfacesAdded(const QDBusObjectPath&, const QVariantMap&);
    void onInterfacesRemoved(const QDBusObjectPath&, const QStringList&);
    void onPropertiesChanged(const QString& iface, const QVariantMap&, const QStringList&);

private:
    bool callVoid(const std::string& path, const char* iface, const char* method, std::string* errOut);
    bool setProperty(const std::string& path, const char* iface, const char* prop, const QVariant& val, std::string* errOut);

    bool available_ = false;
};

/// Manages Bluetooth adapters/devices, derived paired/connected lists, and bluetooth.* IPC.
class BluezManager : public QObject {
    Q_OBJECT

public:
    explicit BluezManager(
        std::unique_ptr<IBluezBackend> backend = nullptr,
        std::unique_ptr<sony::IAccessoryBatterySource> accessorySource = nullptr,
        QObject* parent = nullptr);

    [[nodiscard]] bool isAvailable() const noexcept { return available_; }
    [[nodiscard]] BluetoothState getState() const;

    bool setPowered(bool powered, std::string* errOut = nullptr);
    bool togglePowered(std::string* errOut = nullptr);
    bool startDiscovery(std::string* errOut = nullptr);
    bool stopDiscovery(std::string* errOut = nullptr);

    void registerIpc(ipc::IpcServer& server);
    static void serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const BluetoothState& st);
    static void populateDerivedLists(BluetoothState& st);

private:
    void refreshState();
    void applyAccessoryState(BluetoothState& st);
    void onAccessoryBatteryChanged();
    [[nodiscard]] std::string primaryAdapterPath() const;
    [[nodiscard]] std::string adapterForDevice(const std::string& devicePath) const;

    std::unique_ptr<IBluezBackend> backend_;
    std::unique_ptr<sony::IAccessoryBatterySource> accessorySource_;
    bool available_ = false;
    mutable std::shared_mutex stateMu_;
    BluetoothState state_;
    ipc::IpcServer* ipcServer_ = nullptr;
};

}  // namespace dms::bluez
