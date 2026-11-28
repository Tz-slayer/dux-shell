#include "bluez/bluez_manager.hpp"
#include "ipc/ipc_server.hpp"
#include "ipc/json_codec.hpp"
#include "network/network_manager.hpp"
#include "trayrecovery/trayrecovery_manager.hpp"

#include <QLocalSocket>
#include <QTemporaryDir>
#include <QTest>
#include <gtest/gtest.h>

#include <memory>
#include <string>

namespace {

class FakeBluezBackend final : public dms::bluez::IBluezBackend {
public:
    dms::bluez::BluetoothState state = [] {
        dms::bluez::BluetoothState s;
        s.adapters.push_back(dms::bluez::AdapterInfo{
            .path = "/org/bluez/hci0",
            .name = "hci0",
            .address = "AA:BB:CC:DD:EE:FF",
            .powered = true,
            .discovering = false,
        });
        dms::bluez::Device d1;
        d1.path = "/org/bluez/hci0/dev_11_22_33_44_55_66";
        d1.address = "11:22:33:44:55:66";
        d1.alias = "Headphones";
        d1.paired = true;
        d1.connected = true;
        dms::bluez::Device d2;
        d2.path = "/org/bluez/hci0/dev_AA_AA_AA_AA_AA_AA";
        d2.address = "AA:AA:AA:AA:AA:AA";
        d2.alias = "Keyboard";
        d2.paired = true;
        d2.connected = false;
        s.devices = {d2, d1};
        return s;
    }();
    std::string removedAdapter;
    std::string removedDevice;

    [[nodiscard]] bool isAvailable() const override { return true; }
    dms::bluez::BluetoothState fetchState() override { return state; }

    bool setAdapterPowered(const std::string&, bool powered, std::string*) override {
        state.adapters[0].powered = powered;
        return true;
    }
    bool startDiscovery(const std::string&, std::string*) override {
        state.adapters[0].discovering = true;
        return true;
    }
    bool stopDiscovery(const std::string&, std::string*) override {
        state.adapters[0].discovering = false;
        return true;
    }
    bool pairDevice(const std::string&, std::string*) override { return true; }
    bool connectDevice(const std::string&, std::string*) override { return true; }
    bool disconnectDevice(const std::string&, std::string*) override { return true; }
    bool setDeviceTrusted(const std::string&, bool, std::string*) override { return true; }
    bool removeDevice(const std::string& adapterPath, const std::string& devicePath, std::string*) override {
        removedAdapter = adapterPath;
        removedDevice = devicePath;
        return true;
    }
};

class FakeNetworkBackend final : public dms::network::INetworkBackend {
public:
    dms::network::NetworkState state = [] {
        dms::network::NetworkState s;
        s.wifiEnabled = true;
        s.wifiConnected = true;
        s.wifiDevice = "wlan0";
        s.wifiSSID = "HomeNet";
        s.ethernetConnected = true;
        s.ethernetDevice = "eth0";
        dms::network::WiFiDevice wd;
        wd.name = "wlan0";
        wd.connected = true;
        dms::network::WiFiNetwork n1;
        n1.ssid = "HomeNet";
        n1.signal = 40;
        n1.connected = true;
        dms::network::WiFiNetwork n2;
        n2.ssid = "HomeNet";
        n2.signal = 85;
        n2.connected = false;
        dms::network::WiFiNetwork n3;
        n3.ssid = "CafeWiFi";
        n3.signal = 70;
        wd.networks = {n2, n1, n3};
        s.wifiDevices.push_back(wd);
        return s;
    }();

