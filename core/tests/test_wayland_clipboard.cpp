#include "clipboard/clipboard_manager.hpp"
#include "ipc/ipc_server.hpp"
#include "ipc/json_codec.hpp"
#include "wayland/gamma_manager.hpp"
#include "wlroutput/wlroutput_manager.hpp"

#include <QLocalSocket>
#include <QTemporaryDir>
#include <QTest>
#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

TEST(WaylandGammaTest, KelvinRampAndTableScaling) {
    double r = 0, g = 0, b = 0;
    dms::wayland::GammaManager::kelvinToRgb(3500, r, g, b);
    EXPECT_DOUBLE_EQ(r, 1.0);
    EXPECT_GT(g, b);

    dms::wayland::GammaManager::kelvinToRgb(6500, r, g, b);
    EXPECT_GT(r, 0.95);
    EXPECT_GT(g, 0.95);
    EXPECT_GT(b, 0.95);

    std::vector<uint16_t> lut(256 * 3, 0);
    dms::wayland::GammaManager::fillGammaTable(lut.data(), 256, 4500, 1.0);
    EXPECT_EQ(lut[0], 0);
    EXPECT_EQ(lut[255], 65535);
    // Warm temperature attenuates blue peak below red peak
    EXPECT_LT(lut[256 * 2 + 255], lut[255]);
}

TEST(WlrOutputTest, ParseHeadsValidationAndStateSerialization) {
    auto doc = dms::ipc::JsonDoc::parse(
        R"([{"name":"DP-1","enabled":true,"modeId":7,"position":{"x":1920,"y":0},"scale":1.5,"transform":0}])");
    ASSERT_TRUE(doc.valid());
    std::vector<dms::wlroutput::HeadConfig> heads;
    std::string err;
    ASSERT_TRUE(dms::wlroutput::WlrOutputManager::parseHeadsJson(doc.root(), heads, &err));
    ASSERT_EQ(heads.size(), 1U);
    EXPECT_EQ(heads[0].name, "DP-1");
    EXPECT_EQ(heads[0].modeId, 7U);
    ASSERT_TRUE(heads[0].position.has_value());
    EXPECT_EQ(heads[0].position->first, 1920);
    EXPECT_DOUBLE_EQ(*heads[0].scale, 1.5);

    dms::wlroutput::State st;
    st.serial = 42;
    dms::wlroutput::Output out;
    out.name = "DP-1";
    out.id = 1;
    out.enabled = true;
    st.outputs.push_back(out);

    dms::ipc::JsonMutDoc mdoc;
    yyjson_mut_val* root = mdoc.setRootObj();
    dms::wlroutput::WlrOutputManager::serializeState(mdoc, root, st);
    const std::string json = mdoc.toNdjson();
    auto parsed = dms::ipc::JsonDoc::parse(json);
    ASSERT_TRUE(parsed.valid());
    EXPECT_EQ(dms::ipc::json::getInt(parsed.root(), "serial"), 42);
}

TEST(ClipboardManagerTest, SqliteWalPersistenceDedupPinSearchAndIpc) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const std::string cfgPath = (dir.path() + "/clsettings.json").toStdString();
    const std::string dbPath = (dir.path() + "/clipboard.db").toStdString();

    {
        dms::clipboard::ClipboardManager mgr(nullptr, cfgPath, dbPath);
        dms::clipboard::Config cfg = mgr.getConfig();
        cfg.maxHistory = 2;
        std::string err;
        ASSERT_TRUE(mgr.setConfig(cfg, &err));

        auto e1 = mgr.storeEntry("first item", "text/plain;charset=utf-8");
        auto e2 = mgr.storeEntry("second 100% match", "text/plain;charset=utf-8");
        auto e3 = mgr.storeEntry("third item", "text/plain;charset=utf-8");
        ASSERT_TRUE(e1.has_value());
        ASSERT_TRUE(e2.has_value());
        ASSERT_TRUE(e3.has_value());

        // Pin e2, then push e4 -> maxHistory=2 prunes oldest unpinned while keeping e2!
        ASSERT_TRUE(mgr.pinEntry(e2->id, &err));
        auto e4 = mgr.storeEntry("fourth item", "text/plain;charset=utf-8");
        ASSERT_TRUE(e4.has_value());

        // Duplicate store bumps timestamp without creating duplicate row
        const int beforeCount = mgr.getState().historyCount;
        auto dup = mgr.storeEntry("fourth item", "text/plain;charset=utf-8");
        ASSERT_TRUE(dup.has_value());
        EXPECT_EQ(mgr.getState().historyCount, beforeCount);

        // Literal '%' search must match only the entry containing '%'
        dms::clipboard::SearchParams sp;
        sp.query = "100%";
        const auto sr = mgr.search(sp);
        ASSERT_EQ(sr.total, 1);
        EXPECT_EQ(sr.entries[0].id, e2->id);
    }

    // Reopen from disk to verify SQLite persistence + config reload + IPC
    dms::clipboard::ClipboardManager reopened(nullptr, cfgPath, dbPath);
    EXPECT_EQ(reopened.getConfig().maxHistory, 2);
    EXPECT_EQ(reopened.getPinnedCount(), 1);

    dms::ipc::IpcServer server;
    reopened.registerIpc(server);
    const std::string sockPath = (dir.path() + "/clip.sock").toStdString();
    ASSERT_TRUE(server.listen(sockPath));

    QLocalSocket client;
    client.connectToServer(QString::fromStdString(sockPath));
    ASSERT_TRUE(client.waitForConnected(2000));

    client.write(R"({"id":1,"method":"clipboard.store","params":{"text":"hello cpp"}})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto storeDoc = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    EXPECT_EQ(dms::ipc::json::getStr(yyjson_obj_get(storeDoc.root(), "result"), "preview"), "hello cpp");

    client.write(R"({"id":2,"method":"clipboard.getConfig"})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto cfgDoc = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    EXPECT_EQ(dms::ipc::json::getInt(yyjson_obj_get(cfgDoc.root(), "result"), "maxHistory"), 2);
}

}  // namespace
