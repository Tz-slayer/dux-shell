#pragma once

#include "freedesktop/freedesktop_types.hpp"
#include "ipc/ipc_server.hpp"

#include <QDBusContext>
#include <QDBusServiceWatcher>
#include <QDBusVariant>
#include <QObject>

#include <atomic>
#include <memory>
#include <optional>
#include <shared_mutex>
#include <string>

namespace dms::freedesktop {

class IFreedeskBackend : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;
    ~IFreedeskBackend() override = default;

    [[nodiscard]] virtual AccountsState fetchAccountsState(uint64_t uid) = 0;
    [[nodiscard]] virtual SettingsState fetchSettingsState() = 0;
    [[nodiscard]] virtual std::optional<std::string> getUserIconFile(const std::string& username) = 0;

    virtual bool setIconFile(const std::string& path, std::string* errOut = nullptr) = 0;
    virtual bool setRealName(const std::string& name, std::string* errOut = nullptr) = 0;
    virtual bool setEmail(const std::string& email, std::string* errOut = nullptr) = 0;
    virtual bool setLanguage(const std::string& lang, std::string* errOut = nullptr) = 0;
    virtual bool setLocation(const std::string& loc, std::string* errOut = nullptr) = 0;
    virtual bool setIconTheme(const std::string& theme, std::string* errOut = nullptr) = 0;

signals:
    void colorSchemeChanged(uint32_t value);
    void accountsChanged();
};

/// Real Qt6DBus backend for AccountsService + xdg-desktop-portal Settings.
class FreedeskDbusBackend final : public IFreedeskBackend {
    Q_OBJECT

public:
    explicit FreedeskDbusBackend(QObject* parent = nullptr);

    [[nodiscard]] AccountsState fetchAccountsState(uint64_t uid) override;
    [[nodiscard]] SettingsState fetchSettingsState() override;
    [[nodiscard]] std::optional<std::string> getUserIconFile(const std::string& username) override;

    bool setIconFile(const std::string& path, std::string* errOut = nullptr) override;
    bool setRealName(const std::string& name, std::string* errOut = nullptr) override;
    bool setEmail(const std::string& email, std::string* errOut = nullptr) override;
    bool setLanguage(const std::string& lang, std::string* errOut = nullptr) override;
    bool setLocation(const std::string& loc, std::string* errOut = nullptr) override;
    bool setIconTheme(const std::string& theme, std::string* errOut = nullptr) override;

private slots:
    void onPortalSettingChanged(const QString& ns, const QString& key, const QDBusVariant& value);

private:
    bool callUserVoid(const char* method, const QString& arg, std::string* errOut);

    std::string userPath_;
};

/// Manages AccountsService, portal color-scheme, ScreenSaver DBus inhibition, and freedesktop.* IPC.
class FreedeskManager : public QObject {
    Q_OBJECT

public:
    explicit FreedeskManager(
        std::unique_ptr<IFreedeskBackend> backend = nullptr,
        bool registerScreensaverDbus = true,
        QObject* parent = nullptr);

    [[nodiscard]] FreedeskState getState() const;
    [[nodiscard]] ScreensaverState getScreensaverState() const;

    void setScreenLockActive(bool active);

    /// Handles org.freedesktop.ScreenSaver.Inhibit semantics (filters audio-only inhibits).
    uint32_t inhibitScreensaver(std::string appName, const std::string& reason, const std::string& peer, std::string* errOut = nullptr);
    void uninhibitScreensaver(uint32_t cookie);
    void removeInhibitorsForPeer(const std::string& peer);

    void registerIpc(ipc::IpcServer& server);

    static void serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const FreedeskState& st);
    static void serializeScreensaverState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const ScreensaverState& st);

signals:
    void activeChanged(bool active);

private:
    void setupScreensaverDbus();
    void publishStates(bool freedesk, bool screensaver);

    std::unique_ptr<IFreedeskBackend> backend_;
    mutable std::shared_mutex stateMu_;
    FreedeskState state_;
    std::atomic<uint32_t> cookieCounter_{0};
    std::unique_ptr<QDBusServiceWatcher> peerWatcher_;
    ipc::IpcServer* ipcServer_ = nullptr;
};

/// D-Bus adaptor exported on /org/freedesktop/ScreenSaver and /org/gnome/ScreenSaver.
class ScreensaverDbusObject final : public QObject, protected QDBusContext {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.ScreenSaver")

public:
    explicit ScreensaverDbusObject(FreedeskManager& mgr, QObject* parent = nullptr)
        : QObject(parent), mgr_(mgr) {}

public slots:
    quint32 Inhibit(const QString& applicationName, const QString& reason);
    void UnInhibit(quint32 cookie);
    bool GetActive();
    quint32 GetActiveTime();
    void SimulateUserActivity();

signals:
    void ActiveChanged(bool active);

private:
    FreedeskManager& mgr_;
};

}  // namespace dms::freedesktop