    [[nodiscard]] bool isAvailable() const override { return true; }
    dms::network::NetworkState fetchState() override { return state; }
    bool setWifiEnabled(bool enabled, std::string*) override {
        state.wifiEnabled = enabled;
        return true;
    }
    bool requestWifiScan(const std::string&, std::string*) override { return true; }
    bool disconnectDevice(const std::string&, std::string*) override { return true; }
    bool deactivateAllVpns(std::string*) override { return true; }
    std::string connectedSsid;
    std::string forgottenSsid;
    std::string connectedVpn;
    bool hotspotRunning = false;
    bool connectWifi(const dms::network::WifiConnectParams& p, std::string*) override {
        connectedSsid = p.ssid;
        return true;
    }
    bool forgetWifi(const std::string& ssid, std::string*) override {
        forgottenSsid = ssid;
        return true;
    }
    bool connectVpn(const std::string& id, std::string*) override {
        connectedVpn = id;
        return true;
    }
    bool startHotspot(const std::string&, const std::string&, const std::string&, std::string*) override {
        hotspotRunning = true;
        return true;
    }
    bool stopHotspot(std::string*) override {
        hotspotRunning = false;
        return true;
    }
};

TEST(BluezManagerTest, DerivesListsTogglesPowerAndRemovesDevice) {
    auto fake = std::make_unique<FakeBluezBackend>();
    FakeBluezBackend* raw = fake.get();
    dms::bluez::BluezManager mgr(std::move(fake));
    ASSERT_TRUE(mgr.isAvailable());

    auto st = mgr.getState();
    EXPECT_TRUE(st.powered);
    ASSERT_EQ(st.connectedDevices.size(), 1U);
    EXPECT_EQ(st.connectedDevices[0].alias, "Headphones");
    EXPECT_EQ(st.pairedDevices.size(), 2U);

    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const std::string sockPath = (dir.path() + "/bt.sock").toStdString();
    dms::ipc::IpcServer server;
    mgr.registerIpc(server);
    ASSERT_TRUE(server.listen(sockPath));

    QLocalSocket client;
    client.connectToServer(QString::fromStdString(sockPath));
    ASSERT_TRUE(client.waitForConnected(2000));

    client.write(R"({"id":1,"method":"bluetooth.togglePowered"})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    (void)client.readLine();
    EXPECT_FALSE(mgr.getState().powered);

    client.write(R"({"id":2,"method":"bluetooth.remove","params":{"device":"/org/bluez/hci0/dev_11_22_33_44_55_66"}})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    (void)client.readLine();
    EXPECT_EQ(raw->removedAdapter, "/org/bluez/hci0");
    EXPECT_EQ(raw->removedDevice, "/org/bluez/hci0/dev_11_22_33_44_55_66");
}

TEST(NetworkManagerTest, DeduplicatesSsidsAndResolvesPreference) {
    auto fake = std::make_unique<FakeNetworkBackend>();
    FakeNetworkBackend* rawPtr = fake.get();
    dms::network::NetworkManager mgr(std::move(fake));
    ASSERT_TRUE(mgr.isAvailable());

    auto st = mgr.getState();
    // Auto prefers ethernet when both ethernet and wifi are connected
    EXPECT_EQ(st.networkStatus, "ethernet");
    // Duplicate HomeNet APs deduplicated keeping connected one first
    ASSERT_EQ(st.wifiNetworks.size(), 2U);
    EXPECT_EQ(st.wifiNetworks[0].ssid, "HomeNet");
    EXPECT_TRUE(st.wifiNetworks[0].connected);

    std::string err;
    EXPECT_FALSE(mgr.setPreference("invalid", &err));
    ASSERT_TRUE(mgr.setPreference("wifi", &err));
    EXPECT_EQ(mgr.getState().networkStatus, "wifi");

    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const std::string sockPath = (dir.path() + "/nm.sock").toStdString();
    dms::ipc::IpcServer server;
    mgr.registerIpc(server);
    ASSERT_TRUE(server.listen(sockPath));

    QLocalSocket client;
    client.connectToServer(QString::fromStdString(sockPath));
    ASSERT_TRUE(client.waitForConnected(2000));

    client.write(R"({"id":1,"method":"network.wifi.toggle"})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    (void)client.readLine();
    EXPECT_FALSE(mgr.getState().wifiEnabled);

    client.write(R"({"id":2,"method":"network.wifi.connect","params":{"ssid":"CafeWiFi","password":"secret"}})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    (void)client.readLine();
    EXPECT_EQ(rawPtr->connectedSsid, "CafeWiFi");

    client.write(R"({"id":3,"method":"network.qrcode-content","params":{"ssid":"Cafe:1","password":"p;w","hidden":true}})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto qrDoc = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    EXPECT_EQ(
        dms::ipc::json::getStr(yyjson_obj_get(qrDoc.root(), "result"), "content"),
        R"(WIFI:T:WPA;S:Cafe\:1;P:p\;w;H:true;;)");

    client.write(R"({"id":4,"method":"network.hotspot.start","params":{"ssid":"MyHotspot"}})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    (void)client.readLine();
    EXPECT_TRUE(rawPtr->hotspotRunning);

    client.write(R"({"id":5,"method":"network.getState"})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto stDoc = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    yyjson_val* stRes = yyjson_obj_get(stDoc.root(), "result");
    EXPECT_EQ(dms::ipc::json::getBool(stRes, "wifiConnected"), true);
    EXPECT_EQ(dms::ipc::json::getStr(stRes, "wifiSSID"), "HomeNet");
    EXPECT_TRUE(yyjson_is_arr(yyjson_obj_get(stRes, "savedWifiNetworks")));
}

TEST(TrayRecoveryTest, ExcludesCoreServicesAndBuildsCandidatePaths) {
    EXPECT_TRUE(dms::trayrecovery::TrayRecoveryManager::isExcludedService("org.freedesktop.Notifications"));
    EXPECT_TRUE(dms::trayrecovery::TrayRecoveryManager::isExcludedService("org.kde.StatusNotifierWatcher"));
    EXPECT_FALSE(dms::trayrecovery::TrayRecoveryManager::isExcludedService("org.keepassxc.KeePassXC"));

    const auto paths = dms::trayrecovery::TrayRecoveryManager::candidateObjectPaths("org.example.App");
    ASSERT_EQ(paths.size(), 2U);
    EXPECT_EQ(paths[0], "/StatusNotifierItem");
    EXPECT_EQ(paths[1], "/org/ayatana/NotificationItem/App");
}

}  // namespace
