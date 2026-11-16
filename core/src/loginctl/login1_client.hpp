#pragma once

#include "loginctl/loginctl_types.hpp"

#include <QObject>
#include <QVariantMap>

#include <cstdint>
#include <optional>
#include <string>

namespace dms::loginctl {

/// Abstraction over org.freedesktop.login1 D-Bus interactions for unit testing without systemd-logind.
class ILogin1Client : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;
    ~ILogin1Client() override = default;

    [[nodiscard]] virtual bool isAvailable() const = 0;
    [[nodiscard]] virtual std::string resolveCurrentSessionPath(std::string* errOut = nullptr) = 0;
    [[nodiscard]] virtual std::optional<SessionState> fetchSessionProperties(
        const std::string& sessionPath, std::string* errOut = nullptr) = 0;

    virtual bool callLock(const std::string& sessionPath, std::string* errOut = nullptr) = 0;
    virtual bool callUnlock(const std::string& sessionPath, std::string* errOut = nullptr) = 0;
    virtual bool callActivate(const std::string& sessionPath, std::string* errOut = nullptr) = 0;
    virtual bool callSetLockedHint(const std::string& sessionPath, bool locked, std::string* errOut = nullptr) = 0;
    virtual bool callSetIdleHint(const std::string& sessionPath, bool idle, std::string* errOut = nullptr) = 0;
    virtual bool callTerminate(const std::string& sessionPath, std::string* errOut = nullptr) = 0;

    /// Returns a dup'd inhibitor FD (>= 0) owned by caller, or -1 on failure.
    virtual int callInhibit(
        const std::string& what,
        const std::string& who,
        const std::string& why,
        const std::string& mode,
        std::string* errOut = nullptr) = 0;

    virtual bool watchSession(const std::string& sessionPath) = 0;

signals:
    void sessionLockRequested();
    void sessionUnlockRequested();
    void prepareForSleepChanged(bool active);
    void sessionPropertiesUpdated(const QVariantMap& changed);
};

/// Real Qt6DBus client talking to org.freedesktop.login1 on the system bus.
class Login1DbusClient final : public ILogin1Client {
    Q_OBJECT

public:
    explicit Login1DbusClient(QObject* parent = nullptr);

    [[nodiscard]] bool isAvailable() const override { return available_; }
    [[nodiscard]] std::string resolveCurrentSessionPath(std::string* errOut = nullptr) override;
    [[nodiscard]] std::optional<SessionState> fetchSessionProperties(
        const std::string& sessionPath, std::string* errOut = nullptr) override;

    bool callLock(const std::string& sessionPath, std::string* errOut = nullptr) override;
    bool callUnlock(const std::string& sessionPath, std::string* errOut = nullptr) override;
    bool callActivate(const std::string& sessionPath, std::string* errOut = nullptr) override;
    bool callSetLockedHint(const std::string& sessionPath, bool locked, std::string* errOut = nullptr) override;
    bool callSetIdleHint(const std::string& sessionPath, bool idle, std::string* errOut = nullptr) override;
    bool callTerminate(const std::string& sessionPath, std::string* errOut = nullptr) override;

    int callInhibit(
        const std::string& what,
        const std::string& who,
        const std::string& why,
        const std::string& mode,
        std::string* errOut = nullptr) override;

    bool watchSession(const std::string& sessionPath) override;

private slots:
    void onPropertiesChanged(const QString& iface, const QVariantMap& changed, const QStringList& invalidated);
    void onPrepareForSleep(bool active);

private:
    bool callSessionVoid(
        const std::string& sessionPath, const char* method, const QVariantList& args, std::string* errOut);

    bool available_ = false;
    std::string watchedPath_;
};

}  // namespace dms::loginctl
