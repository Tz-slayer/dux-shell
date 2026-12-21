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
        s.ethernetConnectionUuid = "active-ethernet";
        dms::network::EthernetDevice eth{};
        eth.name = "eth0";
        eth.connectionUuid = "active-ethernet";
        s.ethernetDevices.push_back(std::move(eth));
        dms::network::WiredConnection saved{};
        saved.uuid = "active-ethernet";
        saved.device = "eth0";
        saved.active = true;
        s.wiredConnections.push_back(std::move(saved));
        dms::network::WiFiDevice wd;
        wd.name = "wlan0";
        wd.connected = true;
        dms::network::WiFiNetwork n1;
        n1.ssid = "HomeNet";
        n1.signal = 40;
        n1.bssid = "11:22:33:44:55:66";
        n1.frequency = 2412;
        n1.channel = 1;
        n1.rate = 144;
        n1.secured = true;
        n1.connected = true;
        dms::network::WiFiNetwork n2;
        n2.ssid = "HomeNet";
        n2.signal = 85;
        n2.bssid = "11:22:33:44:55:99";
        n2.frequency = 5180;
        n2.channel = 36;
        n2.rate = 866;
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
    [[nodiscard]] std::optional<dms::network::WiredNetworkInfo> wiredInfo(std::string_view uuid) override {
        if (uuid != "wired-usb") return std::nullopt;
        dms::network::WiredNetworkInfo info{};
        info.iface = "enp0s20u1";
        info.ipv4.addresses.push_back("192.0.2.5/24");
        return info;
    }
    bool activateWiredProfile(const std::string& uuid, const std::string& device, std::string*) override {
        wiredProfileUuid = uuid;
        wiredProfileDevice = device;
        return true;
    }
    std::string wiredProfileUuid;
    std::string wiredProfileDevice;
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
    bool disconnectVpn(const std::string& id, std::string*) override {
        connectedVpn = id;
        return true;
    }
    bool deleteVpn(const std::string& id, std::string*) override {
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
    ASSERT_EQ(st.wifiDevices[0].networks.size(), 2U);
    const auto& connected = st.wifiDevices[0].networks[0];
    EXPECT_EQ(connected.bssid, "11:22:33:44:55:66");
    EXPECT_EQ(connected.frequency, 2412U);
    EXPECT_EQ(connected.channel, 1U);
    EXPECT_EQ(connected.rate, 144U);
    EXPECT_TRUE(connected.secured);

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
    EXPECT_EQ(dms::ipc::json::getStr(stRes, "ethernetConnectionUuid"), "active-ethernet");
    auto* device = yyjson_arr_get(yyjson_obj_get(stRes, "ethernetDevices"), 0);
    EXPECT_EQ(dms::ipc::json::getStr(device, "connectionUuid"), "active-ethernet");
    auto* profile = yyjson_arr_get(yyjson_obj_get(stRes, "wiredConnections"), 0);
    EXPECT_EQ(dms::ipc::json::getStr(profile, "uuid"), "active-ethernet");
    EXPECT_EQ(dms::ipc::json::getBool(profile, "isActive"), true);
}

