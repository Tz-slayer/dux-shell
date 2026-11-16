#include "loginctl/loginctl_manager.hpp"

#include <mutex>
#include <unistd.h>

namespace dms::loginctl {

LoginctlManager::LoginctlManager(
    std::unique_ptr<ILogin1Client> client,
    bool keepLockOnUnlock,
    LockPolicy policy,
    int fallbackDelayMs,
    QObject* parent)
    : QObject(parent),
      client_(std::move(client)),
      keepLockOnUnlock_(keepLockOnUnlock),
      policy_(policy),
      fallbackDelayMs_(fallbackDelayMs) {
    fallbackTimer_.setSingleShot(true);
    connect(&fallbackTimer_, &QTimer::timeout, this, [this]() {
        if (inSleepCycle_) {
            releaseSleepInhibitor();
        }
    });

    if (client_ == nullptr || !client_->isAvailable()) {
        return;
    }

    const std::string path = client_->resolveCurrentSessionPath();
    if (path.empty()) {
        return;
    }

    auto initial = client_->fetchSessionProperties(path);
    if (!initial.has_value()) {
        return;
    }

    state_ = std::move(*initial);
    initialized_ = true;

    connect(client_.get(), &ILogin1Client::sessionLockRequested, this, &LoginctlManager::onLockRequested);
    connect(client_.get(), &ILogin1Client::sessionUnlockRequested, this, &LoginctlManager::onUnlockRequested);
    connect(client_.get(), &ILogin1Client::prepareForSleepChanged, this, &LoginctlManager::onPrepareForSleep);
    connect(client_.get(), &ILogin1Client::sessionPropertiesUpdated, this, &LoginctlManager::onPropertiesUpdated);
    client_->watchSession(state_.sessionPath);

    auto [polEnabled, polManaged] = policy_.sleepInhibitor();
    if (polManaged) {
        sleepInhibitorEnabled_ = polEnabled;
        if (policy_.lockBeforeSuspend.has_value()) {
            lockBeforeSuspend_ = *policy_.lockBeforeSuspend;
        }
        updateSleepInhibitor();
    }
}

LoginctlManager::~LoginctlManager() {
    releaseSleepInhibitor();
    releaseKeepAwake();
}

SessionState LoginctlManager::getState() const {
    std::shared_lock lock(stateMu_);
    return state_;
}

void LoginctlManager::commitState(SessionState next) {
    {
        std::unique_lock lock(stateMu_);
        if (state_ == next) {
            return;
        }
        state_ = std::move(next);
    }

    const SessionState snapshot = getState();
    emit stateChanged(snapshot);
    if (ipcServer_ != nullptr) {
        ipcServer_->publishEvent("loginctl", [&snapshot](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            serializeState(doc, obj, snapshot);
            return obj;
        });
    }
}

bool LoginctlManager::lock(std::string* errOut) {
    if (!initialized_) {
        if (errOut != nullptr) {
            *errOut = "loginctl not available";
        }
        return false;
    }
    return client_->callLock(getState().sessionPath, errOut);
}

bool LoginctlManager::unlock(std::string* errOut) {
    if (!initialized_) {
        if (errOut != nullptr) {
            *errOut = "loginctl not available";
        }
        return false;
    }
    return client_->callUnlock(getState().sessionPath, errOut);
}

bool LoginctlManager::activate(std::string* errOut) {
    if (!initialized_) {
        if (errOut != nullptr) {
            *errOut = "loginctl not available";
        }
        return false;
    }
    return client_->callActivate(getState().sessionPath, errOut);
}

bool LoginctlManager::setLockedHint(bool locked, std::string* errOut) {
    if (!initialized_) {
        if (errOut != nullptr) {
            *errOut = "loginctl not available";
        }
        return false;
    }
    if (!client_->callSetLockedHint(getState().sessionPath, locked, errOut)) {
        return false;
    }
    SessionState next = getState();
    next.lockedHint = locked;
    next.locked = locked;
    commitState(std::move(next));
    return true;
}

bool LoginctlManager::setIdleHint(bool idle, std::string* errOut) {
    if (!initialized_) {
        if (errOut != nullptr) {
            *errOut = "loginctl not available";
        }
        return false;
    }
    return client_->callSetIdleHint(getState().sessionPath, idle, errOut);
}

bool LoginctlManager::terminate(std::string* errOut) {
    if (!initialized_) {
        if (errOut != nullptr) {
            *errOut = "loginctl not available";
        }
        return false;
    }
    return client_->callTerminate(getState().sessionPath, errOut);
}

bool LoginctlManager::setLockBeforeSuspend(bool enabled, std::string* errOut) {
    if (policy_.lockBeforeSuspend.has_value()) {
        if (errOut != nullptr) {
            *errOut = "lockBeforeSuspend managed by policy";
        }
        return false;
    }
    lockBeforeSuspend_ = enabled;
    updateSleepInhibitor();
    return true;
}

bool LoginctlManager::setSleepInhibitorEnabled(bool enabled, std::string* errOut) {
    auto [_, polManaged] = policy_.sleepInhibitor();
    if (polManaged) {
        if (errOut != nullptr) {
            *errOut = "sleep inhibitor managed by policy";
        }
        return false;
    }
    sleepInhibitorEnabled_ = enabled;
    updateSleepInhibitor();
    return true;
}

bool LoginctlManager::setKeepAwake(bool enabled, std::string* errOut) {
    if (!initialized_) {
        if (errOut != nullptr) {
            *errOut = "loginctl not available";
        }
        return false;
    }
    if (enabled) {
        if (keepAwakeFd_ >= 0) {
            return true;
        }
        const int fd = client_->callInhibit("idle:sleep", "dms", "Keep awake enabled", "block", errOut);
        if (fd < 0) {
            return false;
        }
        keepAwakeFd_ = fd;
        return true;
    }
    releaseKeepAwake();
    return true;
}

void LoginctlManager::markLockerReady() {
    lockerReady_ = true;
    if (inSleepCycle_) {
        fallbackTimer_.stop();
        releaseSleepInhibitor();
    }
}

void LoginctlManager::updateSleepInhibitor() {
    if (!initialized_) {
        return;
    }
    const bool want = sleepInhibitorEnabled_ && lockBeforeSuspend_ && !inSleepCycle_;
    if (want) {
        if (sleepInhibitFd_ < 0) {
            sleepInhibitFd_ = client_->callInhibit("sleep", "dms", "Lock screen before suspend", "delay");
        }
    } else {
        releaseSleepInhibitor();
    }
}

void LoginctlManager::releaseSleepInhibitor() {
    if (sleepInhibitFd_ >= 0) {
        ::close(sleepInhibitFd_);
        sleepInhibitFd_ = -1;
    }
}

void LoginctlManager::releaseKeepAwake() {
    if (keepAwakeFd_ >= 0) {
        ::close(keepAwakeFd_);
        keepAwakeFd_ = -1;
    }
}

void LoginctlManager::onLockRequested() {
    SessionState next = getState();
    next.locked = true;
    commitState(std::move(next));
}

void LoginctlManager::onUnlockRequested() {
    if (keepLockOnUnlock_) {
        return;
    }
    SessionState next = getState();
    next.locked = false;
    commitState(std::move(next));
}

void LoginctlManager::onPrepareForSleep(bool active) {
    SessionState next = getState();
    next.preparingForSleep = active;

    if (active) {
        inSleepCycle_ = true;
        lockerReady_ = false;
        if (lockBeforeSuspend_) {
            next.locked = true;
            commitState(std::move(next));
            if (lockerReady_) {
                releaseSleepInhibitor();
            } else {
                fallbackTimer_.start(fallbackDelayMs_);
            }
            return;
        }
        commitState(std::move(next));
        releaseSleepInhibitor();
        return;
    }

    inSleepCycle_ = false;
    fallbackTimer_.stop();
    commitState(std::move(next));
    updateSleepInhibitor();
}

void LoginctlManager::onPropertiesUpdated(const QVariantMap& changed) {
    SessionState next = getState();
    if (changed.contains("Active")) {
        next.active = changed.value("Active").toBool();
    }
    if (changed.contains("IdleHint")) {
        next.idleHint = changed.value("IdleHint").toBool();
    }
    if (changed.contains("IdleSinceHint")) {
        next.idleSinceHint = changed.value("IdleSinceHint").toULongLong();
    }
    if (changed.contains("LockedHint")) {
        next.lockedHint = changed.value("LockedHint").toBool();
        if (!keepLockOnUnlock_ || next.lockedHint) {
            next.locked = next.lockedHint;
        }
    }
    commitState(std::move(next));
}

void LoginctlManager::serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const SessionState& st) {
    doc.addStr(obj, "sessionId", st.sessionId);
    doc.addStr(obj, "sessionPath", st.sessionPath);
    doc.addBool(obj, "locked", st.locked);
    doc.addBool(obj, "active", st.active);
    doc.addBool(obj, "idleHint", st.idleHint);
    doc.addUInt(obj, "idleSinceHint", st.idleSinceHint);
    doc.addBool(obj, "lockedHint", st.lockedHint);
    doc.addStr(obj, "sessionType", st.sessionType);
    doc.addStr(obj, "sessionClass", st.sessionClass);
    doc.addUInt(obj, "user", st.user);
    doc.addStr(obj, "userName", st.userName);
    doc.addStr(obj, "remoteHost", st.remoteHost);
    doc.addStr(obj, "service", st.service);
    doc.addStr(obj, "tty", st.tty);
    doc.addStr(obj, "display", st.display);
    doc.addBool(obj, "remote", st.remote);
    doc.addStr(obj, "seat", st.seat);
    doc.addUInt(obj, "vtnr", st.vtnr);
    doc.addBool(obj, "preparingForSleep", st.preparingForSleep);
}

