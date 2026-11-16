#pragma once

#include "ipc/ipc_server.hpp"

#include <QDBusObjectPath>
#include <QObject>

#include <memory>
#include <shared_mutex>
#include <string>

namespace dms::location {

struct State {
    double latitude = 0.0;
    double longitude = 0.0;

    bool operator==(const State& other) const noexcept = default;
};

class ILocationBackend : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;
    ~ILocationBackend() override = default;

    [[nodiscard]] virtual bool isAvailable() const = 0;
    virtual bool startWatching() = 0;

signals:
    void locationUpdated(double latitude, double longitude);
};

/// Lazy org.freedesktop.GeoClue2 D-Bus client (starts only on first demand).
class GeoClue2Backend final : public ILocationBackend {
    Q_OBJECT

public:
    explicit GeoClue2Backend(QObject* parent = nullptr);
    ~GeoClue2Backend() override;

    [[nodiscard]] bool isAvailable() const override { return available_; }
    bool startWatching() override;

private slots:
    void onLocationUpdated(const QDBusObjectPath& oldLoc, const QDBusObjectPath& newLoc);

private:
    void readLocationPath(const QString& path);

    bool available_ = false;
    bool started_ = false;
    QString clientPath_;
};

/// Lazy-initialized geolocation manager with zero idle D-Bus/network traffic until subscribed or queried.
class LocationManager : public QObject {
    Q_OBJECT

public:
    explicit LocationManager(std::unique_ptr<ILocationBackend> backend = nullptr, QObject* parent = nullptr);

    [[nodiscard]] State getState();
    void registerIpc(ipc::IpcServer& server);

    static void serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const State& st);

private:
    void ensureStarted();
    void onLocationChanged(double lat, double lon);

    std::unique_ptr<ILocationBackend> backend_;
    bool started_ = false;
    mutable std::shared_mutex mu_;
    State state_;
    ipc::IpcServer* ipcServer_ = nullptr;
};

}  // namespace dms::location