TEST(NetworkManagerTest, WiredDetailsUseConnectionUuidAndReturnEmptyAddressArrays) {
    auto backend = std::make_unique<FakeNetworkBackend>();
    auto* fake = backend.get();
    dms::network::NetworkManager manager(std::move(backend));
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QString socket = dir.filePath("wired.sock");
    dms::ipc::IpcServer server;
    manager.registerIpc(server);
    ASSERT_TRUE(server.listen(socket.toStdString()));
    QLocalSocket client;
    client.connectToServer(socket);
    ASSERT_TRUE(client.waitForConnected(2000));

    client.write(R"({"id":1,"method":"network.ethernet.info","params":{"uuid":"wired-usb"}})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&] { return client.canReadLine(); }, 2000));
    const auto reply = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    auto* result = yyjson_obj_get(reply.root(), "result");
    ASSERT_NE(result, nullptr);
    EXPECT_EQ(dms::ipc::json::getStr(result, "uuid"), "wired-usb");
    EXPECT_EQ(dms::ipc::json::getStr(result, "iface"), "enp0s20u1");
    auto* ips = yyjson_obj_get(yyjson_obj_get(result, "IPv6s"), "ips");
    EXPECT_TRUE(yyjson_is_arr(ips));
    EXPECT_EQ(yyjson_arr_size(ips), 0U);

    client.write(R"({"id":2,"method":"network.ethernet.info","params":{"uuid":"inactive"}})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&] { return client.canReadLine(); }, 2000));
    const auto inactive = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    EXPECT_TRUE(dms::ipc::json::getStr(inactive.root(), "error").has_value());

    client.write(R"({"id":3,"method":"network.ethernet.connect.config","params":{"uuid":"wired-usb","device":"enp0s20u1"}})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&] { return client.canReadLine(); }, 2000));
    const auto connected = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    EXPECT_FALSE(dms::ipc::json::getStr(connected.root(), "error").has_value());
    EXPECT_EQ(fake->wiredProfileUuid, "wired-usb");
    EXPECT_EQ(fake->wiredProfileDevice, "enp0s20u1");
}

TEST(NetworkManagerTest, AcceptsVpnIdentifiersUsedByQmlAndRejectsEmptyTargets) {
    auto backend = std::make_unique<FakeNetworkBackend>();
    auto* fake = backend.get();
    dms::network::NetworkManager manager(std::move(backend));
    QTemporaryDir dir;
    dms::ipc::IpcServer server;
    manager.registerIpc(server);
    const auto path = dir.path() + "/vpn.sock";
    ASSERT_TRUE(server.listen(path.toStdString()));
    QLocalSocket client;
    client.connectToServer(path);
    ASSERT_TRUE(client.waitForConnected(2000));
    for (const auto* method : {"connect", "disconnect", "delete"}) {
        for (const auto* key : {"uuidOrName", "uuid", "name"}) {
            const auto request = QString("{\"id\":1,\"method\":\"network.vpn.%1\",\"params\":{\"%2\":\"test-vpn\"}}\n").arg(method, key);
            client.write(request.toUtf8());
            client.flush();
            ASSERT_TRUE(QTest::qWaitFor([&] { return client.canReadLine(); }, 2000));
            auto reply = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
            EXPECT_EQ(yyjson_obj_get(reply.root(), "error"), nullptr);
            EXPECT_EQ(fake->connectedVpn, "test-vpn");
        }
        fake->connectedVpn.clear();
        client.write(QString("{\"id\":2,\"method\":\"network.vpn.%1\",\"params\":{}}\n").arg(method).toUtf8());
        client.flush();
        ASSERT_TRUE(QTest::qWaitFor([&] { return client.canReadLine(); }, 2000));
        auto reply = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
        EXPECT_NE(yyjson_obj_get(reply.root(), "error"), nullptr);
        EXPECT_TRUE(fake->connectedVpn.empty());
    }
}

TEST(NetworkManagerTest, VpnListsReturnArraysConsumedByQml) {
    for (bool populated : {false, true}) {
        auto backend = std::make_unique<FakeNetworkBackend>();
        if (populated) {
            backend->state.vpnProfiles.push_back({.name = "Example", .uuid = "vpn-1", .type = "vpn", .serviceType = "", .autoconnect = false});
            backend->state.vpnActive.push_back({.name = "Example", .uuid = "vpn-1", .device = "tun0", .state = "activated", .type = "vpn", .serviceType = ""});
        }
        dms::network::NetworkManager manager(std::move(backend));
        QTemporaryDir dir;
        dms::ipc::IpcServer server;
        manager.registerIpc(server);
        const auto path = dir.path() + "/vpn-lists.sock";
        ASSERT_TRUE(server.listen(path.toStdString()));
        QLocalSocket client;
        client.connectToServer(path);
        ASSERT_TRUE(client.waitForConnected(2000));
        for (const auto* method : {"profiles", "active", "plugins"}) {
            client.write(QString("{\"id\":1,\"method\":\"network.vpn.%1\"}\n").arg(method).toUtf8());
            client.flush();
            ASSERT_TRUE(QTest::qWaitFor([&] { return client.canReadLine(); }, 2000));
            auto reply = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
            auto* result = yyjson_obj_get(reply.root(), "result");
            ASSERT_TRUE(yyjson_is_arr(result)) << method;
            const bool hasEntry = populated && std::string_view(method) != "plugins";
            EXPECT_EQ(yyjson_arr_size(result), hasEntry ? 1U : 0U) << method;
            if (hasEntry) {
                EXPECT_EQ(dms::ipc::json::getStr(yyjson_arr_get(result, 0), "uuid"), "vpn-1");
            }
        }
    }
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

class FakeAccessoryBatterySource final : public dms::bluez::sony::IAccessoryBatterySource {
public:
    std::vector<dms::bluez::sony::SonyDeviceTarget> synced;
    std::map<std::string, dms::bluez::sony::SonyBatteryState> readings;

    void syncDevices(const std::vector<dms::bluez::sony::SonyDeviceTarget>& devices) override {
        synced = devices;
    }

    [[nodiscard]] std::optional<dms::bluez::sony::SonyBatteryState> readingFor(
        const std::string& address) const override {
        const auto it = readings.find(address);
        if (it == readings.end()) {
            return std::nullopt;
        }
        return it->second;
    }

    void pushReading(const std::string& address, dms::bluez::sony::SonyBatteryState state) {
        readings[address] = std::move(state);
        emit batteryChanged();
    }
};

TEST(SonyMdrProtocolTest, EncodesDecodesFramesAndRejectsCorruptChecksum) {
    using namespace dms::bluez::sony;
    const SonyFrame src{
        .frameType = kFrameTypeDataMdr,
        .sequence = 1,
        .payload = {kV2BatteryGet, 0x09, kStartMarker, kEndMarker, kEscapeMarker},
    };
    const auto packet = encodeFrame(src);
    ASSERT_GE(packet.size(), 9U);
    EXPECT_EQ(packet.front(), kStartMarker);
    EXPECT_EQ(packet.back(), kEndMarker);

    const auto bounds = findFrameBounds(packet);
    ASSERT_TRUE(bounds.has_value());
    const auto decoded = decodeFrameBody(
        std::span<const uint8_t>(packet).subspan(bounds->first + 1, bounds->second - bounds->first - 1));
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(*decoded, src);

    auto corrupted = packet;
    corrupted[corrupted.size() - 2] ^= 0x55;
    const auto badBounds = findFrameBounds(corrupted);
    ASSERT_TRUE(badBounds.has_value());
    EXPECT_FALSE(decodeFrameBody(
                     std::span<const uint8_t>(corrupted).subspan(
                         badBounds->first + 1, badBounds->second - badBounds->first - 1))
                     .has_value());
}

TEST(SonyMdrProtocolTest, ParsesV1AndV2BatteryWithoutDowngradingTws) {
    using namespace dms::bluez::sony;

    SonyBatteryState tws;
    const uint8_t v2Lr[] = {0x25, 0x09, 80, 0, 90, 1};
    ASSERT_TRUE(parseBatteryNotification(v2Lr, tws));
    EXPECT_EQ(tws.deviceType, "tws");
    EXPECT_EQ(tws.left, 80);
    EXPECT_FALSE(tws.leftCharging);
    EXPECT_EQ(tws.right, 90);
    EXPECT_TRUE(tws.rightCharging);
    EXPECT_EQ(tws.main, 80);

    const uint8_t v2Case[] = {0x23, 0x0A, 87, 0, 0x1E};
    ASSERT_TRUE(parseBatteryNotification(v2Case, tws));
    EXPECT_EQ(tws.caseLevel, 87);
    EXPECT_FALSE(tws.caseCharging);

    // System-level notification must not overwrite TWS type or min(L, R) main level.
    const uint8_t v2Sys[] = {0x25, 0x00, 85, 0};
    ASSERT_TRUE(parseBatteryNotification(v2Sys, tws));
    EXPECT_EQ(tws.deviceType, "tws");
    EXPECT_EQ(tws.main, 80);

    // Legacy V1 over-ear echo sets "single".
    SonyBatteryState singleV1;
    const uint8_t v1Echo[] = {0x11, 0x01, 70, 1, 0, 0};
    ASSERT_TRUE(parseBatteryNotification(v1Echo, singleV1));
    EXPECT_EQ(singleV1.deviceType, "single");
    EXPECT_EQ(singleV1.main, 70);
    EXPECT_TRUE(singleV1.mainCharging);
}

TEST(SonyMdrProtocolTest, ParsesSdpRfcommChannelAndDeviceMatching) {
    using namespace dms::bluez::sony;

    uint8_t bdaddr[6]{};
    ASSERT_TRUE(parseMacAddress("11:22:33:44:55:66", bdaddr));
    EXPECT_EQ(bdaddr[0], 0x66);
    EXPECT_EQ(bdaddr[5], 0x11);
    EXPECT_FALSE(parseMacAddress("bad-mac", bdaddr));

    const auto req = buildSdpSearchAttrRequest(0x0007, kServiceUuidV2, {});
    ASSERT_GE(req.size(), 5U);
    EXPECT_EQ(req[0], 0x06);

    // Minimal valid SDP ServiceSearchAttributeResponse containing RFCOMM UUID (0x0003) + channel 9.
    const std::vector<uint8_t> attrList = {0x35, 0x07, 0x35, 0x05, 0x19, 0x00, 0x03, 0x08, 0x09};
    std::vector<uint8_t> rsp = {0x07, 0x00, 0x07, 0x00, static_cast<uint8_t>(2 + attrList.size() + 1), 0x00, static_cast<uint8_t>(attrList.size())};
    rsp.insert(rsp.end(), attrList.begin(), attrList.end());
    rsp.push_back(0x00);

    uint8_t ch = 0;
    std::vector<uint8_t> cont;
    ASSERT_TRUE(parseSdpSearchAttrResponse(rsp, 0x0007, ch, cont));
    EXPECT_EQ(ch, 9);
    EXPECT_TRUE(cont.empty());

    const std::vector<std::string> sonyUuids = {"956c7b26-d49a-4ba8-b03f-b17d393cb6e2"};
    EXPECT_TRUE(matchesSonyAudioDevice("Unknown", 0x240404, "audio-headphones", sonyUuids));
    EXPECT_FALSE(matchesSonyAudioDevice("Logitech MX Master", 0x002580, "input-mouse", {}));
}

TEST(BluezManagerTest, MergesAccessoryBatteryReadingsAndPublishesOverIpc) {
    auto backend = std::make_unique<FakeBluezBackend>();
    backend->state.devices[1].name = "WF-1000XM4";
    backend->state.devices[1].alias = "WF-1000XM4";
    backend->state.devices[1].deviceClass = 0x240404;
    backend->state.devices[1].icon = "audio-headphones";

    auto acc = std::make_unique<FakeAccessoryBatterySource>();
    auto* rawAcc = acc.get();

    dms::bluez::BluezManager mgr(std::move(backend), std::move(acc));
    ASSERT_EQ(rawAcc->synced.size(), 1U);
    EXPECT_EQ(rawAcc->synced[0].address, "11:22:33:44:55:66");

    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const std::string sockPath = (dir.path() + "/bt-acc.sock").toStdString();
    dms::ipc::IpcServer server;
    mgr.registerIpc(server);
    ASSERT_TRUE(server.listen(sockPath));

    QLocalSocket client;
    client.connectToServer(QString::fromStdString(sockPath));
    ASSERT_TRUE(client.waitForConnected(2000));

    dms::bluez::sony::SonyBatteryState reading;
    reading.deviceType = "tws";
    reading.left = 75;
    reading.right = 80;
    reading.rightCharging = true;
    reading.caseLevel = 92;
    reading.main = 75;
    rawAcc->pushReading("11:22:33:44:55:66", reading);

    client.write(R"({"id":1,"method":"bluetooth.getState"})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto doc = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    auto* result = yyjson_obj_get(doc.root(), "result");
    auto* connected = yyjson_obj_get(result, "connectedDevices");
    ASSERT_TRUE(yyjson_is_arr(connected));
    ASSERT_EQ(yyjson_arr_size(connected), 1U);
    auto* dev = yyjson_arr_get(connected, 0);
    EXPECT_EQ(dms::ipc::json::getInt(dev, "battery"), 75);
    auto* accessory = yyjson_obj_get(dev, "accessory");
    ASSERT_NE(accessory, nullptr);
    EXPECT_EQ(dms::ipc::json::getStr(accessory, "deviceType"), "tws");
    EXPECT_EQ(dms::ipc::json::getInt(accessory, "left"), 75);
    EXPECT_EQ(dms::ipc::json::getInt(accessory, "right"), 80);
    EXPECT_EQ(dms::ipc::json::getBool(accessory, "rightCharging"), true);
    EXPECT_EQ(dms::ipc::json::getInt(accessory, "case"), 92);
}

}  // namespace
