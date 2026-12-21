#include "apppicker/apppicker_manager.hpp"
#include "fcitx5/fcitx5_manager.hpp"
#include "ipc/ipc_server.hpp"
#include "ipc/json_codec.hpp"
#include "notifyactions/notifyactions_manager.hpp"
#include "thememode/thememode_manager.hpp"
#include "wallpaper/wallpaper_manager.hpp"
#include "wellbeing/wellbeing_manager.hpp"

#include <QDir>
#include <QFile>
#include <QLocalSocket>
#include <QTemporaryDir>
#include <QTest>
#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

namespace {

void writeEmptyFile(const QString& path) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    ASSERT_TRUE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
}

class FakeNotifyClient final : public dms::notifyactions::INotificationClient {
public:
    uint32_t nextId = 10;
    dms::notifyactions::NotificationRequest lastReq;

    uint32_t send(const dms::notifyactions::NotificationRequest& req, std::string*) override {
        lastReq = req;
        return ++nextId;
    }
};

class FakeFcitx5Client final : public dms::fcitx5::IFcitx5Client {
public:
    std::string curIm = "keyboard-us";
    std::string curGroup = "Default";
    std::vector<std::string> groups = {"Default", "Code"};
    dms::fcitx5::GroupInfo defaultGroup{
        .name = "Default",
        .defaultLayout = "us",
        .items = {{"keyboard-us", ""}, {"rime", "us"}},
    };
    std::string switchedTo;
    std::string removedGroup;

    bool currentIM(std::string& nameOut, std::string*) override {
        nameOut = curIm;
        return true;
    }
    bool setCurrentIM(const std::string& name, std::string*) override {
        curIm = name;
        return true;
    }
    bool getGroups(std::vector<std::string>& groupsOut, std::string& currentOut, std::string*) override {
        groupsOut = groups;
        currentOut = curGroup;
        return true;
    }
    bool getGroup(const std::string&, dms::fcitx5::GroupInfo& out, std::string*) override {
        out = defaultGroup;
        return true;
    }
    bool setGroup(const dms::fcitx5::GroupInfo& info, std::string*) override {
        defaultGroup = info;
        return true;
    }
    bool addGroup(const std::string& name, std::string*) override {
        groups.push_back(name);
        return true;
    }
    bool removeGroup(const std::string& name, std::string*) override {
        removedGroup = name;
        return true;
    }
    bool switchGroup(const std::string& name, std::string*) override {
        switchedTo = name;
        return true;
    }
    bool availableIMs(std::vector<dms::fcitx5::InputMethod>& out, std::string*) override {
        dms::fcitx5::InputMethod im;
        im.uniqueName = "rime";
        im.name = "Rime";
        im.configurable = true;
        out = {std::move(im)};
        return true;
    }
    bool getAddons(std::vector<dms::fcitx5::Addon>& out, std::string*) override {
        dms::fcitx5::Addon a;
        a.uniqueName = "clipboard";
        a.name = "Clipboard";
        a.enabled = true;
        out = {std::move(a)};
        return true;
    }
    bool setAddonEnabled(const std::string&, bool, std::string*) override { return true; }
};

