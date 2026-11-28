#pragma once

#include "ipc/ipc_server.hpp"

#include <QNetworkAccessManager>
#include <QObject>

#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace dms::weather {

class IWeatherFetcher {
public:
    using DoneFn = std::function<void(bool ok, std::string jsonOrError)>;
    virtual ~IWeatherFetcher() = default;
    virtual void fetchOpenMeteo(double latitude, double longitude, DoneFn onDone) = 0;
    virtual void fetchProvider(
        const std::string& provider, double latitude, double longitude, DoneFn onDone) {
        if (provider == "openmeteo") {
            fetchOpenMeteo(latitude, longitude, std::move(onDone));
            return;
        }
        onDone(false, "unsupported weather provider: " + provider);
    }
};

class QtWeatherFetcher final : public QObject, public IWeatherFetcher {
    Q_OBJECT

public:
    using NamProvider = std::function<QNetworkAccessManager*()>;
    explicit QtWeatherFetcher(NamProvider namProvider = nullptr, QObject* parent = nullptr);
    void fetchOpenMeteo(double latitude, double longitude, DoneFn onDone) override;
    void fetchProvider(const std::string& provider, double latitude, double longitude, DoneFn onDone) override;

private:
    QNetworkAccessManager* ensureNam();
    void fetchUrl(const std::string& url, DoneFn onDone, bool convertMetNo = false, double lat = 0.0, double lon = 0.0);
    void fetchPlugin(const std::string& pluginId, double latitude, double longitude, DoneFn onDone);
    NamProvider namProvider_;
    QNetworkAccessManager* ownedNam_ = nullptr;
};

/// Async multi-provider weather client (Open-Meteo, MET Norway, plugins) with cache and fallback.
class WeatherManager : public QObject {
    Q_OBJECT

public:
    explicit WeatherManager(std::unique_ptr<IWeatherFetcher> fetcher = nullptr, QObject* parent = nullptr);

    void registerIpc(ipc::IpcServer& server);
    static std::string buildOpenMeteoUrl(double latitude, double longitude);
    static std::string buildMetNoUrl(double latitude, double longitude);
    static bool convertMetNoToOpenMeteo(
        std::string_view metNoJson, double latitude, double longitude, std::string& openMeteoJsonOut, std::string* errOut = nullptr);

private:
    struct CacheEntry {
        int64_t expiresMs = 0;
        std::string source;
        std::string forecastJson;
    };

    void handleGet(ipc::ConnWriter& conn, const ipc::Request& req);
    void replyForecast(
        ipc::IpcServer& server,
        uint64_t connId,
        const ipc::RequestId& reqId,
        const std::string& source,
        std::string_view forecastJson);

    std::unique_ptr<IWeatherFetcher> fetcher_;
    std::unordered_map<std::string, CacheEntry> cache_;
    ipc::IpcServer* ipcServer_ = nullptr;
};

}  // namespace dms::weather
