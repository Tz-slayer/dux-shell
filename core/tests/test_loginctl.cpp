#include "ipc/ipc_server.hpp"
#include "ipc/json_codec.hpp"
#include "loginctl/loginctl_manager.hpp"

#include <QLocalSocket>
#include <QTemporaryDir>
#include <QTest>
#include <gtest/gtest.h>

#include <fcntl.h>
#include <unistd.h>

#include <memory>
#include <string>

namespace {

class FakeLogin1Client final : public dms::loginctl::ILogin1Client {
public:
    bool available = true;
    int lockCalls = 0;
    int unlockCalls = 0;
    int inhibitCalls = 0;
    int lastPipeWriteEnd = -1;
    std::string sessionPath = "/org/freedesktop/login1/session/_31";
    dms::loginctl::SessionState seedState = [] {
        dms::loginctl::SessionState s;
        s.sessionId = "1";
        s.sessionPath = "/org/freedesktop/login1/session/_31";
        s.locked = false;
        s.active = true;
        s.sessionType = "wayland";
        s.sessionClass = "user";
        s.user = 1000;
        s.userName = "tz";
        s.seat = "seat0";
        s.vtnr = 1;
        return s;
    }();

    [[nodiscard]] bool isAvailable() const override { return available; }
    std::string resolveCurrentSessionPath(std::string*) override { return sessionPath; }
    std::optional<dms::loginctl::SessionState> fetchSessionProperties(const std::string&, std::string*) override {
        return seedState;
    }

    bool callLock(const std::string&, std::string*) override {
        ++lockCalls;
        return true;
    }
    bool callUnlock(const std::string&, std::string*) override {
        ++unlockCalls;
        return true;
    }
    bool callActivate(const std::string&, std::string*) override { return true; }
    bool callSetLockedHint(const std::string&, bool, std::string*) override { return true; }
    bool callSetIdleHint(const std::string&, bool, std::string*) override { return true; }
    bool callTerminate(const std::string&, std::string*) override { return true; }

    int callInhibit(const std::string&, const std::string&, const std::string&, const std::string&, std::string*) override {
        ++inhibitCalls;
        int fds[2]{-1, -1};
        if (::pipe2(fds, O_CLOEXEC) != 0) {
            return -1;
        }
        // Keep write end so we can observe when LoginctlManager closes the read end (fd).
        if (lastPipeWriteEnd >= 0) {
            ::close(lastPipeWriteEnd);
        }
        lastPipeWriteEnd = fds[1];
        return fds[0];
    }

    bool watchSession(const std::string&) override { return true; }

    ~FakeLogin1Client() override {
        if (lastPipeWriteEnd >= 0) {
            ::close(lastPipeWriteEnd);
        }
    }
};

TEST(LoginctlTest, SleepCycleLockAndInhibitorRelease) {
    auto fake = std::make_unique<FakeLogin1Client>();
    FakeLogin1Client* raw = fake.get();

    dms::loginctl::LoginctlManager mgr(std::move(fake), /*keepLockOnUnlock=*/true, {}, /*fallbackDelayMs=*/40);
    ASSERT_TRUE(mgr.isAvailable());

    std::string err;
    ASSERT_TRUE(mgr.setLockBeforeSuspend(true, &err));
    ASSERT_TRUE(mgr.setSleepInhibitorEnabled(true, &err));
    EXPECT_EQ(raw->inhibitCalls, 1);

    // Trigger PrepareForSleep(true) -> locks session and holds inhibitor until lockerReady
    emit raw->prepareForSleepChanged(true);
    EXPECT_TRUE(mgr.getState().locked);
    EXPECT_TRUE(mgr.getState().preparingForSleep);

    mgr.markLockerReady();
    // Write to pipe write-end must fail with EPIPE once manager closed the inhibitor FD
    char byte = 1;
    errno = 0;
    EXPECT_EQ(::write(raw->lastPipeWriteEnd, &byte, 1), -1);
    EXPECT_EQ(errno, EPIPE);

    // keepLockOnUnlock=true ignores sessionUnlockRequested
    emit raw->sessionUnlockRequested();
    EXPECT_TRUE(mgr.getState().locked);

    // PrepareForSleep(false) re-arms sleep inhibitor
    emit raw->prepareForSleepChanged(false);
    EXPECT_FALSE(mgr.getState().preparingForSleep);
    EXPECT_EQ(raw->inhibitCalls, 2);
}

TEST(LoginctlTest, PolicyManagedSettingsRejectOverridesAndIpcWorks) {
    auto fake = std::make_unique<FakeLogin1Client>();
    dms::loginctl::LockPolicy policy;
    policy.lockBeforeSuspend = true;
    policy.loginctlLockIntegration = false;

    dms::loginctl::LoginctlManager mgr(std::move(fake), false, policy);
    std::string err;
    EXPECT_FALSE(mgr.setLockBeforeSuspend(false, &err));
    EXPECT_FALSE(mgr.setSleepInhibitorEnabled(true, &err));

    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const std::string sockPath = (dir.path() + "/loginctl.sock").toStdString();

    dms::ipc::IpcServer server;
    mgr.registerIpc(server);
    ASSERT_TRUE(server.listen(sockPath));

    QLocalSocket client;
    client.connectToServer(QString::fromStdString(sockPath));
    ASSERT_TRUE(client.waitForConnected(2000));

    client.write(R"({"id":1,"method":"loginctl.getState"})" "\n");
    client.flush();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return client.canReadLine(); }, 2000));
    auto doc = dms::ipc::JsonDoc::parse(client.readLine().toStdString());
    yyjson_val* res = yyjson_obj_get(doc.root(), "result");
    ASSERT_NE(res, nullptr);
    EXPECT_EQ(dms::ipc::json::getStr(res, "sessionId"), "1");
    EXPECT_EQ(dms::ipc::json::getStr(res, "userName"), "tz");
}

}  // namespace
