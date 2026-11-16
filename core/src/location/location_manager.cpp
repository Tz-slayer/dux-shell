#include "location/location_manager.hpp"

#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusReply>
#include <QDBusVariant>

#include <mutex>

namespace dms::location {

namespace {

constexpr const char* kGeoDest = "org.freedesktop.GeoClue2";
constexpr const char* kGeoMgrPath = "/org/freedesktop/GeoClue2/Manager";
constexpr const char* kGeoMgrIface = "org.freedesktop.GeoClue2.Manager";
constexpr const char* kGeoClientIface = "org.freedesktop.GeoClue2.Client";
constexpr const char* kGeoLocIface = "org.freedesktop.GeoClue2.Location";
constexpr const char* kPropsIface = "org.freedesktop.DBus.Properties";

}  // namespace

GeoClue2Backend::GeoClue2Backend(QObject* parent) : ILocationBackend(parent) {
    auto sys = QDBusConnection::systemBus();
    if (!sys.isConnected()) {
        return;
    }
    QDBusInterface peer(kGeoDest, kGeoMgrPath, QStringLiteral("org.freedesktop.DBus.Peer"), sys);
    available_ = peer.isValid() && peer.call(QStringLiteral("Ping")).type() != QDBusMessage::ErrorMessage;
}

GeoClue2Backend::~GeoClue2Backend() {
    if (started_ && !clientPath_.isEmpty()) {
        auto sys = QDBusConnection::systemBus();
        if (sys.isConnected()) {
            QDBusInterface client(kGeoDest, clientPath_, kGeoClientIface, sys);
            client.call(QStringLiteral("Stop"));
        }
    }
}

bool GeoClue2Backend::startWatching() {
    if (started_) {
        return true;
    }
    auto sys = QDBusConnection::systemBus();
    if (!sys.isConnected()) {
        return false;
    }

    QDBusInterface mgr(kGeoDest, kGeoMgrPath, kGeoMgrIface, sys);
    QDBusReply<QDBusObjectPath> reply = mgr.call(QStringLiteral("GetClient"));
    if (!reply.isValid() || reply.value().path().isEmpty()) {
        return false;
    }
    clientPath_ = reply.value().path();

    QDBusMessage setId = QDBusMessage::createMethodCall(kGeoDest, clientPath_, kPropsIface, QStringLiteral("Set"));
    setId << QString::fromLatin1(kGeoClientIface) << QStringLiteral("DesktopId")
          << QVariant::fromValue(QDBusVariant(QStringLiteral("dms")));
    sys.call(setId);

    sys.connect(
        kGeoDest,
        clientPath_,
        kGeoClientIface,
        QStringLiteral("LocationUpdated"),
        this,
        SLOT(onLocationUpdated(QDBusObjectPath, QDBusObjectPath)));

    QDBusInterface client(kGeoDest, clientPath_, kGeoClientIface, sys);
    QDBusReply<void> startReply = client.call(QStringLiteral("Start"));
    started_ = startReply.isValid();
    return started_;
}

void GeoClue2Backend::onLocationUpdated(const QDBusObjectPath&, const QDBusObjectPath& newLoc) {
    if (!newLoc.path().isEmpty()) {
        readLocationPath(newLoc.path());
    }
}

void GeoClue2Backend::readLocationPath(const QString& path) {
    auto sys = QDBusConnection::systemBus();
    if (!sys.isConnected()) {
        return;
    }
    QDBusMessage msg = QDBusMessage::createMethodCall(kGeoDest, path, kPropsIface, QStringLiteral("GetAll"));
    msg << QString::fromLatin1(kGeoLocIface);
    QDBusReply<QVariantMap> props = sys.call(msg);
    if (!props.isValid()) {
        return;
    }
    const double lat = props.value().value("Latitude").toDouble();
    const double lon = props.value().value("Longitude").toDouble();
    emit locationUpdated(lat, lon);
}

LocationManager::LocationManager(std::unique_ptr<ILocationBackend> backend, QObject* parent)
    : QObject(parent), backend_(std::move(backend)) {
    if (backend_ != nullptr) {
        connect(backend_.get(), &ILocationBackend::locationUpdated, this, &LocationManager::onLocationChanged);
    }
}

void LocationManager::ensureStarted() {
    if (started_) {
        return;
    }
    started_ = true;
    if (backend_ != nullptr && backend_->isAvailable()) {
        backend_->startWatching();
    }
}

void LocationManager::onLocationChanged(double lat, double lon) {
    {
        std::unique_lock lock(mu_);
        if (state_.latitude == lat && state_.longitude == lon) {
            return;
        }
        state_.latitude = lat;
        state_.longitude = lon;
    }
    if (ipcServer_ != nullptr) {
        const State st = getState();
        ipcServer_->publishEvent("location", [&st](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            serializeState(doc, obj, st);
            return obj;
        });
    }
}

State LocationManager::getState() {
    ensureStarted();
    std::shared_lock lock(mu_);
    return state_;
}

void LocationManager::serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const State& st) {
    doc.addDouble(obj, "latitude", st.latitude);
    doc.addDouble(obj, "longitude", st.longitude);
}

void LocationManager::registerIpc(ipc::IpcServer& server) {
    ipcServer_ = &server;
    if (backend_ == nullptr || !backend_->isAvailable()) {
        return;
    }
    server.addCapability("location");
    server.registerSubscriptionService("location", [this](ipc::JsonMutDoc& doc) {
        const State st = getState();
        yyjson_mut_val* obj = doc.newObj();
        serializeState(doc, obj, st);
        return obj;
    });

    server.router().handlePrefix("location.", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        if (req.method != "location.getState") {
            conn.respondError(req.id, "unknown method: " + std::string(req.method));
            return;
        }
        const State st = getState();
        conn.respondWith(req.id, [&st](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            serializeState(doc, obj, st);
            return obj;
        });
    });
}

}  // namespace dms::location
