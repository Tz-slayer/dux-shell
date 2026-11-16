#pragma once

#include "ipc/ipc_server.hpp"

#include <QNetworkAccessManager>
#include <QObject>

#include <functional>
#include <memory>
#include <string>
#include <unordered_map>

namespace dms::weather {

class IWeatherFetcher {
public:
    using DoneFn = std::function<void(bool ok, std::string jsonOrError)>;
    virtual ~IWeatherFetcher() = default;
    virtual void fetchOpenMeteo(double latitude, double longitude, DoneFn onDone) = 0;
};

class QtWeatherFetcher final : public QObject, public IWeatherFetcher {
    Q_OBJECT

public:
    explicit QtWeatherFetcher(QObject* parent = nullptr);
    void fetchOpenMeteo(double latitude, double longitude, DoneFn onDone) override;

private:
    QNetworkAccessManager nam_;
};

/// Async Open-Meteo weather client with short-lived coordinate cache and non-blocking IPC replies.
class WeatherManager : public QObject {
    Q_OBJECT

public:
    explicit WeatherManager(std::unique_ptr<IWeatherFetcher> fetcher = nullptr, QObject* parent = nullptr);

    void registerIpc(ipc::IpcServer& server);
    static std::string buildOpenMeteoUrl(double latitude, double longitude);

private:
    struct CacheEntry {
        int64_t expiresMs = 0;
        std::string forecastJson;
    };

    void handleGet(ipc::ConnWriter& conn, const ipc::Request& req);
    void replyForecast(ipc::IpcServer& server, uint64_t connId, const ipc::RequestId& reqId, std::string_view forecastJson);

    std::unique_ptr<IWeatherFetcher> fetcher_;
    std::unordered_map<std::string, CacheEntry> cache_;
    ipc::IpcServer* ipcServer_ = nullptr;
};

}  // namespace dms::weather
