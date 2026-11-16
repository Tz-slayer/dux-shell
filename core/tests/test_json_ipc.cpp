#include "ipc/ipc_router.hpp"
#include "ipc/ipc_server.hpp"
#include "ipc/json_codec.hpp"

#include <QCoreApplication>
#include <QLocalSocket>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

namespace {

std::string sendAndReadLine(QLocalSocket& sock, const std::string& reqJson) {
    sock.write(reqJson.data(), static_cast<qint64>(reqJson.size()));
    sock.write("\n", 1);
    sock.flush();

    EXPECT_TRUE(QTest::qWaitFor([&]() { return sock.canReadLine(); }, 2000));
    return sock.readLine().toStdString();
}

TEST(IpcRouterTest, ExactAndLongestPrefixMatch) {
    dms::ipc::IpcRouter router;
    std::string hit;

    router.handlePrefix("", [&](dms::ipc::ConnWriter& w, const dms::ipc::Request& r) {
        hit = "fallback";
        w.respondSuccess(r.id);
    });
    router.handlePrefix("brightness.", [&](dms::ipc::ConnWriter& w, const dms::ipc::Request& r) {
        hit = "prefix:brightness";
        w.respondSuccess(r.id);
    });
    router.handle("brightness.getState", [&](dms::ipc::ConnWriter& w, const dms::ipc::Request& r) {
        hit = "exact:brightness.getState";
        w.respondSuccess(r.id);
    });

    struct CaptureWriter final : dms::ipc::ConnWriter {
        std::string last;
        bool writeRawLine(std::string_view line) override {
            last.assign(line);
            return true;
        }
        bool isOpen() const override { return true; }
    } writer;

    router.dispatch(writer, dms::ipc::Request{int64_t{1}, "brightness.getState", nullptr});
    EXPECT_EQ(hit, "exact:brightness.getState");

    router.dispatch(writer, dms::ipc::Request{int64_t{2}, "brightness.setBrightness", nullptr});
    EXPECT_EQ(hit, "prefix:brightness");

    router.dispatch(writer, dms::ipc::Request{int64_t{3}, "unknown.op", nullptr});
    EXPECT_EQ(hit, "fallback");
}

TEST(IpcServerTest, PingServerInfoShellReadyAndErrors) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const std::string sockPath = (dir.path() + "/test.sock").toStdString();

    dms::ipc::IpcServer server(dms::ipc::IpcServer::Config{.cliVersion = "test-1.0"});
    server.setCapabilities({"dgop", "brightness"});
    ASSERT_TRUE(server.listen(sockPath));

    QSignalSpy readySpy(&server, &dms::ipc::IpcServer::shellReadyReceived);

    QLocalSocket client;
    client.connectToServer(QString::fromStdString(sockPath));
    ASSERT_TRUE(client.waitForConnected(2000));

    // ping preserves numeric 64-bit id like Date.now() in DMSService.qml
    const std::string pingResp = sendAndReadLine(client, R"({"id":1794800000123,"method":"ping"})");
    auto pingDoc = dms::ipc::JsonDoc::parse(pingResp);
    ASSERT_TRUE(pingDoc.valid());
    EXPECT_EQ(dms::ipc::json::getInt(pingDoc.root(), "id"), 1794800000123LL);
    EXPECT_EQ(dms::ipc::json::getStr(pingDoc.root(), "result"), "pong");

    // getServerInfo matches APIVersion=41 and sorted capabilities
    const std::string infoResp = sendAndReadLine(client, R"({"id":"info-1","method":"getServerInfo"})");
    auto infoDoc = dms::ipc::JsonDoc::parse(infoResp);
    ASSERT_TRUE(infoDoc.valid());
    EXPECT_EQ(dms::ipc::json::getStr(infoDoc.root(), "id"), "info-1");
    yyjson_val* res = yyjson_obj_get(infoDoc.root(), "result");
    ASSERT_NE(res, nullptr);
    EXPECT_EQ(dms::ipc::json::getInt(res, "apiVersion"), dms::ipc::kApiVersion);
    EXPECT_EQ(dms::ipc::json::getStr(res, "cliVersion"), "test-1.0");

    // shell.ready rejects invalid pid and accepts valid pid
    const std::string badReady = sendAndReadLine(client, R"({"id":2,"method":"shell.ready","params":{"pid":0}})");
    auto badDoc = dms::ipc::JsonDoc::parse(badReady);
    ASSERT_TRUE(badDoc.valid());
    EXPECT_EQ(dms::ipc::json::getStr(badDoc.root(), "error"), "invalid shell pid");
    EXPECT_EQ(readySpy.count(), 0);

    const std::string okReady = sendAndReadLine(client, R"({"id":3,"method":"shell.ready","params":{"pid":4242}})");
    auto okDoc = dms::ipc::JsonDoc::parse(okReady);
    ASSERT_TRUE(okDoc.valid());
    EXPECT_EQ(readySpy.count(), 1);
    EXPECT_EQ(readySpy.takeFirst().at(0).toUInt(), 4242U);

