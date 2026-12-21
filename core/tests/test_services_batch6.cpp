#include "dgop/low_prio_worker.hpp"
#include "dgop/proc_sampler.hpp"
#include "dgop/system_monitors.hpp"
#include "ipc/ipc_server.hpp"
#include "ipc/json_codec.hpp"
#include "lyrics/lyrics_manager.hpp"
#include "sysupdate/sysupdate_manager.hpp"

#include <QLocalSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>
#include <gtest/gtest.h>

#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

namespace fs = std::filesystem;

namespace {

dms::ipc::JsonDoc callIpc(QLocalSocket& client, const std::string& jsonLine) {
    client.write(jsonLine.data(), static_cast<qint64>(jsonLine.size()));
    client.write("\n", 1);
    client.flush();
    EXPECT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    const QByteArray line = client.readLine();
    return dms::ipc::JsonDoc::parse(std::string(line.constData(), static_cast<size_t>(line.size())));
}

class FakeLyricsFetcher final : public dms::lyrics::ILyricsFetcher {
public:
    int calls = 0;
    void fetch(const dms::lyrics::LyricsRequest& req, Callback done) override {
        ++calls;
        dms::lyrics::LyricsResult res;
        res.found = true;
        res.source = "lrclib";
        res.synced = dms::lyrics::LyricsManager::parseLrc("[00:01.50]Fetched " + req.title);
        res.attribution = {"LRCLIB", "https://lrclib.net", {}};
        done(std::move(res), {});
    }
};

class FakeSysupdateRunner final : public dms::sysupdate::ISysupdateRunner {
public:
    CheckCallback pendingCheck;
    UpgradeCallback pendingUpgrade;
    bool canceled = false;

    [[nodiscard]] std::vector<dms::sysupdate::BackendInfo> detectBackends() const override {
        return {{"pacman", "Pacman", "system", true, true}};
    }
    void runCheck(bool, CheckCallback done) override { pendingCheck = std::move(done); }
    void runUpgrade(const dms::sysupdate::UpgradeOptions&, LogCallback onLog, UpgradeCallback done) override {
        if (onLog) {
            onLog("upgrading linux-zen");
        }
        pendingUpgrade = std::move(done);
    }
    void cancel() override { canceled = true; }
};

TEST(LyricsManagerTest, LrcParsingSidecarAndCacheVsNetworkLookup) {
    const auto parsed = dms::lyrics::LyricsManager::parseLrc(
        "[ar:Artist]\n[00:10.00][00:45.250]Chorus line\n[00:02.50]First line\n");
    ASSERT_EQ(parsed.size(), 3U);
    EXPECT_DOUBLE_EQ(parsed[0].t, 2.5);
    EXPECT_EQ(parsed[0].x, "First line");
    EXPECT_DOUBLE_EQ(parsed[1].t, 10.0);
    EXPECT_DOUBLE_EQ(parsed[2].t, 45.25);

    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const fs::path root(dir.path().toStdString());
    const fs::path cacheDir = root / "cache";
    const fs::path song = root / "track.flac";
    const fs::path lrc = root / "track.lrc";
    {
        std::ofstream(song) << "audio";
        std::ofstream(lrc) << "[00:05.00]Sidecar line\n";
    }

    auto fetcher = std::make_unique<FakeLyricsFetcher>();
    FakeLyricsFetcher* rawFetcher = fetcher.get();
    dms::lyrics::LyricsManager lyrics(cacheDir.string(), std::move(fetcher));

    dms::ipc::IpcServer server;
    lyrics.registerIpc(server);
    const std::string sock = (root / "lyrics.sock").string();
    ASSERT_TRUE(server.listen(sock));

    QLocalSocket client;
    client.connectToServer(QString::fromStdString(sock));
    ASSERT_TRUE(client.waitForConnected(2000));

    // Sidecar .lrc resolves offline with zero fetcher calls
    const std::string sidecarReq = std::string(R"({"id":1,"method":"lyrics.get","params":{"title":"Track","fileUrl":")") +
                                   QUrl::fromLocalFile(QString::fromStdString(song.string())).toString().toStdString() +
                                   R"("}})";
    auto sResp = callIpc(client, sidecarReq);
    yyjson_val* sRes = yyjson_obj_get(sResp.root(), "result");
    EXPECT_EQ(dms::ipc::json::getBool(sRes, "found"), true);
    EXPECT_EQ(dms::ipc::json::getStr(sRes, "source"), "local");
    EXPECT_EQ(rawFetcher->calls, 0);

    // Offline cache miss returns found:false without calling network
    auto missResp = callIpc(client, R"({"id":2,"method":"lyrics.get","params":{"title":"UnknownSong","artist":"Singer","allowNetwork":false}})");
    EXPECT_EQ(dms::ipc::json::getBool(yyjson_obj_get(missResp.root(), "result"), "found"), false);
    EXPECT_EQ(rawFetcher->calls, 0);

    // Online lookup calls fetcher once and caches on disk
    auto netResp = callIpc(client, R"({"id":3,"method":"lyrics.get","params":{"title":"UnknownSong","artist":"Singer","allowNetwork":true}})");
    EXPECT_EQ(dms::ipc::json::getBool(yyjson_obj_get(netResp.root(), "result"), "found"), true);
    EXPECT_EQ(rawFetcher->calls, 1);

    auto cachedResp = callIpc(client, R"({"id":4,"method":"lyrics.get","params":{"title":"UnknownSong","artist":"Singer","allowNetwork":false}})");
    EXPECT_EQ(dms::ipc::json::getBool(yyjson_obj_get(cachedResp.root(), "result"), "found"), true);
    EXPECT_EQ(rawFetcher->calls, 1);
}

