#include "trayrecovery/trayrecovery_manager.hpp"

#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusReply>

#include <algorithm>
#include <ctime>
#include <unordered_set>

namespace dms::trayrecovery {

namespace {

constexpr const char* kSniWatcherDest = "org.kde.StatusNotifierWatcher";
constexpr const char* kSniWatcherPath = "/StatusNotifierWatcher";
constexpr const char* kSniWatcherIface = "org.kde.StatusNotifierWatcher";
constexpr const char* kSniItemIface = "org.kde.StatusNotifierItem";

int64_t suspendedDurationMs() noexcept {
    struct timespec boot {};
    struct timespec mono {};
    if (::clock_gettime(CLOCK_BOOTTIME, &boot) != 0 || ::clock_gettime(CLOCK_MONOTONIC, &mono) != 0) {
        return 0;
    }
    const int64_t bMs = static_cast<int64_t>(boot.tv_sec) * 1000 + boot.tv_nsec / 1000000;
    const int64_t mMs = static_cast<int64_t>(mono.tv_sec) * 1000 + mono.tv_nsec / 1000000;
    return bMs - mMs;
}

}  // namespace

TrayRecoveryManager::TrayRecoveryManager(bool connectDbus, QObject* parent)
    : QObject(parent), dbusEnabled_(connectDbus) {
    recoveryTimer_.setSingleShot(true);
    connect(&recoveryTimer_, &QTimer::timeout, this, &TrayRecoveryManager::recoverNow);

    if (!dbusEnabled_) {
        return;
    }

    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        return;
    }

    QDBusReply<QString> ownerReply = bus.call(QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.DBus"),
        QStringLiteral("/org/freedesktop/DBus"),
        QStringLiteral("org.freedesktop.DBus"),
        QStringLiteral("GetNameOwner")) << QString::fromLatin1(kSniWatcherDest));
    hadWatcherOwner_ = ownerReply.isValid() && !ownerReply.value().isEmpty();

    bus.connect(
        QStringLiteral("org.freedesktop.DBus"),
        QStringLiteral("/org/freedesktop/DBus"),
        QStringLiteral("org.freedesktop.DBus"),
        QStringLiteral("NameOwnerChanged"),
        this,
        SLOT(onNameOwnerChanged(QString, QString, QString)));

    if (suspendedDurationMs() > 5000) {
        scheduleRecovery(3000);
    }
}

bool TrayRecoveryManager::isExcludedService(std::string_view serviceName) noexcept {
    static constexpr const char* kExcluded[] = {
        "org.freedesktop.",
        "org.gnome.",
        "org.kde.StatusNotifier",
        "com.canonical.AppMenu",
        "org.mpris.",
        "org.pipewire.",
        "org.pulseaudio",
        "fi.epitaph",
        "quickshell",
        "org.kde.quickshell",
    };
    for (const char* prefix : kExcluded) {
        if (serviceName.starts_with(prefix)) {
            return true;
        }
    }
    return false;
}

std::vector<std::string> TrayRecoveryManager::candidateObjectPaths(std::string_view serviceName) {
    const size_t dot = serviceName.rfind('.');
    const std::string_view shortName = (dot == std::string_view::npos) ? serviceName : serviceName.substr(dot + 1);
    return {
        "/StatusNotifierItem",
        "/org/ayatana/NotificationItem/" + std::string(shortName),
    };
}

void TrayRecoveryManager::notifyPrepareForSleep(bool preparingForSleep) {
    if (preparingForSleep) {
        wasSleeping_ = true;
        return;
    }
    if (wasSleeping_) {
        wasSleeping_ = false;
        scheduleRecovery(3000);
    }
}

void TrayRecoveryManager::scheduleRecovery(int delayMs) {
    recoveryTimer_.start(std::max(0, delayMs));
}

void TrayRecoveryManager::onNameOwnerChanged(
    const QString& name, const QString&, const QString& newOwner) {
    if (name != QLatin1String(kSniWatcherDest) || newOwner.isEmpty()) {
        return;
    }
    if (!hadWatcherOwner_) {
        hadWatcherOwner_ = true;
        scheduleRecovery(15000);
        return;
    }
    scheduleRecovery(3000);
}

void TrayRecoveryManager::recoverNow() {
    if (!dbusEnabled_) {
        return;
    }
    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        return;
    }

    QDBusInterface watcher(
        QString::fromLatin1(kSniWatcherDest),
        QString::fromLatin1(kSniWatcherPath),
        QString::fromLatin1(kSniWatcherIface),
        bus);
    if (!watcher.isValid()) {
        return;
    }

    const QStringList registered = watcher.property("RegisteredStatusNotifierItems").toStringList();
    std::unordered_set<std::string> registeredSet;
    for (const QString& item : registered) {
        const std::string s = item.toStdString();
        const size_t slash = s.find('/');
        registeredSet.insert((slash == std::string::npos) ? s : s.substr(0, slash));
    }

    QDBusReply<QStringList> namesReply = bus.call(QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.DBus"),
        QStringLiteral("/org/freedesktop/DBus"),
        QStringLiteral("org.freedesktop.DBus"),
        QStringLiteral("ListNames")));
    if (!namesReply.isValid()) {
        return;
    }

    for (const QString& qName : namesReply.value()) {
        const std::string name = qName.toStdString();
        if (name.empty() || name.front() == ':' || isExcludedService(name) || registeredSet.count(name) > 0) {
            continue;
        }
        for (const auto& objPath : candidateObjectPaths(name)) {
            QDBusMessage probe = QDBusMessage::createMethodCall(
                qName,
                QString::fromStdString(objPath),
                QStringLiteral("org.freedesktop.DBus.Properties"),
                QStringLiteral("GetAll"));
            probe << QString::fromLatin1(kSniItemIface);
            const QDBusMessage res = bus.call(probe, QDBus::Block, 200);
            if (res.type() == QDBusMessage::ReplyMessage) {
                watcher.call(QDBus::NoBlock, QStringLiteral("RegisterStatusNotifierItem"), qName);
                registeredSet.insert(name);
                break;
            }
        }
    }
}

}  // namespace dms::trayrecovery
