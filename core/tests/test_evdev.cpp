#include "evdev/evdev_manager.hpp"
#include "ipc/ipc_server.hpp"
#include "ipc/json_codec.hpp"

#include <QLocalSocket>
#include <QTemporaryDir>
#include <QTest>
#include <gtest/gtest.h>
#include <linux/input-event-codes.h>

#include <string>
#include <vector>

namespace {

TEST(EvdevTest, KeyboardNameHeuristicMatchesGo) {
    EXPECT_TRUE(dms::evdev::EvdevManager::isKeyboardName("AT Translated Set 2 keyboard"));
    EXPECT_TRUE(dms::evdev::EvdevManager::isKeyboardName("USB KBD"));
    EXPECT_TRUE(dms::evdev::EvdevManager::isKeyboardName("Input Key Matrix"));
    EXPECT_FALSE(dms::evdev::EvdevManager::isKeyboardName("Logitech USB Optical Mouse"));
    EXPECT_FALSE(dms::evdev::EvdevManager::isKeyboardName("SynPS/2 Synaptics TouchPad"));
}

TEST(EvdevTest, InputEventsUpdateStateAndPushToSubscribers) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const std::string emptyInputDir = (dir.path() + "/empty_input").toStdString();
    const std::string sockPath = (dir.path() + "/evdev.sock").toStdString();

    dms::evdev::EvdevManager mgr(emptyInputDir, false);
    dms::ipc::IpcServer server;
    mgr.registerIpc(server);
    ASSERT_TRUE(server.listen(sockPath));

    QLocalSocket sub;
    sub.connectToServer(QString::fromStdString(sockPath));
    ASSERT_TRUE(sub.waitForConnected(2000));
    sub.write(R"({"method":"subscribe","params":{"services":["evdev"]}})" "\n");
    sub.flush();

    std::vector<std::string> initial;
    ASSERT_TRUE(QTest::qWaitFor([&]() {
        while (sub.canReadLine()) {
            initial.push_back(sub.readLine().toStdString());
        }
        return initial.size() >= 2;
    }, 2000));

    // LED_CAPSL = 1 -> capsLock: true
    mgr.handleInputEvent(EV_LED, LED_CAPSL, 1);
    ASSERT_TRUE(QTest::qWaitFor([&]() { return sub.canReadLine(); }, 2000));
    {
        auto doc = dms::ipc::JsonDoc::parse(sub.readLine().toStdString());
        yyjson_val* data = yyjson_obj_get(yyjson_obj_get(doc.root(), "result"), "data");
        EXPECT_EQ(dms::ipc::json::getBool(data, "capsLock"), true);
        EXPECT_EQ(dms::ipc::json::getBool(data, "numLock"), false);
    }

    // Key release (value=0) must NOT toggle state; key press (value=1) toggles NumLock
    mgr.handleInputEvent(EV_KEY, KEY_NUMLOCK, 0);
    EXPECT_FALSE(mgr.getState().numLock);

    mgr.handleInputEvent(EV_KEY, KEY_NUMLOCK, 1);
    ASSERT_TRUE(QTest::qWaitFor([&]() { return sub.canReadLine(); }, 2000));
    {
        auto doc = dms::ipc::JsonDoc::parse(sub.readLine().toStdString());
        yyjson_val* data = yyjson_obj_get(yyjson_obj_get(doc.root(), "result"), "data");
        EXPECT_EQ(dms::ipc::json::getBool(data, "capsLock"), true);
        EXPECT_EQ(dms::ipc::json::getBool(data, "numLock"), true);
    }

    // Request/response evdev.getState reflects current state
    QLocalSocket rpc;
    rpc.connectToServer(QString::fromStdString(sockPath));
    ASSERT_TRUE(rpc.waitForConnected(2000));
    rpc.write(R"({"id":99,"method":"evdev.getState"})" "\n");
    rpc.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return rpc.canReadLine(); }, 2000));
    auto stateDoc = dms::ipc::JsonDoc::parse(rpc.readLine().toStdString());
    yyjson_val* res = yyjson_obj_get(stateDoc.root(), "result");
    EXPECT_EQ(dms::ipc::json::getBool(res, "capsLock"), true);
    EXPECT_EQ(dms::ipc::json::getBool(res, "numLock"), true);
}

}  // namespace
