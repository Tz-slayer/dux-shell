#include "ipc/ipc_server.hpp"
#include "ipc/json_codec.hpp"
#include "location/location_manager.hpp"
#include "matugen/matugen_manager.hpp"
#include "tailscale/tailscale_manager.hpp"
#include "weather/weather_manager.hpp"

#include <QLocalSocket>
#include <QTemporaryDir>
#include <QTest>
#include <gtest/gtest.h>

#include <memory>
#include <string>

namespace {

class FakeLocationBackend final : public dms::location::ILocationBackend {
public:
    bool started = false;
    [[nodiscard]] bool isAvailable() const override { return true; }
    bool startWatching() override {
        started = true;
        return true;
    }
};

class FakeTailscaleClient final : public dms::tailscale::ITailscaleClient {
public:
    std::string lastPatch;
    std::string statusJson = R"({
        "Version":"1.104.1",
        "BackendState":"Running",
        "CurrentTailnet":{"Name":"my-tailnet","MagicDNSSuffix":"tail.ts.net"},
        "Self":{"ID":"n1","HostName":"workstation","DNSName":"workstation.tail.ts.net.","OS":"linux","Online":true,"TailscaleIPs":["100.64.0.1","fd7a::1"]},
        "Peer":{
            "p1":{"ID":"p1","HostName":"nas","DNSName":"nas.tail.ts.net.","OS":"linux","Online":true,"ExitNodeOption":true,"TailscaleIPs":["100.64.0.2"],"RxBytes":1024,"TxBytes":2048}
        }
    })";
    std::string prefsJson = R"({"ExitNodeAllowLANAccess":true})";

    [[nodiscard]] bool isAvailable() const override { return true; }
    bool fetchStatusJson(std::string& jsonOut, std::string*) override {
        jsonOut = statusJson;
        return true;
    }
    bool fetchPrefsJson(std::string& jsonOut, std::string*) override {
        jsonOut = prefsJson;
        return true;
    }
    bool patchPrefs(const std::string& patchJson, std::string*) override {
        lastPatch = patchJson;
        return true;
    }
};

class FakeWeatherFetcher final : public dms::weather::IWeatherFetcher {
public:
    int calls = 0;
    void fetchOpenMeteo(double, double, DoneFn onDone) override {
        ++calls;
        onDone(true, R"({"current":{"temperature_2m":21.5,"weather_code":1}})");
    }
};

TEST(LocationManagerTest, LazyStartsOnFirstQueryAndPushesUpdates) {
    auto fake = std::make_unique<FakeLocationBackend>();
    FakeLocationBackend* raw = fake.get();
    dms::location::LocationManager mgr(std::move(fake));

    // Must remain idle until queried or subscribed
    EXPECT_FALSE(raw->started);

    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const std::string sockPath = (dir.path() + "/loc.sock").toStdString();
    dms::ipc::IpcServer server;
    mgr.registerIpc(server);
    ASSERT_TRUE(server.listen(sockPath));
    EXPECT_FALSE(raw->started);

    QLocalSocket sub;
    sub.connectToServer(QString::fromStdString(sockPath));
    ASSERT_TRUE(sub.waitForConnected(2000));
    sub.write(R"({"method":"subscribe","params":{"services":["location"]}})" "\n");
    sub.flush();
    std::vector<std::string> initial;
    ASSERT_TRUE(QTest::qWaitFor([&]() {
        while (sub.canReadLine()) {
            initial.push_back(sub.readLine().toStdString());
        }
        return initial.size() >= 2;
    }, 2000));
    EXPECT_TRUE(raw->started);

    emit raw->locationUpdated(31.23, 121.47);
    ASSERT_TRUE(QTest::qWaitFor([&]() { return sub.canReadLine(); }, 2000));
    auto doc = dms::ipc::JsonDoc::parse(sub.readLine().toStdString());
    yyjson_val* data = yyjson_obj_get(yyjson_obj_get(doc.root(), "result"), "data");
    EXPECT_NEAR(dms::ipc::json::getDouble(data, "latitude").value_or(0.0), 31.23, 0.001);
}

