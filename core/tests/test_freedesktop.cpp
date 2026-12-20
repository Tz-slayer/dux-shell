#include "freedesktop/freedesktop_manager.hpp"
#include "ipc/ipc_server.hpp"
#include "ipc/json_codec.hpp"

#include <QLocalSocket>
#include <QTemporaryDir>
#include <QTest>
#include <gtest/gtest.h>

#include <memory>
#include <string>

namespace {

class FakeFreedeskBackend final : public dms::freedesktop::IFreedeskBackend {
public:
    std::string realName = "Test User";
    uint32_t colorScheme = 1;
    bool iconWriteSucceeds = true;

    dms::freedesktop::AccountsState fetchAccountsState(uint64_t uid) override {
        dms::freedesktop::AccountsState st;
        st.available = true;
        st.userPath = "/org/freedesktop/Accounts/User1000";
        st.realName = realName;
        st.userName = "tz";
        st.uid = uid;
        return st;
    }
    dms::freedesktop::SettingsState fetchSettingsState() override {
        return dms::freedesktop::SettingsState{.available = true, .colorScheme = colorScheme};
    }
    std::optional<std::string> getUserIconFile(const std::string& username) override {
        if (username == "tz") {
            return "/var/lib/AccountsService/icons/tz";
        }
        return std::nullopt;
    }
    bool setIconFile(const std::string&, std::string*) override { return true; }
    bool setRealName(const std::string& name, std::string*) override {
        realName = name;
        emit accountsChanged();
        return true;
    }
    bool setEmail(const std::string&, std::string*) override { return true; }
    bool setLanguage(const std::string&, std::string*) override { return true; }
    bool setLocation(const std::string&, std::string*) override { return true; }
    bool setIconTheme(const std::string&, std::string* error) override {
        if (!iconWriteSucceeds && error) *error = "write failed";
        return iconWriteSucceeds;
    }
};

TEST(FreedesktopTest, ScreensaverAudioFilterAndPeerCleanup) {
    auto backend = std::make_unique<FakeFreedeskBackend>();
    dms::freedesktop::FreedeskManager mgr(std::move(backend), /*registerScreensaverDbus=*/false);

    // Empty appName or reason fails
    std::string err;
    EXPECT_EQ(mgr.inhibitScreensaver("", "playing video", ":1.10", &err), 0U);
    EXPECT_FALSE(err.empty());

    // Audio-only inhibit is ignored (cookie 0, no error, inhibited stays false)
    err.clear();
    EXPECT_EQ(mgr.inhibitScreensaver("spotify", "Playing audio", ":1.11", &err), 0U);
    EXPECT_TRUE(err.empty());
    EXPECT_FALSE(mgr.getScreensaverState().inhibited);

    // Video inhibit registers inhibitor and strips path prefix from appName
    const uint32_t cookie = mgr.inhibitScreensaver("/usr/bin/mpv", "Playing video", ":1.12", &err);
    EXPECT_GT(cookie, 0U);
    auto ss = mgr.getScreensaverState();
    ASSERT_TRUE(ss.inhibited);
    ASSERT_EQ(ss.inhibitors.size(), 1U);
    EXPECT_EQ(ss.inhibitors[0].appName, "mpv");

    // Peer disconnect cleans up inhibitor
    mgr.removeInhibitorsForPeer(":1.12");
    ss = mgr.getScreensaverState();
    EXPECT_FALSE(ss.inhibited);
    EXPECT_TRUE(ss.inhibitors.empty());
}

TEST(FreedesktopTest, PortalColorSchemeAndIpcSubscription) {
    auto backend = std::make_unique<FakeFreedeskBackend>();
    FakeFreedeskBackend* raw = backend.get();
    dms::freedesktop::FreedeskManager mgr(std::move(backend), false);

    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const std::string sockPath = (dir.path() + "/fd.sock").toStdString();

    dms::ipc::IpcServer server;
    mgr.registerIpc(server);
    ASSERT_TRUE(server.listen(sockPath));

    QLocalSocket sub;
    sub.connectToServer(QString::fromStdString(sockPath));
    ASSERT_TRUE(sub.waitForConnected(2000));
    sub.write(R"({"method":"subscribe","params":{"services":["freedesktop"]}})" "\n");
    sub.flush();

    std::vector<std::string> initial;
    ASSERT_TRUE(QTest::qWaitFor([&]() {
        while (sub.canReadLine()) {
            initial.push_back(sub.readLine().toStdString());
        }
        return initial.size() >= 2;
    }, 2000));

    emit raw->colorSchemeChanged(2);
    ASSERT_TRUE(QTest::qWaitFor([&]() { return sub.canReadLine(); }, 2000));
    auto doc = dms::ipc::JsonDoc::parse(sub.readLine().toStdString());
    yyjson_val* data = yyjson_obj_get(yyjson_obj_get(doc.root(), "result"), "data");
    EXPECT_EQ(dms::ipc::json::getInt(yyjson_obj_get(data, "settings"), "colorScheme"), 2);

    // PortalService relies on {success: true, value: "..."} for accounts.getUserIconFile and {"iconTheme": "..."}
    sub.write(R"({"id":10,"method":"freedesktop.accounts.getUserIconFile","params":{"username":"tz"}})" "\n");
    sub.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return sub.canReadLine(); }, 2000));
    auto iconDoc = dms::ipc::JsonDoc::parse(sub.readLine().toStdString());
    yyjson_val* iconRes = yyjson_obj_get(iconDoc.root(), "result");
    EXPECT_EQ(dms::ipc::json::getBool(iconRes, "success"), true);
    EXPECT_EQ(dms::ipc::json::getStr(iconRes, "value"), "/var/lib/AccountsService/icons/tz");

    sub.write(R"({"id":11,"method":"freedesktop.settings.setIconTheme","params":{"iconTheme":"Papirus"}})" "\n");
    sub.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return sub.canReadLine(); }, 2000));
    auto themeDoc = dms::ipc::JsonDoc::parse(sub.readLine().toStdString());
    EXPECT_EQ(dms::ipc::json::getBool(yyjson_obj_get(themeDoc.root(), "result"), "success"), true);
}

}  // namespace