    // unknown method returns error
    const std::string unknownResp = sendAndReadLine(client, R"({"id":4,"method":"nope.foo"})");
    auto unknownDoc = dms::ipc::JsonDoc::parse(unknownResp);
    ASSERT_TRUE(unknownDoc.valid());
    EXPECT_EQ(dms::ipc::json::getStr(unknownDoc.root(), "error"), "unknown method: nope.foo");
}

TEST(IpcServerTest, SubscriptionFilteringSnapshotFanoutAndCleanup) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const std::string sockPath = (dir.path() + "/sub.sock").toStdString();

    dms::ipc::IpcServer server;
    server.setCapabilities({"brightness", "evdev"});

    size_t brightnessSubs = 0;
    server.setSubscriptionLifecycleCallback([&](std::string_view svc, size_t count) {
        if (svc == "brightness") {
            brightnessSubs = count;
        }
    });

    server.registerSubscriptionService("brightness", [](dms::ipc::JsonMutDoc& doc) {
        yyjson_mut_val* obj = doc.newObj();
        doc.addInt(obj, "count", 1);
        return obj;
    });
    server.registerSubscriptionService("evdev", [](dms::ipc::JsonMutDoc& doc) {
        yyjson_mut_val* obj = doc.newObj();
        doc.addBool(obj, "capsLock", false);
        return obj;
    });

    ASSERT_TRUE(server.listen(sockPath));

    QLocalSocket subBrightnessOnly;
    subBrightnessOnly.connectToServer(QString::fromStdString(sockPath));
    ASSERT_TRUE(subBrightnessOnly.waitForConnected(2000));

    subBrightnessOnly.write(R"({"method":"subscribe","params":{"services":["brightness"]}})" "\n");
    subBrightnessOnly.flush();

    // Expect initial "server" event + initial "brightness" snapshot (not "evdev")
    std::vector<std::string> lines;
    ASSERT_TRUE(QTest::qWaitFor([&]() {
        while (subBrightnessOnly.canReadLine()) {
            lines.push_back(subBrightnessOnly.readLine().toStdString());
        }
        return lines.size() >= 2;
    }, 2000));
    ASSERT_EQ(lines.size(), 2U);
    EXPECT_EQ(brightnessSubs, 1U);

    auto ev0 = dms::ipc::JsonDoc::parse(lines[0]);
    auto ev1 = dms::ipc::JsonDoc::parse(lines[1]);
    EXPECT_EQ(dms::ipc::json::getStr(yyjson_obj_get(ev0.root(), "result"), "service"), "server");
    EXPECT_EQ(dms::ipc::json::getStr(yyjson_obj_get(ev1.root(), "result"), "service"), "brightness");

    // Prefix match: publishing "brightness.update" must reach subscriber of "brightness",
    // whereas publishing "evdev" must NOT.
    server.publishEvent("evdev", [](dms::ipc::JsonMutDoc& doc) {
        yyjson_mut_val* obj = doc.newObj();
        doc.addBool(obj, "capsLock", true);
        return obj;
    });
    server.publishEvent("brightness.update", [](dms::ipc::JsonMutDoc& doc) {
        yyjson_mut_val* obj = doc.newObj();
        doc.addInt(obj, "percent", 77);
        return obj;
    });

    ASSERT_TRUE(QTest::qWaitFor([&]() { return subBrightnessOnly.canReadLine(); }, 2000));
    const std::string pushed = subBrightnessOnly.readLine().toStdString();
    auto pushedDoc = dms::ipc::JsonDoc::parse(pushed);
    yyjson_val* res = yyjson_obj_get(pushedDoc.root(), "result");
    EXPECT_EQ(dms::ipc::json::getStr(res, "service"), "brightness.update");
    EXPECT_EQ(dms::ipc::json::getInt(yyjson_obj_get(res, "data"), "percent"), 77);

    // Disconnecting drops subscriber count back to 0 cleanly
    subBrightnessOnly.disconnectFromServer();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return brightnessSubs == 0; }, 2000));
    EXPECT_EQ(server.subscriberCount(), 0U);
}

TEST(IpcServerTest, OversizedUnframedLineIsRejected) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const std::string sockPath = (dir.path() + "/limit.sock").toStdString();

    dms::ipc::IpcServer server(dms::ipc::IpcServer::Config{.maxLineBytes = 128});
    ASSERT_TRUE(server.listen(sockPath));

    QLocalSocket client;
    client.connectToServer(QString::fromStdString(sockPath));
    ASSERT_TRUE(client.waitForConnected(2000));

    std::string giant(256, 'a');
    client.write(giant.data(), static_cast<qint64>(giant.size()));
    client.flush();

    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    const std::string errLine = client.readLine().toStdString();
    auto doc = dms::ipc::JsonDoc::parse(errLine);
    EXPECT_EQ(dms::ipc::json::getStr(doc.root(), "error"), "request line too large");
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.state() == QLocalSocket::UnconnectedState; }, 2000));
}

}  // namespace