TEST(SysupdateManagerTest, OstreeIgnoresAnAlreadyStagedUpdate) {
    using Runner = dms::sysupdate::LinuxSysupdateRunner;
    const auto pending = Runner::parseOstreeStatus(R"({
        "deployments":[{"version":"41.1","booted":true}],
        "cached-update":{"version":"41.2","origin":"fedora"}
    })");
    ASSERT_TRUE(pending);
    ASSERT_EQ(pending->size(), 1U);
    EXPECT_EQ(pending->front().fromVersion, "41.1");
    EXPECT_EQ(pending->front().toVersion, "41.2");

    for (const auto* status : {
             R"({"deployments":[{"version":"41.1","booted":true},{"version":"41.2","staged":true}],"cached-update":{"version":"41.2"}})",
             R"({"deployments":[{"version":"41.1","booted":true}],"cached-update":{"version":"41.2","deployment":"checksum"}})"}) {
        const auto updates = Runner::parseOstreeStatus(status);
        ASSERT_TRUE(updates);
        EXPECT_TRUE(updates->empty());
    }
    EXPECT_FALSE(Runner::parseOstreeStatus("not JSON"));
}

TEST(SysupdateManagerTest, StateMachineParsersPersistenceAndIpc) {
    const auto pkgs = dms::sysupdate::LinuxSysupdateRunner::parseCheckupdatesOutput(
        "linux 6.12.1-1 -> 6.12.2-1\nmesa 24.3.0-1 -> 24.3.1-1\n");
    ASSERT_EQ(pkgs.size(), 2U);
    EXPECT_EQ(pkgs[0].name, "linux");
    EXPECT_EQ(pkgs[0].fromVersion, "6.12.1-1");
    EXPECT_EQ(pkgs[0].toVersion, "6.12.2-1");

    const auto fp = dms::sysupdate::LinuxSysupdateRunner::parseFlatpakOutput("org.mozilla.firefox\t133.0\n");
    ASSERT_EQ(fp.size(), 1U);
    EXPECT_EQ(fp[0].name, "org.mozilla.firefox");

    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const fs::path root(dir.path().toStdString());

    auto runner = std::make_unique<FakeSysupdateRunner>();
    FakeSysupdateRunner* rawRunner = runner.get();
    dms::sysupdate::SysupdateManager mgr("0.5.0-cpp", (root / "state").string(), std::move(runner));

    dms::ipc::IpcServer server;
    mgr.registerIpc(server);
    const std::string sock = (root / "sysup.sock").string();
    ASSERT_TRUE(server.listen(sock));

    QLocalSocket client;
    client.connectToServer(QString::fromStdString(sock));
    ASSERT_TRUE(client.waitForConnected(2000));

    auto r1 = callIpc(client, R"({"id":1,"method":"sysupdate.refresh","params":{"force":true}})");
    EXPECT_EQ(dms::ipc::json::getStr(yyjson_obj_get(r1.root(), "result"), "phase"), "refreshing");
    ASSERT_TRUE(rawRunner->pendingCheck);

    rawRunner->pendingCheck({{"zlib", "system", "pacman", "1.3-1", "1.3.1-1", 0}}, {});

    auto r2 = callIpc(client, R"({"id":2,"method":"sysupdate.getState"})");
    yyjson_val* res2 = yyjson_obj_get(r2.root(), "result");
    EXPECT_EQ(dms::ipc::json::getStr(res2, "phase"), "idle");
    EXPECT_EQ(dms::ipc::json::getInt(res2, "count"), 1);

    // Minimum interval clamp: 10s -> 300s
    auto r3 = callIpc(client, R"({"id":3,"method":"sysupdate.setInterval","params":{"seconds":10}})");
    EXPECT_EQ(dms::ipc::json::getInt(yyjson_obj_get(r3.root(), "result"), "intervalSeconds"), 300);

    // Cancel propagates to runner
    auto r4 = callIpc(client, R"({"id":4,"method":"sysupdate.cancel"})");
    EXPECT_TRUE(rawRunner->canceled);
    EXPECT_NE(yyjson_obj_get(r4.root(), "result"), nullptr);
}

