#include "matugen/browser_themes.hpp"
#include "cli/cli_commands.hpp"
#include "ipc/ipc_server.hpp"
#include "ipc/json_codec.hpp"
#include "location/location_manager.hpp"
#include "matugen/matugen_color.hpp"
#include "matugen/matugen_manager.hpp"
#include "tailscale/tailscale_manager.hpp"
#include "weather/weather_manager.hpp"

#include <QDir>
#include <QFile>
#include <QImage>
#include <QLocalSocket>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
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
    bool failOpenMeteo = false;
    void fetchOpenMeteo(double, double, DoneFn onDone) override {
        ++calls;
        if (failOpenMeteo) {
            onDone(false, "timeout");
            return;
        }
        onDone(
            true,
            R"({"current":{"temperature_2m":21.5,"weather_code":1},"hourly":{"time":["2026-11-16T12:00"],"temperature_2m":[21.5]},"daily":{"time":["2026-11-16"],"temperature_2m_max":[24],"temperature_2m_min":[15]}})");
    }
    void fetchProvider(const std::string& provider, double lat, double lon, DoneFn onDone) override {
        if (provider == "openmeteo") {
            fetchOpenMeteo(lat, lon, std::move(onDone));
            return;
        }
        if (provider == "metno") {
            ++calls;
            onDone(
                true,
                R"({"current":{"temperature_2m":19.0,"weather_code":3},"hourly":{"time":["2026-11-16T12:00"],"temperature_2m":[19.0]},"daily":{"time":["2026-11-16"],"temperature_2m_max":[20],"temperature_2m_min":[14]}})");
            return;
        }
        onDone(false, "unknown");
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

    // Chunked Transfer-Encoding HTTP/1.1 responses from tailscaled must decode cleanly.
    const QByteArray chunkedRaw =
        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nTransfer-Encoding: chunked\r\n\r\n"
        "12\r\n{\"BackendState\":\"R\r\n"
        "9\r\nunning\"}\n\r\n"
        "0\r\n\r\n";
    std::string decoded, decErr;
    ASSERT_TRUE(dms::tailscale::UnixHttpTailscaleClient::decodeHttpResponse(chunkedRaw, decoded, &decErr)) << decErr;
    EXPECT_EQ(decoded, "{\"BackendState\":\"Running\"}\n");

    // 403 Forbidden includes body text and operator hint.
    const QByteArray errRaw =
        "HTTP/1.1 403 Forbidden\r\nContent-Length: 25\r\n\r\nprefs write access denied";
    std::string bodyIgnored, httpErr;
    EXPECT_FALSE(dms::tailscale::UnixHttpTailscaleClient::decodeHttpResponse(errRaw, bodyIgnored, &httpErr));
    EXPECT_NE(httpErr.find("prefs write access denied"), std::string::npos);
    EXPECT_NE(httpErr.find("sudo tailscale set --operator="), std::string::npos);

    // User LoginName maps to Peer::owner and Self::online is true when Running.
    dms::tailscale::TailscaleState parsed;
    ASSERT_TRUE(dms::tailscale::TailscaleManager::parseLocalApiStatus(
        R"({"BackendState":"Running","User":{"42":{"LoginName":"alice@example.com"}},"Self":{"ID":"s1","HostName":"other","DNSName":"workstation.tail.ts.net.","UserID":42,"TailscaleIPs":["100.64.0.1"]},"Peer":{"p1":{"ID":"p1","HostName":"vps","DNSName":"exit1.tail.ts.net.","UserID":42,"Online":true,"TailscaleIPs":["100.64.0.2"]}}})",
        parsed));
    EXPECT_TRUE(parsed.self.online);
    EXPECT_EQ(parsed.self.hostname, "workstation");
    EXPECT_EQ(parsed.self.owner, "alice@example.com");
    ASSERT_EQ(parsed.peers.size(), 1U);
    EXPECT_EQ(parsed.peers[0].hostname, "exit1");
    EXPECT_EQ(parsed.peers[0].owner, "alice@example.com");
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
    client.write(
        R"({"id":1,"method":"weather.get","params":{"latitude":31.23,"longitude":121.47,"providers":["openmeteo"]}})"
        "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto w1 = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    EXPECT_EQ(dms::ipc::json::getStr(yyjson_obj_get(w1.root(), "result"), "source"), "openmeteo");
    EXPECT_EQ(rawWeather->calls, 1);

    client.write(
        R"({"id":2,"method":"weather.get","params":{"latitude":31.23,"longitude":121.47,"providers":["openmeteo"]}})"
        "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    (void)client.readLine();
    EXPECT_EQ(rawWeather->calls, 1);

    // Fallback: when primary openmeteo fails, ["openmeteo","metno"] falls back to metno
    rawWeather->failOpenMeteo = true;
    client.write(
        R"({"id":3,"method":"weather.get","params":{"latitude":30.66,"longitude":104.06,"providers":["openmeteo","metno"]}})"
        "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto w3 = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    EXPECT_EQ(dms::ipc::json::getStr(yyjson_obj_get(w3.root(), "result"), "source"), "metno");

    // MET Norway normalization maps symbol_code and converts wind m/s -> km/h
    const std::string metNoSample =
        R"({"properties":{"timeseries":[)"
        R"({"time":"2026-11-16T06:00:00Z","data":{"instant":{"details":{"air_temperature":16.0,"relative_humidity":70,"wind_speed":5.0,"wind_from_direction":180}},"next_1_hours":{"summary":{"symbol_code":"partlycloudy_day"},"details":{"probability_of_precipitation":20}},"next_6_hours":{"summary":{"symbol_code":"rain"},"details":{"air_temperature_max":19.0,"air_temperature_min":12.0,"probability_of_precipitation":40}},"next_12_hours":{"summary":{"symbol_code":"cloudy"},"details":{}}}},)"
        R"({"time":"2026-11-16T07:00:00Z","data":{"instant":{"details":{"air_temperature":17.5,"relative_humidity":65,"wind_speed":4.0,"wind_from_direction":190}},"next_1_hours":{"summary":{"symbol_code":"clearsky_day"},"details":{"probability_of_precipitation":5}}}})"
        R"(]}})";
    std::string convertedJson, convErr;
    ASSERT_TRUE(
        dms::weather::WeatherManager::convertMetNoToOpenMeteo(metNoSample, 30.66, 104.06, convertedJson, &convErr))
        << convErr;
    auto cDoc = dms::ipc::JsonDoc::parse(convertedJson);
    ASSERT_TRUE(cDoc.valid());
    yyjson_val* curObj = yyjson_obj_get(cDoc.root(), "current");
    ASSERT_NE(curObj, nullptr);
    EXPECT_DOUBLE_EQ(dms::ipc::json::getDouble(curObj, "temperature_2m").value_or(0.0), 16.0);
    EXPECT_DOUBLE_EQ(dms::ipc::json::getDouble(curObj, "weather_code").value_or(-1.0), 2.0);
    EXPECT_DOUBLE_EQ(dms::ipc::json::getDouble(curObj, "wind_speed_10m").value_or(0.0), 18.0);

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

TEST(MatugenPipelineTest, ExtractsColorfulSeedGeneratesDank16AndRendersColorsJson) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());

    // 64x64 PNG: 70% muted grey background + 30% vivid coral orange -> colorful scorer must pick the coral orange.
    const QString pngPath = dir.path() + "/wallpaper.png";
    {
        QImage img(64, 64, QImage::Format_ARGB32);
        img.fill(qRgb(48, 50, 54));
        for (int y = 0; y < 64; ++y) {
            for (int x = 0; x < 20; ++x) {
                img.setPixel(x, y, qRgb(242, 92, 58));
            }
        }
        ASSERT_TRUE(img.save(pngPath, "PNG"));
    }

    std::string err;
    const auto seed = dms::matugen::extractSourceColor(pngPath.toStdString(), &err);
    ASSERT_TRUE(seed.has_value()) << err;
    const auto seedArgb = dms::matugen::parseHexArgb(*seed);
    ASSERT_TRUE(seedArgb.has_value());
    const auto seedHct = dms::matugen::argbToHct(*seedArgb);
    EXPECT_GT(seedHct.chroma, 35.0);

    // Dank16 variant JSON exposes color0..color15 with dark/light/default hex fields.
    const std::string d16Json = dms::matugen::generateDank16VariantJson(
        "#ffb4a0", "#9c3b21", "#141212", "#fbf8f7", "#6f2512", "#ffdad1", false, "medium");
    auto d16Doc = dms::ipc::JsonDoc::parse(d16Json);
    ASSERT_TRUE(d16Doc.valid());
    yyjson_val* c6 = yyjson_obj_get(d16Doc.root(), "color6");
    ASSERT_NE(c6, nullptr);
    EXPECT_EQ(dms::ipc::json::getStr(yyjson_obj_get(c6, "dark"), "hex"), "#ffb4a0");
    EXPECT_EQ(dms::ipc::json::getStr(yyjson_obj_get(c6, "light"), "hex"), "#9c3b21");

    // 2025 / dms spec overrides generate primary and secondary for tonal-spot.
    const auto specJson = dms::matugen::generateSpecColorsJson(*seed, "scheme-tonal-spot", 0.0, false, "dms", &err);
    ASSERT_TRUE(specJson.has_value()) << err;
    auto specDoc = dms::ipc::JsonDoc::parse(*specJson);
    ASSERT_TRUE(specDoc.valid());
    EXPECT_NE(yyjson_obj_get(specDoc.root(), "primary"), nullptr);
    EXPECT_NE(yyjson_obj_get(specDoc.root(), "secondary"), nullptr);

    // CLI "matugen check" returns valid JSON array.
    std::ostringstream cliOut, cliErr;
    const auto rc = dms::cli::dispatchSubcommand({"matugen", "check"}, {}, cliOut, cliErr);
    ASSERT_TRUE(rc.has_value());
    EXPECT_EQ(*rc, 0);
    auto checkDoc = dms::ipc::JsonDoc::parse(cliOut.str());
    ASSERT_TRUE(checkDoc.valid());
    EXPECT_TRUE(yyjson_is_arr(checkDoc.root()));

    // qtengine config merge preserves existing user keys.
    const QString cfgDir = dir.path() + "/cfg";
    ASSERT_TRUE(QDir().mkpath(cfgDir + "/qtengine"));
    {
        QFile f(cfgDir + "/qtengine/config.json");
        ASSERT_TRUE(f.open(QIODevice::WriteOnly));
        ASSERT_GE(f.write(R"({"customKey": 123})"), 0);
    }
    ASSERT_TRUE(dms::matugen::MatugenManager::syncQtengineConfig(cfgDir.toStdString(), "Papirus", &err)) << err;
    {
        QFile f(cfgDir + "/qtengine/config.json");
        ASSERT_TRUE(f.open(QIODevice::ReadOnly));
        auto qdoc = dms::ipc::JsonDoc::parse(f.readAll().toStdString());
        ASSERT_TRUE(qdoc.valid());
        EXPECT_EQ(dms::ipc::json::getInt(qdoc.root(), "customKey"), 123);
        EXPECT_EQ(dms::ipc::json::getStr(yyjson_obj_get(qdoc.root(), "theme"), "iconTheme"), "Papirus");
    }

    // End-to-end colorsOnly render using quickshell/matugen templates when matugen binary is installed.
    if (!QStandardPaths::findExecutable(QStringLiteral("matugen")).isEmpty()) {
        std::string shellDir;
        std::filesystem::path cur = std::filesystem::current_path();
        for (int up = 0; up < 4; ++up) {
            if (std::filesystem::exists(cur / "quickshell" / "matugen" / "templates" / "dank.json")) {
                shellDir = (cur / "quickshell").string();
                break;
            }
            if (!cur.has_parent_path()) break;
            cur = cur.parent_path();
        }
        if (!shellDir.empty()) {
            const std::string stateDir = (dir.path() + "/state").toStdString();
            dms::matugen::Options opts;
            opts.stateDir = stateDir;
            opts.shellDir = shellDir;
            opts.configDir = cfgDir.toStdString();
            opts.kind = "image";
            opts.value = pngPath.toStdString();
            opts.mode = "dark";
            opts.matugenType = "scheme-tonal-spot";
            opts.sourceMode = "colorful";
            opts.colorsOnly = true;

            dms::matugen::BuildResult res1;
            ASSERT_TRUE(dms::matugen::MatugenManager::runBuild(opts, &res1, &err)) << err;
            EXPECT_TRUE(res1.changed);
            EXPECT_FALSE(res1.primaryDark.empty());
            EXPECT_FALSE(res1.secondaryDark.empty());

            std::ifstream colorsIn(stateDir + "/dms-colors.json", std::ios::binary);
            ASSERT_TRUE(colorsIn.is_open());
            const std::string colorsText((std::istreambuf_iterator<char>(colorsIn)), std::istreambuf_iterator<char>());
            auto colorsDoc = dms::ipc::JsonDoc::parse(colorsText);
            ASSERT_TRUE(colorsDoc.valid());
            yyjson_val* darkObj = yyjson_obj_get(yyjson_obj_get(colorsDoc.root(), "colors"), "dark");
            ASSERT_NE(darkObj, nullptr);
            EXPECT_TRUE(dms::ipc::json::getStr(darkObj, "primary").has_value());
            EXPECT_TRUE(dms::ipc::json::getStr(darkObj, "secondary").has_value());

            // Second identical run reports changed == false (exit code 2 in CLI).
            dms::matugen::BuildResult res2;
            ASSERT_TRUE(dms::matugen::MatugenManager::runBuild(opts, &res2, &err)) << err;
            EXPECT_FALSE(res2.changed);

            // Switching to a second wallpaper with spec=2025 must update primary and secondary colors.
            const QString pngPath2 = dir.path() + "/wallpaper2.png";
            {
                QImage img2(64, 64, QImage::Format_ARGB32);
                img2.fill(qRgb(24, 48, 96));
                for (int y = 0; y < 64; ++y) {
                    for (int x = 0; x < 20; ++x) {
                        img2.setPixel(x, y, qRgb(60, 140, 240));
                    }
                }
                ASSERT_TRUE(img2.save(pngPath2, "PNG"));
            }
            opts.spec = "2025";
            opts.value = pngPath2.toStdString();
            dms::matugen::BuildResult res3;
            ASSERT_TRUE(dms::matugen::MatugenManager::runBuild(opts, &res3, &err)) << err;
            EXPECT_TRUE(res3.changed);
            EXPECT_NE(res3.primaryDark, res1.primaryDark);
            EXPECT_NE(res3.secondaryDark, res1.secondaryDark);
            EXPECT_NE(res3.primaryDark, "#c6c6c6");
            EXPECT_NE(res3.secondaryDark, "#c6c6c6");

            std::ifstream colorsIn2(stateDir + "/dms-colors.json", std::ios::binary);
            ASSERT_TRUE(colorsIn2.is_open());
            const std::string colorsText2((std::istreambuf_iterator<char>(colorsIn2)), std::istreambuf_iterator<char>());
            auto colorsDoc2 = dms::ipc::JsonDoc::parse(colorsText2);
            ASSERT_TRUE(colorsDoc2.valid());
            yyjson_val* darkObj2 = yyjson_obj_get(yyjson_obj_get(colorsDoc2.root(), "colors"), "dark");
            ASSERT_NE(darkObj2, nullptr);
            EXPECT_EQ(dms::ipc::json::getStr(darkObj2, "primary"), res3.primaryDark);
            EXPECT_EQ(dms::ipc::json::getStr(darkObj2, "secondary"), res3.secondaryDark);

            // colorsJsonOnly returns palette JSON directly without writing dms-colors.json
            opts.value = pngPath.toStdString();
            opts.spec = "2021";
            opts.colorsJsonOnly = true;
            dms::matugen::BuildResult resExtract;
            ASSERT_TRUE(dms::matugen::MatugenManager::runBuild(opts, &resExtract, &err)) << err;
            EXPECT_FALSE(resExtract.colorsJson.empty());
            auto extractDoc = dms::ipc::JsonDoc::parse(resExtract.colorsJson);
            ASSERT_TRUE(extractDoc.valid());
            EXPECT_EQ(
                dms::ipc::json::getStr(yyjson_obj_get(yyjson_obj_get(extractDoc.root(), "colors"), "dark"), "primary"),
                res1.primaryDark);

            std::ifstream colorsAfterExtract(stateDir + "/dms-colors.json", std::ios::binary);
            ASSERT_TRUE(colorsAfterExtract.is_open());
            const std::string afterText((std::istreambuf_iterator<char>(colorsAfterExtract)), std::istreambuf_iterator<char>());
            EXPECT_EQ(afterText, colorsText2);
        }
    }
}

TEST(MatugenSpecTest, MatchesGoMaterialSpecReference) {
    auto specRoleColor = [](const std::string& seed,
                            const std::string& scheme,
                            const std::string& spec,
                            bool light,
                            const char* role,
                            const char* variant) -> std::string {
        std::string err;
        auto raw = dms::matugen::generateSpecColorsJson(seed, scheme, 0.0, light, spec, &err);
        EXPECT_TRUE(raw.has_value()) << err;
        if (!raw.has_value()) return {};
        auto doc = dms::ipc::JsonDoc::parse(*raw);
        EXPECT_TRUE(doc.valid());
        yyjson_val* r = yyjson_obj_get(doc.root(), role);
        EXPECT_NE(r, nullptr) << role;
        yyjson_val* v = yyjson_obj_get(r, variant);
        EXPECT_NE(v, nullptr) << variant;
        return std::string(dms::ipc::json::getStr(v, "color").value_or(""));
    };

    auto maxChannelDelta = [](const std::string& a, const std::string& b) -> int {
        auto argbA = dms::matugen::parseHexArgb(a);
        auto argbB = dms::matugen::parseHexArgb(b);
        if (!argbA || !argbB) return 999;
        int dR = std::abs(static_cast<int>((*argbA >> 16) & 0xff) - static_cast<int>((*argbB >> 16) & 0xff));
        int dG = std::abs(static_cast<int>((*argbA >> 8) & 0xff) - static_cast<int>((*argbB >> 8) & 0xff));
        int dB = std::abs(static_cast<int>(*argbA & 0xff) - static_cast<int>(*argbB & 0xff));
        return std::max({dR, dG, dB});
    };

    // Go TestGenerateSpecColorsRejectsSmart
    std::string err;
    EXPECT_FALSE(dms::matugen::generateSpecColorsJson("#1e88e5", "scheme-smart", 0.0, false, "2025", &err).has_value());
    EXPECT_FALSE(dms::matugen::specSupportsScheme("2025", "scheme-smart"));
    EXPECT_TRUE(dms::matugen::specSupportsScheme("2025", "scheme-vibrant"));
    EXPECT_TRUE(dms::matugen::specSupportsScheme("dms", "scheme-vibrant"));
    EXPECT_FALSE(dms::matugen::specSupportsScheme("dms", "scheme-content"));

    // Go TestGenerateSpecColors2025IsBolderThan2021
    EXPECT_EQ(specRoleColor("#ff3d00", "scheme-vibrant", "2021", false, "primary", "dark"), "#ffb4a2");
    const std::string v25PrimaryDark = specRoleColor("#ff3d00", "scheme-vibrant", "2025", false, "primary", "dark");
    EXPECT_EQ(v25PrimaryDark, "#ff8f73");
    EXPECT_EQ(specRoleColor("#ff3d00", "scheme-vibrant", "2025", false, "primary", "default"), v25PrimaryDark);
    EXPECT_EQ(specRoleColor("#ff3d00", "scheme-vibrant", "2025", false, "source_color", "dark"), "#ff3d00");

    // Go TestGenerateSpecColorsDefaultFollowsMode
    const std::string lightPrimary = specRoleColor("#1e88e5", "scheme-tonal-spot", "2021", true, "primary", "light");
    const std::string darkPrimary = specRoleColor("#1e88e5", "scheme-tonal-spot", "2021", true, "primary", "dark");
    const std::string defPrimary = specRoleColor("#1e88e5", "scheme-tonal-spot", "2021", true, "primary", "default");
    EXPECT_EQ(defPrimary, lightPrimary);
    EXPECT_NE(defPrimary, darkPrimary);

    // Go TestGenerateSpecColorsDMSKeepsVibrantAccentsOnTonalSpotSurfaces
    const std::string dmsPriD = specRoleColor("#1c7ecc", "scheme-vibrant", "dms", false, "primary", "dark");
    const std::string vibPriD = specRoleColor("#1c7ecc", "scheme-vibrant", "2025", false, "primary", "dark");
    EXPECT_EQ(dmsPriD, vibPriD);
    EXPECT_EQ(specRoleColor("#1c7ecc", "scheme-vibrant", "dms", false, "secondary_container", "dark"),
              specRoleColor("#1c7ecc", "scheme-vibrant", "2025", false, "secondary_container", "dark"));
    EXPECT_EQ(specRoleColor("#1c7ecc", "scheme-vibrant", "dms", false, "primary", "light"),
              specRoleColor("#1c7ecc", "scheme-vibrant", "2025", false, "primary", "light"));
    const std::string dmsSurfD = specRoleColor("#1c7ecc", "scheme-vibrant", "dms", false, "surface", "dark");
    const std::string vibSurfD = specRoleColor("#1c7ecc", "scheme-vibrant", "2025", false, "surface", "dark");
    const std::string tsSurfD = specRoleColor("#1c7ecc", "scheme-tonal-spot", "2025", false, "surface", "dark");
    EXPECT_NE(dmsSurfD, vibSurfD);
    EXPECT_LE(maxChannelDelta(tsSurfD, dmsSurfD), 4);
    const std::string tsPriD = specRoleColor("#1c7ecc", "scheme-tonal-spot", "2025", false, "primary", "dark");
    const std::string tsDmsPriD = specRoleColor("#1c7ecc", "scheme-tonal-spot", "dms", false, "primary", "dark");
    EXPECT_NE(tsPriD, tsDmsPriD);
    EXPECT_NE(dmsPriD, tsDmsPriD);

    // Regression: periwinkle blue seed (#7185cf) must not collapse to #c6c6c6 grayscale in 2025 dark mode.
    EXPECT_EQ(specRoleColor("#7185cf", "scheme-tonal-spot", "2025", false, "primary", "dark"), "#bcc5ee");
    EXPECT_EQ(specRoleColor("#7185cf", "scheme-tonal-spot", "2025", false, "secondary", "dark"), "#c2c5dd");
}

}  // namespace


TEST(MatugenSpecTest, SurfaceTintChangesOnlyDuxNeutralRoles) {
    auto role = [](std::string_view spec, std::string_view tint, const char* name) {
        auto json = dms::matugen::generateSpecColorsJson("#1c7ecc", "scheme-vibrant", 0.0, false, spec, nullptr, tint);
        EXPECT_TRUE(json.has_value());
        if (!json) return std::string{};
        auto doc = dms::ipc::JsonDoc::parse(*json);
        return std::string(dms::ipc::json::getStr(
            yyjson_obj_get(yyjson_obj_get(doc.root(), name), "dark"), "color").value_or(""));
    };
    const auto untinted = dms::matugen::parseHexArgb(role("dms", "off", "surface"));
    ASSERT_TRUE(untinted);
    EXPECT_EQ((*untinted >> 16) & 0xff, (*untinted >> 8) & 0xff);
    EXPECT_EQ((*untinted >> 8) & 0xff, *untinted & 0xff);
    EXPECT_NE(role("dms", "off", "surface"), role("dms", "high", "surface"));
    EXPECT_EQ(role("dms", "off", "primary"), role("dms", "high", "primary"));
    EXPECT_EQ(role("2025", "off", "surface"), role("2025", "high", "surface"));
    EXPECT_FALSE(dms::matugen::generateSpecColorsJson(
        "#1c7ecc", "scheme-vibrant", 0.0, false, "dms", nullptr, "invalid"));
}

TEST(MatugenBrowserThemesTest, AppliesAndRestoresOnlyManagedStylesheets) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const std::filesystem::path home(dir.path().toStdString());
    const auto config = home / "config";
    const auto state = home / "state";
    const auto firefox = home / ".mozilla" / "firefox";
    const auto zen = home / ".zen";
    for (const auto& path : {config / "dms", state, firefox / "default" / "chrome", zen / "default" / "chrome"}) {
        std::filesystem::create_directories(path);
    }
    for (const auto& root : {firefox, zen}) {
        std::ofstream(root / "profiles.ini") << "[Profile0]\nIsRelative=1\nPath=default\n";
    }
    const auto foxColors = firefox / "default" / "chrome" / "theme-material-blue.css";
    const auto zenChrome = zen / "default" / "chrome" / "userChrome.css";
    std::ofstream(foxColors) << "original";
    std::ofstream(zenChrome) << "@charset \"utf-8\";\nuser CSS\n";
    std::ofstream(config / "dms" / "firefox.css") << "generated colors";
    std::ofstream(config / "dms" / "zen.css") << "generated Zen CSS";
    const auto read = [](const std::filesystem::path& file) {
        std::ifstream stream(file);
        return std::string(std::istreambuf_iterator<char>(stream), {});
    };

    EXPECT_TRUE(dms::matugen::syncGeckoThemes(home, state, config, false, true, true));
    ASSERT_TRUE(dms::matugen::syncGeckoThemes(home, state, config, true, true, true));
    EXPECT_EQ(read(foxColors), "generated colors");
    EXPECT_EQ(read(zenChrome), "@charset \"utf-8\";\n@import \"dms-zen.css\"; /* DMS */\nuser CSS\n");
    ASSERT_TRUE(dms::matugen::syncGeckoThemes(home, state, config, true, true, true));
    ASSERT_TRUE(dms::matugen::syncGeckoThemes(home, state, config, false, true, true));
    EXPECT_EQ(read(foxColors), "original");
    EXPECT_EQ(read(zenChrome), "@charset \"utf-8\";\nuser CSS\n");
    EXPECT_FALSE(std::filesystem::exists(zenChrome.parent_path() / "dms-zen.css"));
}

TEST(MatugenBrowserThemesTest, BrowserPolicyRejectsInvalidArgumentsBeforeSystemWrites) {
    std::string error;
    EXPECT_FALSE(dms::matugen::runBrowserPolicyCommand({"set", "aabbcc", "../unsupported"}, &error));
    EXPECT_EQ(error, "unknown browser policy target");
    EXPECT_FALSE(dms::matugen::runBrowserPolicyCommand({"set", "#bad;cmd", "chromium"}, &error));
    EXPECT_EQ(error, "invalid browser theme color");
}