TEST(AppPickerAndNotifyTest, BroadcastsBrowserOpenAndInvokesNotifyAction) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const std::string sockPath = (dir.path() + "/ap_notify.sock").toStdString();

    dms::ipc::IpcServer server;
    dms::apppicker::AppPickerManager picker;
    picker.registerIpc(server);

    auto fakeNotify = std::make_unique<FakeNotifyClient>();
    FakeNotifyClient* rawNotify = fakeNotify.get();
    std::string launchedProg;
    std::vector<std::string> launchedArgs;
    dms::notifyactions::NotifyActionsManager notify(
        std::move(fakeNotify), [&](const std::string& prog, const std::vector<std::string>& args) {
            launchedProg = prog;
            launchedArgs = args;
        });
    notify.registerIpc(server);
    ASSERT_TRUE(server.listen(sockPath));

    QLocalSocket sub;
    sub.connectToServer(QString::fromStdString(sockPath));
    ASSERT_TRUE(sub.waitForConnected(2000));
    sub.write(R"({"method":"subscribe","params":{"services":["browser"]}})" "\n");
    sub.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return sub.canReadLine(); }, 2000));
    (void)sub.readLine();

    QLocalSocket rpc;
    rpc.connectToServer(QString::fromStdString(sockPath));
    ASSERT_TRUE(rpc.waitForConnected(2000));
    rpc.write(R"({"id":1,"method":"browser.open","params":{"url":"https://example.com","mimeType":"text/html; charset=utf-8"}})" "\n");
    rpc.flush();

    ASSERT_TRUE(QTest::qWaitFor([&]() { return sub.canReadLine() && rpc.canReadLine(); }, 2000));
    auto evDoc = dms::ipc::JsonDoc::parse(sub.readLine().toStdString());
    yyjson_val* res = yyjson_obj_get(evDoc.root(), "result");
    EXPECT_EQ(dms::ipc::json::getStr(res, "service"), "browser.open_requested");
    EXPECT_EQ(dms::ipc::json::getStr(yyjson_obj_get(res, "data"), "target"), "https://example.com");
    EXPECT_EQ(dms::ipc::json::getStr(yyjson_obj_get(res, "data"), "mimeType"), "text/html");
    (void)rpc.readLine();

    rpc.write(R"({"id":2,"method":"notify.send","params":{"summary":"Done","actionLabel":"Open","actionArgs":["ping"]}})" "\n");
    rpc.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return rpc.canReadLine(); }, 2000));
    auto nDoc = dms::ipc::JsonDoc::parse(rpc.readLine().toStdString());
    const int64_t nid = dms::ipc::json::getInt(yyjson_obj_get(nDoc.root(), "result"), "id").value_or(0);
    EXPECT_EQ(nid, 11);

    emit rawNotify->actionInvoked(11, QStringLiteral("default"));
    ASSERT_EQ(launchedArgs.size(), 1U);
    EXPECT_EQ(launchedArgs[0], "ping");
}

