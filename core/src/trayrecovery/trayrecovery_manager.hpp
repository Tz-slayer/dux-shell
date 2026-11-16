#pragma once

#include <QDBusMessage>
#include <QObject>
#include <QTimer>

#include <string>
#include <vector>

namespace dms::trayrecovery {

/// Recovers StatusNotifierItem tray icons after StatusNotifierWatcher restarts or system resume from suspend.
class TrayRecoveryManager : public QObject {
    Q_OBJECT

public:
    explicit TrayRecoveryManager(bool connectDbus = true, QObject* parent = nullptr);

    [[nodiscard]] static bool isExcludedService(std::string_view serviceName) noexcept;
    [[nodiscard]] static std::vector<std::string> candidateObjectPaths(std::string_view serviceName);

    void notifyPrepareForSleep(bool preparingForSleep);
    void scheduleRecovery(int delayMs);
    void recoverNow();

private slots:
    void onNameOwnerChanged(const QString& name, const QString& oldOwner, const QString& newOwner);

private:
    bool dbusEnabled_ = false;
    bool wasSleeping_ = false;
    bool hadWatcherOwner_ = false;
    QTimer recoveryTimer_;
};

}  // namespace dms::trayrecovery