void LoginctlManager::registerIpc(ipc::IpcServer& server) {
    ipcServer_ = &server;
    if (!initialized_) {
        return;
    }

    server.addCapability("loginctl");
    server.registerSubscriptionService("loginctl", [this](ipc::JsonMutDoc& doc) {
        const SessionState snapshot = getState();
        yyjson_mut_val* obj = doc.newObj();
        serializeState(doc, obj, snapshot);
        return obj;
    });

    server.router().handlePrefix("loginctl.", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        if (req.method == "loginctl.getState") {
            const SessionState snapshot = getState();
            conn.respondWith(req.id, [&snapshot](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                serializeState(doc, obj, snapshot);
                return obj;
            });
            return;
        }
        if (req.method == "loginctl.lockerReady") {
            markLockerReady();
            conn.respondSuccess(req.id, "ok");
            return;
        }

        std::string err;
        bool ok = false;
        std::string msg;

        if (req.method == "loginctl.lock") {
            ok = lock(&err);
            msg = "locked";
        } else if (req.method == "loginctl.unlock") {
            ok = unlock(&err);
            msg = "unlocked";
        } else if (req.method == "loginctl.activate") {
            ok = activate(&err);
            msg = "activated";
        } else if (req.method == "loginctl.terminate") {
            ok = terminate(&err);
            msg = "terminated";
        } else if (req.method == "loginctl.setIdleHint") {
            const auto v = ipc::json::getBool(req.params, "idle");
            if (!v.has_value()) {
                conn.respondError(req.id, "idle parameter is required");
                return;
            }
            ok = setIdleHint(*v, &err);
            msg = "idle hint set";
        } else if (req.method == "loginctl.setLockedHint") {
            const auto v = ipc::json::getBool(req.params, "locked");
            if (!v.has_value()) {
                conn.respondError(req.id, "locked parameter is required");
                return;
            }
            ok = setLockedHint(*v, &err);
            msg = "locked hint set";
        } else if (req.method == "loginctl.setLockBeforeSuspend") {
            const auto v = ipc::json::getBool(req.params, "enabled");
            if (!v.has_value()) {
                conn.respondError(req.id, "enabled parameter is required");
                return;
            }
            ok = setLockBeforeSuspend(*v, &err);
            msg = "lock before suspend set";
        } else if (req.method == "loginctl.setSleepInhibitorEnabled") {
            const auto v = ipc::json::getBool(req.params, "enabled");
            if (!v.has_value()) {
                conn.respondError(req.id, "enabled parameter is required");
                return;
            }
            ok = setSleepInhibitorEnabled(*v, &err);
            msg = "sleep inhibitor setting updated";
        } else if (req.method == "loginctl.setKeepAwake") {
            const auto v = ipc::json::getBool(req.params, "enabled");
            if (!v.has_value()) {
                conn.respondError(req.id, "enabled parameter is required");
                return;
            }
            ok = setKeepAwake(*v, &err);
            msg = "keep awake set";
        } else {
            conn.respondError(req.id, "unknown method: " + std::string(req.method));
            return;
        }

        if (!ok) {
            conn.respondError(req.id, err);
            return;
        }
        conn.respondSuccess(req.id, msg);
    });
}

}  // namespace dms::loginctl
