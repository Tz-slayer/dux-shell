#include "brightness/logind_backend.hpp"

#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusReply>

namespace dms::brightness {

namespace {
constexpr const char* kLoginService = "org.freedesktop.login1";
constexpr const char* kLoginSessionPath = "/org/freedesktop/login1/session/auto";
constexpr const char* kLoginSessionIface = "org.freedesktop.login1.Session";
}  // namespace

LogindBackend::LogindBackend() {
    auto bus = QDBusConnection::systemBus();
    if (!bus.isConnected()) {
        available_ = false;
        return;
    }
    QDBusInterface peer(kLoginService, kLoginSessionPath, "org.freedesktop.DBus.Peer", bus);
    available_ = peer.isValid() && peer.call("Ping").type() != QDBusMessage::ErrorMessage;
}

bool LogindBackend::setBrightness(
    const std::string& subsystem, const std::string& name, uint32_t value, std::string* errOut) {
    auto bus = QDBusConnection::systemBus();
    if (!bus.isConnected()) {
        if (errOut != nullptr) {
            *errOut = "system dbus not connected";
        }
        return false;
    }

    QDBusInterface session(kLoginService, kLoginSessionPath, kLoginSessionIface, bus);
    QDBusReply<void> reply = session.call(
        "SetBrightness", QString::fromStdString(subsystem), QString::fromStdString(name), value);
    if (!reply.isValid()) {
        if (errOut != nullptr) {
            *errOut = reply.error().message().toStdString();
        }
        return false;
    }
    return true;
}

}  // namespace dms::brightness
