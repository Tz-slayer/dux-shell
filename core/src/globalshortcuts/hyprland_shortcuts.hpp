#pragma once

#include "globalshortcuts/globalshortcuts_manager.hpp"

#include <QByteArray>
#include <QDBusServiceWatcher>
#include <QHash>
#include <QLocalSocket>
#include <QSet>
#include <QSocketNotifier>
#include <QTimer>

#include <systemd/sd-bus.h>

#include <memory>
#include <optional>

namespace dms::globalshortcuts {

[[nodiscard]] std::string triggerFromPortalAccelerator(std::string_view accelerator);
[[nodiscard]] std::vector<App> matchHyprlandShortcuts(
    const QByteArray& entries, std::string_view appId, const std::vector<Shortcut>& requested);
[[nodiscard]] std::optional<QByteArray> replaceHyprlandShortcuts(const QByteArray& existing, const App& app);

class HyprlandShortcuts final : public QObject {
public:
    explicit HyprlandShortcuts(GlobalShortcutsManager& manager);
    ~HyprlandShortcuts() override;

    [[nodiscard]] bool start();
    [[nodiscard]] bool rebind(const App& app, std::string* error) const;
    void dismissed(const QString& appId);

private:
    struct Request {
        QString appId;
        std::vector<Shortcut> shortcuts;
        int attempts = 0;
    };

    void noteMessage(sd_bus_message* message);
    void startQuery();
    void finishQuery(bool success);
    void readQuery();
    void processRequests(bool success, const QByteArray& response);

    GlobalShortcutsManager& manager_;
    std::unique_ptr<sd_bus, decltype(&sd_bus_unref)> bus_;
    std::unique_ptr<QSocketNotifier> notifier_;
    QDBusServiceWatcher portalWatcher_;
    QHash<QString, QString> sessions_;
    std::vector<Request> waiting_;
    std::vector<Request> inFlight_;
    QSet<QString> dismissed_;
    QTimer debounce_;
    QTimer queryTimeout_;
    QLocalSocket socket_;
    QString portalOwner_;
    QString hyprlandPortalOwner_;
    QString socketPath_;
    QString bindsPath_;
    QByteArray response_;
};

}  // namespace dms::globalshortcuts
