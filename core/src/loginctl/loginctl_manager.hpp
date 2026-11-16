#pragma once

#include "ipc/ipc_server.hpp"
#include "loginctl/login1_client.hpp"
#include "loginctl/loginctl_types.hpp"

#include <QObject>
#include <QTimer>

#include <memory>
#include <shared_mutex>
#include <string>

namespace dms::loginctl {

/// Manages systemd-logind session state, sleep/idle inhibitor FDs, and loginctl.* IPC.
class LoginctlManager : public QObject {
    Q_OBJECT

public:
    LoginctlManager(
        std::unique_ptr<ILogin1Client> client,
        bool keepLockOnUnlock = false,
        LockPolicy policy = {},
        int fallbackDelayMs = 2000,
        QObject* parent = nullptr);
    ~LoginctlManager() override;

    [[nodiscard]] bool isAvailable() const noexcept { return initialized_; }
    [[nodiscard]] SessionState getState() const;

    bool lock(std::string* errOut = nullptr);
    bool unlock(std::string* errOut = nullptr);
    bool activate(std::string* errOut = nullptr);
    bool setLockedHint(bool locked, std::string* errOut = nullptr);
    bool setIdleHint(bool idle, std::string* errOut = nullptr);
    bool terminate(std::string* errOut = nullptr);
    bool setLockBeforeSuspend(bool enabled, std::string* errOut = nullptr);
    bool setSleepInhibitorEnabled(bool enabled, std::string* errOut = nullptr);
    bool setKeepAwake(bool enabled, std::string* errOut = nullptr);
    void markLockerReady();

    void registerIpc(ipc::IpcServer& server);
    static void serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const SessionState& state);

signals:
    void stateChanged(const dms::loginctl::SessionState& state);

private:
    void updateSleepInhibitor();
    void releaseSleepInhibitor();
    void releaseKeepAwake();
    void onLockRequested();
    void onUnlockRequested();
    void onPrepareForSleep(bool active);
    void onPropertiesUpdated(const QVariantMap& changed);
    void commitState(SessionState next);

    std::unique_ptr<ILogin1Client> client_;
    bool keepLockOnUnlock_ = false;
    LockPolicy policy_;
    int fallbackDelayMs_ = 2000;
    bool initialized_ = false;

    mutable std::shared_mutex stateMu_;
    SessionState state_;

    bool lockBeforeSuspend_ = false;
    bool sleepInhibitorEnabled_ = false;
    bool inSleepCycle_ = false;
    bool lockerReady_ = false;

    int sleepInhibitFd_ = -1;
    int keepAwakeFd_ = -1;
    QTimer fallbackTimer_;
    ipc::IpcServer* ipcServer_ = nullptr;
};

}  // namespace dms::loginctl