TEST(TailscaleManagerTest, ParsesLocalApiStatusAndPatchesPrefs) {
    auto fake = std::make_unique<FakeTailscaleClient>();
    FakeTailscaleClient* raw = fake.get();
    dms::tailscale::TailscaleManager mgr(std::move(fake));
    ASSERT_TRUE(mgr.isAvailable());

    const auto st = mgr.getState();
    EXPECT_TRUE(st.connected);
    EXPECT_EQ(st.tailnetName, "my-tailnet");
    EXPECT_TRUE(st.exitNodeAllowLanAccess);
    EXPECT_EQ(st.self.tailscaleIp, "100.64.0.1");
    EXPECT_EQ(st.self.dnsName, "workstation.tail.ts.net");
    ASSERT_EQ(st.peers.size(), 1U);
    EXPECT_TRUE(st.peers[0].exitNodeOption);

    std::string err;
    ASSERT_TRUE(mgr.setExitNode("p1", &err));
    EXPECT_NE(raw->lastPatch.find("p1"), std::string::npos);
}

TEST(WeatherAndMatugenTest, AsyncResponsesCacheAndLatestWinsQueue) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const std::string sockPath = (dir.path() + "/wm.sock").toStdString();

    dms::ipc::IpcServer server;

    auto fakeWeather = std::make_unique<FakeWeatherFetcher>();
    FakeWeatherFetcher* rawWeather = fakeWeather.get();
    dms::weather::WeatherManager weather(std::move(fakeWeather));
    weather.registerIpc(server);

    std::function<void(bool, std::string)> pendingFinish;
    int runCount = 0;
    dms::matugen::MatugenManager matugen(
        [&](const dms::matugen::Options&, std::function<void(bool, std::string)> done) {
            ++runCount;
            pendingFinish = std::move(done);
        });
    matugen.registerIpc(server);
    ASSERT_TRUE(server.listen(sockPath));

    QLocalSocket client;
    client.connectToServer(QString::fromStdString(sockPath));
    ASSERT_TRUE(client.waitForConnected(2000));

    // Weather fetch + 5-min cache hit on second identical coordinate request
    client.write(R"({"id":1,"method":"weather.get","params":{"latitude":31.23,"longitude":121.47}})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto w1 = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    EXPECT_EQ(dms::ipc::json::getStr(yyjson_obj_get(w1.root(), "result"), "source"), "open-meteo");
    EXPECT_EQ(rawWeather->calls, 1);

    client.write(R"({"id":2,"method":"weather.get","params":{"latitude":31.23,"longitude":121.47}})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    (void)client.readLine();
    EXPECT_EQ(rawWeather->calls, 1);

    // Matugen latest-wins queue: submit 1 (active), then 2 (pending), then 3 (cancels 2)
    client.write(R"({"id":10,"method":"matugen.queue","params":{"kind":"image","value":"a.png"}})" "\n");
    client.write(R"({"id":11,"method":"matugen.queue","params":{"kind":"image","value":"b.png"}})" "\n");
    client.write(R"({"id":12,"method":"matugen.queue","params":{"kind":"image","value":"c.png"}})" "\n");
    client.flush();

    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto cancelledDoc = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    EXPECT_EQ(dms::ipc::json::getInt(cancelledDoc.root(), "id"), 11);
    EXPECT_EQ(dms::ipc::json::getStr(yyjson_obj_get(cancelledDoc.root(), "result"), "message"), "cancelled");

    ASSERT_TRUE(pendingFinish);
    pendingFinish(true, {});
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto done10 = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    EXPECT_EQ(dms::ipc::json::getInt(done10.root(), "id"), 10);

    ASSERT_EQ(runCount, 2);
    pendingFinish(true, {});
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto done12 = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    EXPECT_EQ(dms::ipc::json::getInt(done12.root(), "id"), 12);
}

}  // namespace