TEST(DgopExtendedTest, ParsersAndAllLiveModulesViaIpc) {
    const auto nets = dms::dgop::SystemMonitors::parseProcNetDev(
        "Inter-|   Receive\n face |bytes    packets\n    lo: 100 1 0 0 0 0 0 0 100\neth0: 1024 10 0 0 0 0 0 0 2048\n");
    ASSERT_EQ(nets.size(), 1U);
    EXPECT_EQ(nets[0].interface, "eth0");
    EXPECT_EQ(nets[0].rx, 1024U);
    EXPECT_EQ(nets[0].tx, 2048U);

    const auto disks = dms::dgop::SystemMonitors::parseProcDiskstats(
        "   7 0 loop0 0 0 0 0 0 0 0\n 259 0 nvme0n1 10 0 400 1 5 0 200 1 0 1 1\n");
    ASSERT_EQ(disks.size(), 1U);
    EXPECT_EQ(disks[0].device, "nvme0n1");
    EXPECT_EQ(disks[0].read, 400U);
    EXPECT_EQ(disks[0].write, 200U);

    EXPECT_EQ(dms::dgop::SystemMonitors::formatSizeHuman(2ULL * 1024 * 1024 * 1024), "2.0G");

    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const std::string sock = (dir.path() + "/dgop.sock").toStdString();

    dms::ipc::IpcServer server;
    dms::dgop::LowPrioWorker worker;
    dms::dgop::ProcSampler sampler;
    sampler.registerRoutes(server.router(), worker);
    ASSERT_TRUE(server.listen(sock));

    QLocalSocket client;
    client.connectToServer(QString::fromStdString(sock));
    ASSERT_TRUE(client.waitForConnected(2000));

    auto hw = callIpc(client, R"({"id":1,"method":"dgop.hardware"})");
    yyjson_val* hwRes = yyjson_obj_get(hw.root(), "result");
    EXPECT_FALSE(dms::ipc::json::getStr(hwRes, "kernel").value_or("").empty());

    const std::string procReq =
        std::string(R"({"id":2,"method":"dgop.process","params":{"pid":)") + std::to_string(::getpid()) + R"(}})";
    auto proc = callIpc(client, procReq);
    EXPECT_EQ(dms::ipc::json::getInt(yyjson_obj_get(proc.root(), "result"), "pid"), ::getpid());

    auto meta = callIpc(
        client,
        R"({"id":3,"method":"dgop.meta","params":{"modules":["cpu","memory","network","disk","diskmounts","system","processes"],"limit":5}})");
    yyjson_val* metaRes = yyjson_obj_get(meta.root(), "result");
    ASSERT_NE(metaRes, nullptr);
    EXPECT_NE(yyjson_obj_get(metaRes, "cpu"), nullptr);
    EXPECT_NE(yyjson_obj_get(metaRes, "memory"), nullptr);
    EXPECT_NE(yyjson_obj_get(metaRes, "network"), nullptr);
    EXPECT_NE(yyjson_obj_get(metaRes, "disk"), nullptr);
    EXPECT_NE(yyjson_obj_get(metaRes, "diskmounts"), nullptr);
    EXPECT_NE(yyjson_obj_get(metaRes, "system"), nullptr);
    yyjson_val* procs = yyjson_obj_get(metaRes, "processes");
    ASSERT_NE(procs, nullptr);
    EXPECT_GT(yyjson_arr_size(procs), 0U);
    EXPECT_LE(yyjson_arr_size(procs), 5U);
}

}  // namespace
