#include "weather/weather_manager.hpp"

#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>

#include <chrono>
#include <cstdio>

namespace dms::weather {

namespace {

constexpr int64_t kCacheTtlMs = 5LL * 60LL * 1000LL;
constexpr const char* kUserAgent =
    "Dux Modular Shell Weather Widget (+https://github.com/duxlabs-dev/dux-shell)";

int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

std::string cacheKey(double lat, double lon) {
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%.2f,%.2f", lat, lon);
    return buf;
}

}  // namespace

QtWeatherFetcher::QtWeatherFetcher(QObject* parent) : QObject(parent) {}

void QtWeatherFetcher::fetchOpenMeteo(double latitude, double longitude, DoneFn onDone) {
    QNetworkRequest req(QUrl(QString::fromStdString(WeatherManager::buildOpenMeteoUrl(latitude, longitude))));
    req.setRawHeader("User-Agent", kUserAgent);
    req.setTransferTimeout(15000);

    QNetworkReply* reply = nam_.get(req);
    connect(reply, &QNetworkReply::finished, this, [reply, cb = std::move(onDone)]() {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            cb(false, reply->errorString().toStdString());
            return;
        }
        cb(true, reply->readAll().toStdString());
    });
}

WeatherManager::WeatherManager(std::unique_ptr<IWeatherFetcher> fetcher, QObject* parent)
    : QObject(parent),
      fetcher_(fetcher ? std::move(fetcher) : std::make_unique<QtWeatherFetcher>()) {}

std::string WeatherManager::buildOpenMeteoUrl(double latitude, double longitude) {
    char url[512];
    std::snprintf(
        url,
        sizeof(url),
        "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
        "&current=temperature_2m,relative_humidity_2m,apparent_temperature,is_day,precipitation,"
        "weather_code,cloud_cover,pressure_msl,surface_pressure,wind_speed_10m,wind_direction_10m"
        "&hourly=temperature_2m,weather_code,precipitation_probability,is_day"
        "&daily=weather_code,temperature_2m_max,temperature_2m_min,sunrise,sunset,precipitation_probability_max"
        "&timezone=auto&forecast_days=7",
        latitude,
        longitude);
    return url;
}

void WeatherManager::replyForecast(
    ipc::IpcServer& server, uint64_t connId, const ipc::RequestId& reqId, std::string_view forecastJson) {
    ipc::JsonDoc parsed = ipc::JsonDoc::parse(forecastJson);
    if (!parsed.valid() || !yyjson_is_obj(parsed.root())) {
        server.respondAsyncError(connId, reqId, "invalid weather json payload");
        return;
    }

    server.respondAsync(connId, reqId, [&parsed](ipc::JsonMutDoc& doc) {
        yyjson_mut_val* obj = doc.newObj();
        doc.addStaticStr(obj, "source", "open-meteo");
        yyjson_mut_val* filled = doc.newArr();
        doc.addVal(obj, "filled", filled);
        yyjson_mut_val* copiedForecast = yyjson_val_mut_copy(doc.raw(), parsed.root());
        doc.addVal(obj, "forecast", copiedForecast);
        return obj;
    });
}

void WeatherManager::handleGet(ipc::ConnWriter& conn, const ipc::Request& req) {
    const auto lat = ipc::json::getDouble(req.params, "latitude");
    const auto lon = ipc::json::getDouble(req.params, "longitude");
    if (!lat.has_value() || !lon.has_value()) {
        conn.respondError(req.id, "latitude and longitude are required");
        return;
    }

    const std::string key = cacheKey(*lat, *lon);
    const int64_t now = nowMs();
    if (auto it = cache_.find(key); it != cache_.end() && it->second.expiresMs > now) {
        ipc::JsonDoc parsed = ipc::JsonDoc::parse(it->second.forecastJson);
        if (parsed.valid()) {
            conn.respondWith(req.id, [&parsed](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                doc.addStaticStr(obj, "source", "open-meteo");
                doc.addVal(obj, "filled", doc.newArr());
                doc.addVal(obj, "forecast", yyjson_val_mut_copy(doc.raw(), parsed.root()));
                return obj;
            });
            return;
        }
    }

    const uint64_t cid = conn.connectionId();
    const ipc::RequestId rid = req.id;

    fetcher_->fetchOpenMeteo(*lat, *lon, [this, cid, rid, key](bool ok, std::string payload) {
        if (ipcServer_ == nullptr) {
            return;
        }
        if (!ok) {
            ipcServer_->respondAsyncError(cid, rid, payload);
            return;
        }
        cache_[key] = CacheEntry{.expiresMs = nowMs() + kCacheTtlMs, .forecastJson = payload};
        replyForecast(*ipcServer_, cid, rid, payload);
    });
}

void WeatherManager::registerIpc(ipc::IpcServer& server) {
    ipcServer_ = &server;
    server.addCapability("weather");
    server.router().handlePrefix("weather.", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        if (req.method == "weather.get") {
            handleGet(conn, req);
            return;
        }
        conn.respondError(req.id, "unknown method: " + std::string(req.method));
    });
}

}  // namespace dms::weather