TEST(Fcitx5ManagerTest, RenamesGroupSafelyAndServesIpc) {
    auto fake = std::make_unique<FakeFcitx5Client>();
    FakeFcitx5Client* raw = fake.get();
    dms::fcitx5::Fcitx5Manager mgr(std::move(fake));

    std::string err;
    // Duplicate name rejected
    EXPECT_FALSE(mgr.renameGroup("Default", "Code", &err));
    // Rename active group switches to new name and removes old group
    ASSERT_TRUE(mgr.renameGroup("Default", "Main", &err));
    EXPECT_EQ(raw->switchedTo, "Main");
    EXPECT_EQ(raw->removedGroup, "Default");

    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const std::string sockPath = (dir.path() + "/fcitx5.sock").toStdString();
    dms::ipc::IpcServer server;
    mgr.registerIpc(server);
    ASSERT_TRUE(server.listen(sockPath));

    QLocalSocket client;
    client.connectToServer(QString::fromStdString(sockPath));
    ASSERT_TRUE(client.waitForConnected(2000));
    client.write(R"({"id":1,"method":"fcitx5.currentIM"})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto doc = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    EXPECT_EQ(dms::ipc::json::getStr(yyjson_obj_get(doc.root(), "result"), "name"), "keyboard-us");
    client.write(R"({"id":2,"method":"fcitx5.setAddonEnabled","params":{"name":"dbus","enabled":false}})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto rejected = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    EXPECT_TRUE(dms::ipc::json::getStr(rejected.root(), "error").has_value());
    client.write(R"({"id":3,"method":"fcitx5.getAddons"})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto addons = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    auto* addon = yyjson_arr_get(yyjson_obj_get(addons.root(), "result"), 0);
    EXPECT_EQ(dms::ipc::json::getBool(addon, "loaded"), true);

    client.write(R"({"id":4,"method":"fcitx5.setCurrentIM","params":{"name":"rime"}})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto switched = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    EXPECT_FALSE(dms::ipc::json::getStr(switched.root(), "error").has_value());
    EXPECT_EQ(raw->curIm, "rime");
}

TEST(WellbeingThemeWallpaperTest, TracksCreditsLimitsThemeScheduleAndWallpaperScan) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());

    // 1. Wellbeing suspend-gap guard + monotonic seq + daily limit event
    int64_t fakeNow = 1794800000;
    dms::wellbeing::WellbeingManager wb((dir.path() + "/wb.db").toStdString(), [&]() { return fakeNow; });

    dms::ipc::IpcServer server;
    wb.registerIpc(server);
    const std::string sockPath = (dir.path() + "/batch3.sock").toStdString();

    wb.setState("firefox", true, 10);
    // Out-of-order seq=5 must be ignored
    wb.setState("ghostty", true, 5);
    fakeNow += 45;
    auto st = wb.getState();
    EXPECT_EQ(st.today.active, 45);
    EXPECT_EQ(st.today.apps["firefox"], 45);
    EXPECT_EQ(st.today.apps.count("ghostty"), 0U);

    // Gap > 120s (simulate system suspend) must NOT be credited
    fakeNow += 300;
    st = wb.getState();
    EXPECT_EQ(st.today.active, 45);

    // 2. ThemeMode evaluation across normal and midnight-wrap schedules
    EXPECT_TRUE(dms::thememode::ThemeModeManager::evaluateIsLightAtMinutes(12 * 60, 7 * 60, 19 * 60));
    EXPECT_FALSE(dms::thememode::ThemeModeManager::evaluateIsLightAtMinutes(22 * 60, 7 * 60, 19 * 60));
    EXPECT_TRUE(dms::thememode::ThemeModeManager::evaluateIsLightAtMinutes(1 * 60, 22 * 60, 6 * 60));

    // 3. Wallpaper scanning skips hidden dot-dirs and filters extensions
    const QString wpRoot = dir.path() + "/wallpapers";
    writeEmptyFile(wpRoot + "/a.jpg");
    writeEmptyFile(wpRoot + "/sub/b.PNG");
    writeEmptyFile(wpRoot + "/.hidden/secret.jpg");
    writeEmptyFile(wpRoot + "/notes.txt");

    const auto lib = dms::wallpaper::WallpaperManager::listWallpapers(
        {{wpRoot.toStdString(), true}, {(dir.path() + "/missing").toStdString(), false}},
        {".jpg", "png"});
    ASSERT_EQ(lib.items.size(), 2U);
    ASSERT_EQ(lib.missing.size(), 1U);
    EXPECT_EQ(dms::wallpaper::WallpaperManager::folderOf(
                  (wpRoot + "/sub/b.PNG").toStdString(), {{wpRoot.toStdString(), true}}),
              wpRoot.toStdString());

    dms::thememode::ThemeModeManager tm;
    tm.registerIpc(server);
    dms::wallpaper::WallpaperManager wp;
    wp.registerIpc(server);
    ASSERT_TRUE(server.listen(sockPath));

    QLocalSocket client;
    client.connectToServer(QString::fromStdString(sockPath));
    ASSERT_TRUE(client.waitForConnected(2000));
    client.write(R"({"id":1,"method":"wellbeing.getState"})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto wbDoc = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    EXPECT_EQ(dms::ipc::json::getInt(yyjson_obj_get(yyjson_obj_get(wbDoc.root(), "result"), "today"), "active"), 45);
}

}  // namespace

TEST(Fcitx5ManagerTest, OwnerChangesPreserveGraceAndPublishRunningCapability) {
    dms::ipc::IpcServer server;
    dms::fcitx5::Fcitx5Manager mgr(std::make_unique<FakeFcitx5Client>());
    mgr.registerIpc(server);
    auto running = [&] {
        const auto caps = server.serverInfo().capabilities;
        return std::count(caps.begin(), caps.end(), "fcitx5.running");
    };
    EXPECT_EQ(running(), 0);
    ASSERT_TRUE(QMetaObject::invokeMethod(&mgr, "updateOwner", Q_ARG(QString, QStringLiteral(":1.1"))));
    EXPECT_EQ(running(), 1);
    ASSERT_TRUE(QMetaObject::invokeMethod(&mgr, "updateOwner", Q_ARG(QString, QString())));
    EXPECT_EQ(running(), 1);
    ASSERT_TRUE(QMetaObject::invokeMethod(&mgr, "updateOwner", Q_ARG(QString, QStringLiteral(":1.2"))));
    ASSERT_TRUE(QMetaObject::invokeMethod(&mgr, "expireOwnerLoss"));
    EXPECT_EQ(running(), 1);
    ASSERT_TRUE(QMetaObject::invokeMethod(&mgr, "updateOwner", Q_ARG(QString, QString())));
    ASSERT_TRUE(QMetaObject::invokeMethod(&mgr, "expireOwnerLoss"));
    EXPECT_EQ(running(), 0);
}
