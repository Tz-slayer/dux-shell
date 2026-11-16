#include "loginctl/login1_client.hpp"

#include <QByteArray>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusReply>
#include <QDBusUnixFileDescriptor>
#include <QVariant>

#include <unistd.h>

namespace dms::loginctl {

namespace {

constexpr const char* kLoginDest = "org.freedesktop.login1";
constexpr const char* kLoginManagerPath = "/org/freedesktop/login1";
constexpr const char* kLoginManagerIface = "org.freedesktop.login1.Manager";
constexpr const char* kLoginSessionIface = "org.freedesktop.login1.Session";
constexpr const char* kLoginUserIface = "org.freedesktop.login1.User";
constexpr const char* kPropsIface = "org.freedesktop.DBus.Properties";

QString extractFirstStringFromPair(const QVariant& v) {
    if (v.canConvert<QDBusArgument>()) {
        const auto arg = v.value<QDBusArgument>();
        arg.beginStructure();
        QString s;
        QDBusObjectPath p;
        arg >> s >> p;
        arg.endStructure();
        return s;
    }
    return {};
}

QDBusObjectPath extractObjectPathFromPair(const QVariant& v) {
    if (v.canConvert<QDBusArgument>()) {
        const auto arg = v.value<QDBusArgument>();
        arg.beginStructure();
        QString s;
        QDBusObjectPath p;
        arg >> s >> p;
        arg.endStructure();
        return p;
    }
    return {};
}

uint32_t extractUidFromPair(const QVariant& v) {
    if (v.canConvert<QDBusArgument>()) {
        const auto arg = v.value<QDBusArgument>();
        arg.beginStructure();
        uint32_t uid = 0;
        QDBusObjectPath p;
        arg >> uid >> p;
        arg.endStructure();
        return uid;
    }
    return 0;
}

}  // namespace

Login1DbusClient::Login1DbusClient(QObject* parent) : ILogin1Client(parent) {
    auto bus = QDBusConnection::systemBus();
    if (!bus.isConnected()) {
        return;
    }
    QDBusInterface mgr(kLoginDest, kLoginManagerPath, "org.freedesktop.DBus.Peer", bus);
    available_ = mgr.isValid() && mgr.call("Ping").type() != QDBusMessage::ErrorMessage;
}

std::string Login1DbusClient::resolveCurrentSessionPath(std::string* errOut) {
    auto bus = QDBusConnection::systemBus();
    if (!bus.isConnected()) {
        if (errOut != nullptr) {
            *errOut = "system dbus unavailable";
        }
        return {};
    }

    QDBusInterface mgr(kLoginDest, kLoginManagerPath, kLoginManagerIface, bus);

    const QByteArray envSessionId = qgetenv("XDG_SESSION_ID");
    if (!envSessionId.isEmpty()) {
        QDBusReply<QDBusObjectPath> reply = mgr.call("GetSession", QString::fromUtf8(envSessionId));
        if (reply.isValid() && !reply.value().path().isEmpty()) {
            return reply.value().path().toStdString();
        }
    }

    QDBusReply<QDBusObjectPath> byPid = mgr.call("GetSessionByPID", static_cast<uint32_t>(::getpid()));
    if (byPid.isValid() && !byPid.value().path().isEmpty()) {
        return byPid.value().path().toStdString();
    }

    QDBusReply<QDBusObjectPath> userReply = mgr.call("GetUser", static_cast<uint32_t>(::getuid()));
    if (userReply.isValid() && !userReply.value().path().isEmpty()) {
        QDBusMessage propMsg = QDBusMessage::createMethodCall(
            kLoginDest, userReply.value().path(), kPropsIface, QStringLiteral("Get"));
        propMsg << QString::fromLatin1(kLoginUserIface) << QStringLiteral("Display");
        QDBusReply<QDBusVariant> disp = bus.call(propMsg);
        if (disp.isValid()) {
            const QDBusObjectPath p = extractObjectPathFromPair(disp.value().variant());
            if (!p.path().isEmpty()) {
                return p.path().toStdString();
            }
        }
    }

    if (errOut != nullptr) {
        *errOut = "no logind session found";
    }
    return {};
}

std::optional<SessionState> Login1DbusClient::fetchSessionProperties(
    const std::string& sessionPath, std::string* errOut) {
    auto bus = QDBusConnection::systemBus();
    if (!bus.isConnected()) {
        if (errOut != nullptr) {
            *errOut = "system dbus unavailable";
        }
        return std::nullopt;
    }

    QDBusMessage msg = QDBusMessage::createMethodCall(
        kLoginDest, QString::fromStdString(sessionPath), kPropsIface, QStringLiteral("GetAll"));
    msg << QString::fromLatin1(kLoginSessionIface);

    QDBusReply<QVariantMap> reply = bus.call(msg);
    if (!reply.isValid()) {
        if (errOut != nullptr) {
            *errOut = reply.error().message().toStdString();
        }
        return std::nullopt;
    }

    const QVariantMap& p = reply.value();
    SessionState st;
    st.sessionPath = sessionPath;
    st.sessionId = p.value("Id").toString().toStdString();
    st.active = p.value("Active").toBool();
    st.idleHint = p.value("IdleHint").toBool();
    st.idleSinceHint = p.value("IdleSinceHint").toULongLong();
    st.lockedHint = p.value("LockedHint").toBool();
    st.locked = st.lockedHint;
    st.sessionType = p.value("Type").toString().toStdString();
    st.sessionClass = p.value("Class").toString().toStdString();
    st.userName = p.value("Name").toString().toStdString();
    st.remoteHost = p.value("RemoteHost").toString().toStdString();
    st.service = p.value("Service").toString().toStdString();
    st.tty = p.value("TTY").toString().toStdString();
    st.display = p.value("Display").toString().toStdString();
    st.remote = p.value("Remote").toBool();
    st.vtnr = p.value("VTNr").toUInt();
    if (p.contains("Seat")) {
        st.seat = extractFirstStringFromPair(p.value("Seat")).toStdString();
    }
    if (p.contains("User")) {
        st.user = extractUidFromPair(p.value("User"));
    }
    return st;
}

bool Login1DbusClient::callSessionVoid(
    const std::string& sessionPath, const char* method, const QVariantList& args, std::string* errOut) {
    auto bus = QDBusConnection::systemBus();
    if (!bus.isConnected()) {
        if (errOut != nullptr) {
            *errOut = "system dbus unavailable";
        }
        return false;
    }
    QDBusMessage msg = QDBusMessage::createMethodCall(
        kLoginDest, QString::fromStdString(sessionPath), kLoginSessionIface, QString::fromLatin1(method));
    msg.setArguments(args);
    QDBusReply<void> reply = bus.call(msg);
    if (!reply.isValid()) {
        if (errOut != nullptr) {
            *errOut = reply.error().message().toStdString();
        }
        return false;
    }
    return true;
}

bool Login1DbusClient::callLock(const std::string& sessionPath, std::string* errOut) {
    return callSessionVoid(sessionPath, "Lock", {}, errOut);
}

bool Login1DbusClient::callUnlock(const std::string& sessionPath, std::string* errOut) {
    return callSessionVoid(sessionPath, "Unlock", {}, errOut);
}

bool Login1DbusClient::callActivate(const std::string& sessionPath, std::string* errOut) {
    return callSessionVoid(sessionPath, "Activate", {}, errOut);
}

bool Login1DbusClient::callSetLockedHint(const std::string& sessionPath, bool locked, std::string* errOut) {
    return callSessionVoid(sessionPath, "SetLockedHint", {locked}, errOut);
}

bool Login1DbusClient::callSetIdleHint(const std::string& sessionPath, bool idle, std::string* errOut) {
    return callSessionVoid(sessionPath, "SetIdleHint", {idle}, errOut);
}

bool Login1DbusClient::callTerminate(const std::string& sessionPath, std::string* errOut) {
    return callSessionVoid(sessionPath, "Terminate", {}, errOut);
}

int Login1DbusClient::callInhibit(
    const std::string& what,
    const std::string& who,
    const std::string& why,
    const std::string& mode,
    std::string* errOut) {
    auto bus = QDBusConnection::systemBus();
    if (!bus.isConnected()) {
        if (errOut != nullptr) {
            *errOut = "system dbus unavailable";
        }
        return -1;
    }
    QDBusInterface mgr(kLoginDest, kLoginManagerPath, kLoginManagerIface, bus);
    QDBusReply<QDBusUnixFileDescriptor> reply = mgr.call(
        "Inhibit",
        QString::fromStdString(what),
        QString::fromStdString(who),
        QString::fromStdString(why),
        QString::fromStdString(mode));
    if (!reply.isValid() || !reply.value().isValid()) {
        if (errOut != nullptr) {
            *errOut = reply.error().message().toStdString();
        }
        return -1;
    }
    return ::dup(reply.value().fileDescriptor());
}

bool Login1DbusClient::watchSession(const std::string& sessionPath) {
    auto bus = QDBusConnection::systemBus();
    if (!bus.isConnected() || sessionPath.empty()) {
        return false;
    }
    watchedPath_ = sessionPath;
    const QString qpath = QString::fromStdString(sessionPath);

    bus.connect(kLoginDest, qpath, kLoginSessionIface, QStringLiteral("Lock"), this, SIGNAL(sessionLockRequested()));
    bus.connect(kLoginDest, qpath, kLoginSessionIface, QStringLiteral("Unlock"), this, SIGNAL(sessionUnlockRequested()));
    bus.connect(
        kLoginDest,
        qpath,
        kPropsIface,
        QStringLiteral("PropertiesChanged"),
        this,
        SLOT(onPropertiesChanged(QString, QVariantMap, QStringList)));
    bus.connect(
        kLoginDest,
        kLoginManagerPath,
        kLoginManagerIface,
        QStringLiteral("PrepareForSleep"),
        this,
        SLOT(onPrepareForSleep(bool)));
    return true;
}

void Login1DbusClient::onPropertiesChanged(
    const QString& iface, const QVariantMap& changed, const QStringList&) {
    if (iface != QLatin1String(kLoginSessionIface)) {
        return;
    }
    emit sessionPropertiesUpdated(changed);
}

void Login1DbusClient::onPrepareForSleep(bool active) {
    emit prepareForSleepChanged(active);
}

}  // namespace dms::loginctl