TEST(FreedesktopTest, PublishesExternalIconThemeChangesWithRevision) {
    auto backend = std::make_unique<FakeFreedeskBackend>();
    auto* raw = backend.get();
    dms::freedesktop::FreedeskManager mgr(std::move(backend), false);
    emit raw->iconThemeChanged(QStringLiteral("Papirus"));
    EXPECT_EQ(mgr.getState().settings.iconTheme, "Papirus");
    EXPECT_EQ(mgr.getState().settings.iconThemeRevision, 1U);
    emit raw->iconThemeChanged(QStringLiteral("Papirus"));
    EXPECT_EQ(mgr.getState().settings.iconThemeRevision, 1U);
    emit raw->iconThemeChanged(QStringLiteral("Adwaita"));
    EXPECT_EQ(mgr.getState().settings.iconThemeRevision, 2U);
}

TEST(FreedesktopTest, FiltersOwnIconEchoesButAdoptsNewPortalAndFailedWrites) {
    auto backend = std::make_unique<FakeFreedeskBackend>();
    auto* raw = backend.get();
    dms::freedesktop::FreedeskManager mgr(std::move(backend), false);
    dms::ipc::IpcServer server;
    mgr.registerIpc(server);
    QTemporaryDir dir;
    const auto socket = dir.path() + "/icon.sock";
    ASSERT_TRUE(server.listen(socket.toStdString()));
    QLocalSocket client;
    client.connectToServer(socket);
    ASSERT_TRUE(client.waitForConnected(2000));
    auto writeTheme = [&](const char* theme) {
        client.write(QByteArray("{\"id\":1,\"method\":\"freedesktop.settings.setIconTheme\",\"params\":{\"theme\":\"") + theme + "\"}}\n");
        client.flush();
        EXPECT_TRUE(QTest::qWaitFor([&] { return client.canReadLine(); }, 2000));
        return client.readLine();
    };
    writeTheme("Papirus");
    writeTheme("Adwaita");
    emit raw->iconThemeChanged(QStringLiteral("Papirus"));
    EXPECT_EQ(mgr.getState().settings.iconTheme, "Adwaita");
    EXPECT_EQ(mgr.getState().settings.iconThemeRevision, 0U);
    emit raw->portalOwnerChanged();
    emit raw->iconThemeChanged(QStringLiteral("Papirus"));
    EXPECT_EQ(mgr.getState().settings.iconTheme, "Papirus");
    EXPECT_EQ(mgr.getState().settings.iconThemeRevision, 1U);
    raw->iconWriteSucceeds = false;
    auto failed = dms::ipc::JsonDoc::parse(writeTheme("Breeze").toStdString());
    EXPECT_NE(yyjson_obj_get(failed.root(), "error"), nullptr);
    emit raw->iconThemeChanged(QStringLiteral("Breeze"));
    EXPECT_EQ(mgr.getState().settings.iconTheme, "Breeze");
    EXPECT_EQ(mgr.getState().settings.iconThemeRevision, 2U);
}
