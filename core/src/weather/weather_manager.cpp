#include "weather/weather_manager.hpp"

#include <QDateTime>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QTimeZone>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <numbers>
#include <optional>
#include <unordered_set>

namespace fs = std::filesystem;

namespace dms::weather {

namespace {

constexpr int64_t kCacheTtlMs = 5LL * 60LL * 1000LL;
constexpr int kProviderTimeoutMs = 8000;
constexpr qint64 kMaxResponseBytes = 2LL * 1024LL * 1024LL;
constexpr const char* kUserAgent =
    "Dux Modular Shell Weather Widget (+https://github.com/duxlabs-dev/dux-shell)";

int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

std::string cacheKey(double lat, double lon, const std::vector<std::string>& providers) {
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%.2f,%.2f", lat, lon);
    std::string key(buf);
    for (const auto& p : providers) {
        key.push_back('|');
        key.append(p);
    }
    return key;
}

bool isSafePluginId(std::string_view id) noexcept {
    if (id.empty() || id.find("..") != std::string_view::npos) {
        return false;
    }
    for (char c : id) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (std::isalnum(uc) == 0 && c != '-' && c != '_' && c != '.') {
            return false;
        }
    }
    return true;
}

std::vector<std::string> loadPluginWeatherCommand(const std::string& pluginId) {
    if (!isSafePluginId(pluginId)) {
        return {};
    }
    std::vector<fs::path> roots;
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg != nullptr && xdg[0] != '\0') {
        roots.emplace_back(fs::path(xdg) / "dms" / "plugins");
    } else if (const char* home = std::getenv("HOME"); home != nullptr && home[0] != '\0') {
        roots.emplace_back(fs::path(home) / ".config" / "dms" / "plugins");
    }
    roots.emplace_back("/etc/xdg/quickshell/dms-plugins");

    for (const auto& root : roots) {
        const fs::path manifestPath = root / pluginId / "plugin.json";
        std::error_code ec;
        if (!fs::exists(manifestPath, ec)) {
            continue;
        }
        std::ifstream in(manifestPath, std::ios::binary);
        if (!in) {
            continue;
        }
        const std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        auto doc = ipc::JsonDoc::parse(raw);
        if (!doc.valid() || !yyjson_is_obj(doc.root())) {
            continue;
        }
        yyjson_val* w = yyjson_obj_get(doc.root(), "weather");
        if (w == nullptr || !yyjson_is_obj(w)) {
            continue;
        }
        yyjson_val* cmd = yyjson_obj_get(w, "command");
        if (cmd == nullptr || !yyjson_is_arr(cmd)) {
            continue;
        }
        std::vector<std::string> argv;
        size_t idx = 0, max = 0;
        yyjson_val* item = nullptr;
        yyjson_arr_foreach(cmd, idx, max, item) {
            if (yyjson_is_str(item)) {
                argv.emplace_back(yyjson_get_str(item), yyjson_get_len(item));
            }
        }
        if (!argv.empty()) {
            return argv;
        }
    }
    return {};
}

// SunCalc formulas matching dux-go/weather/sun.go.
constexpr double kRad = std::numbers::pi / 180.0;
constexpr double kDayMillis = 86400000.0;
constexpr double kJ1970 = 2440588.0;
constexpr double kJ2000 = 2451545.0;
constexpr double kJ0 = 0.0009;
constexpr double kObliquity = kRad * 23.4397;
constexpr double kHorizon = -0.833 * kRad;

double toDays(qint64 unixMs) {
    return static_cast<double>(unixMs) / kDayMillis - 0.5 + kJ1970 - kJ2000;
}

qint64 fromJulian(double j) {
    return static_cast<qint64>((j + 0.5 - kJ1970) * kDayMillis);
}

double solarMeanAnomaly(double d) {
    return kRad * (357.5291 + 0.98560028 * d);
}

double eclipticLongitude(double m) {
    const double center = kRad * (1.9148 * std::sin(m) + 0.02 * std::sin(2.0 * m) + 0.0003 * std::sin(3.0 * m));
    return m + center + kRad * 102.9372 + std::numbers::pi;
}

double declination(double l) {
    return std::asin(std::sin(kObliquity) * std::sin(l));
}

double rightAscension(double l) {
    return std::atan2(std::sin(l) * std::cos(kObliquity), std::cos(l));
}

double siderealTime(double d, double lw) {
    return kRad * (280.16 + 360.9856235 * d) - lw;
}

double sunAltitude(qint64 unixMs, double lat, double lon) {
    const double lw = kRad * -lon;
    const double phi = kRad * lat;
    const double d = toDays(unixMs);
    const double l = eclipticLongitude(solarMeanAnomaly(d));
    const double ha = siderealTime(d, lw) - rightAscension(l);
    const double dec = declination(l);
    return std::asin(std::sin(phi) * std::sin(dec) + std::cos(phi) * std::cos(dec) * std::cos(ha));
}

bool sunUp(qint64 unixMs, double lat, double lon) {
    return sunAltitude(unixMs, lat, lon) > kHorizon;
}

double solarTransit(double ds, double m, double l) {
    return kJ2000 + ds + 0.0053 * std::sin(m) - 0.0069 * std::sin(2.0 * l);
}

std::pair<QString, QString> computeSunriseSunset(const QDate& day, double lat, double lon) {
    const QDateTime noonLocal(day, QTime(12, 0), QTimeZone::systemTimeZone());
    const QDateTime dayStart(day, QTime(0, 0), QTimeZone::systemTimeZone());
    const QDateTime nextStart(day.addDays(1), QTime(0, 0), QTimeZone::systemTimeZone());

    const double lw = kRad * -lon;
    const double phi = kRad * lat;
    const double d = toDays(noonLocal.toMSecsSinceEpoch());
    const double cycle = std::floor(d - kJ0 - lw / (2.0 * std::numbers::pi) + 0.5);
    const double ds = kJ0 + lw / (2.0 * std::numbers::pi) + cycle;
    const double m = solarMeanAnomaly(ds);
    const double l = eclipticLongitude(m);
    const double dec = declination(l);
    const double noonJ = solarTransit(ds, m, l);

    const double cosH = (std::sin(kHorizon) - std::sin(phi) * std::sin(dec)) / (std::cos(phi) * std::cos(dec));
    if (cosH < -1.0 || cosH > 1.0 || std::isnan(cosH)) {
        const QString s0 = dayStart.toString(QStringLiteral("yyyy-MM-ddTHH:mm"));
        if (sunUp(fromJulian(noonJ), lat, lon)) {
            return {s0, nextStart.toString(QStringLiteral("yyyy-MM-ddTHH:mm"))};
        }
        return {s0, s0};
    }

    const double hourAngle = std::acos(cosH);
    const double setJ = solarTransit(kJ0 + (hourAngle + lw) / (2.0 * std::numbers::pi) + cycle, m, l);
    const double riseJ = noonJ - (setJ - noonJ);
    const QString riseStr = QDateTime::fromMSecsSinceEpoch(fromJulian(riseJ), QTimeZone::systemTimeZone())
                                .toString(QStringLiteral("yyyy-MM-ddTHH:mm"));
    const QString setStr = QDateTime::fromMSecsSinceEpoch(fromJulian(setJ), QTimeZone::systemTimeZone())
                               .toString(QStringLiteral("yyyy-MM-ddTHH:mm"));
    return {riseStr, setStr};
}

std::optional<double> metnoWmoCode(std::string_view symbol) {
    if (symbol.empty()) {
        return std::nullopt;
    }
    const size_t us = symbol.find('_');
    const std::string_view base = (us == std::string_view::npos) ? symbol : symbol.substr(0, us);
    if (base.find("thunder") != std::string_view::npos) {
        return 95.0;
    }
    if (base == "clearsky") return 0.0;
    if (base == "fair") return 1.0;
    if (base == "partlycloudy") return 2.0;
    if (base == "cloudy") return 3.0;
    if (base == "fog") return 45.0;
    if (base == "lightrainshowers" || base == "lightsleetshowers" || base == "sleetshowers") return 80.0;
    if (base == "rainshowers") return 81.0;
    if (base == "heavyrainshowers" || base == "heavysleetshowers") return 82.0;
    if (base == "lightrain") return 61.0;
    if (base == "rain") return 63.0;
    if (base == "heavyrain") return 65.0;
    if (base == "lightsleet" || base == "sleet") return 66.0;
    if (base == "heavysleet") return 67.0;
    if (base == "lightsnowshowers" || base == "snowshowers") return 85.0;
    if (base == "heavysnowshowers") return 86.0;
    if (base == "lightsnow") return 71.0;
    if (base == "snow") return 73.0;
    if (base == "heavysnow") return 75.0;
    return std::nullopt;
}

std::optional<double> getNumOpt(yyjson_val* obj, const char* key) {
    if (obj == nullptr || !yyjson_is_obj(obj)) {
        return std::nullopt;
    }
    yyjson_val* v = yyjson_obj_get(obj, key);
    if (v == nullptr || !yyjson_is_num(v)) {
        return std::nullopt;
    }
    return yyjson_get_num(v);
}

struct MetNoStep {
    QDateTime localAt;
    std::optional<double> temp;
    std::optional<double> apparentTemp;
    std::optional<double> humidity;
    std::optional<double> dewPoint;
    std::optional<double> windKmh;
    std::optional<double> windDir;
    std::optional<double> code1h;
    std::optional<double> code6h;
    std::optional<double> code12h;
    std::optional<double> pop1h;
    std::optional<double> pop6h;
    std::optional<double> sixMaxTemp;
    std::optional<double> sixMinTemp;

    std::optional<double> bestCode() const {
        if (code1h) return code1h;
        if (code6h) return code6h;
        return std::nullopt;
    }

    std::optional<double> daySummaryCode() const {
        if (code12h) return code12h;
        if (code6h) return code6h;
        return code1h;
    }

    std::optional<double> bestPop() const {
        if (pop1h) return pop1h;
        return pop6h;
    }
};

void addOptDoubleOrNull(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const char* key, std::optional<double> v) {
    if (v.has_value()) {
        doc.addDouble(obj, key, *v);
    } else {
        yyjson_mut_val* k = yyjson_mut_strcpy(doc.raw(), key);
        yyjson_mut_obj_add(obj, k, yyjson_mut_null(doc.raw()));
    }
}

void arrAddOptDoubleOrNull(ipc::JsonMutDoc& doc, yyjson_mut_val* arr, std::optional<double> v) {
    if (v.has_value()) {
        yyjson_mut_arr_add_real(doc.raw(), arr, *v);
    } else {
        yyjson_mut_arr_add_null(doc.raw(), arr);
    }
}

bool isValidForecastRoot(yyjson_val* root) {
    if (root == nullptr || !yyjson_is_obj(root)) {
        return false;
    }
    yyjson_val* cur = yyjson_obj_get(root, "current");
    yyjson_val* hourly = yyjson_obj_get(root, "hourly");
    yyjson_val* daily = yyjson_obj_get(root, "daily");
    if (!cur || !yyjson_is_obj(cur) || !hourly || !yyjson_is_obj(hourly) || !daily || !yyjson_is_obj(daily)) {
        return false;
    }
    yyjson_val* hTime = yyjson_obj_get(hourly, "time");
    yyjson_val* dTime = yyjson_obj_get(daily, "time");
    return hTime != nullptr && yyjson_is_arr(hTime) && yyjson_arr_size(hTime) > 0 &&
           dTime != nullptr && yyjson_is_arr(dTime) && yyjson_arr_size(dTime) > 0;
}

}  // namespace

QtWeatherFetcher::QtWeatherFetcher(NamProvider namProvider, QObject* parent)
    : QObject(parent), namProvider_(std::move(namProvider)) {}

QNetworkAccessManager* QtWeatherFetcher::ensureNam() {
    if (namProvider_) {
        return namProvider_();
    }
    if (ownedNam_ == nullptr) {
        ownedNam_ = new QNetworkAccessManager(this);
    }
    return ownedNam_;
}

void QtWeatherFetcher::fetchUrl(
    const std::string& url, DoneFn onDone, bool convertMetNo, double lat, double lon) {
    QNetworkRequest req(QUrl(QString::fromStdString(url)));
    req.setRawHeader("User-Agent", kUserAgent);
    req.setRawHeader("Accept", "application/json");
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(kProviderTimeoutMs);

    QNetworkAccessManager* nam = ensureNam();
    QNetworkReply* reply = nam->get(req);
    connect(reply, &QNetworkReply::finished, this, [reply, cb = std::move(onDone), convertMetNo, lat, lon]() {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            cb(false, reply->errorString().toStdString());
            return;
        }
        const QByteArray raw = reply->readAll();
        if (raw.size() > kMaxResponseBytes) {
            cb(false, "weather response too large");
            return;
        }
        if (!convertMetNo) {
            cb(true, raw.toStdString());
            return;
        }
        std::string converted, err;
        if (!WeatherManager::convertMetNoToOpenMeteo(
                std::string_view(raw.constData(), static_cast<size_t>(raw.size())), lat, lon, converted, &err)) {
            cb(false, err.empty() ? "invalid MET Norway payload" : err);
            return;
        }
        cb(true, std::move(converted));
    });
}

void QtWeatherFetcher::fetchPlugin(
    const std::string& pluginId, double latitude, double longitude, DoneFn onDone) {
    const std::vector<std::string> argv = loadPluginWeatherCommand(pluginId);
    if (argv.empty()) {
        onDone(false, "unknown weather plugin: " + pluginId);
        return;
    }

    auto* proc = new QProcess(this);
    auto* timeout = new QTimer(proc);
    timeout->setSingleShot(true);
    timeout->setInterval(kProviderTimeoutMs);

    auto doneFlag = std::make_shared<bool>(false);
    auto finish = [proc, timeout, doneFlag, cb = std::move(onDone)](bool ok, std::string payload) {
        if (*doneFlag) {
            return;
        }
        *doneFlag = true;
        timeout->stop();
        proc->deleteLater();
        cb(ok, std::move(payload));
    };

    connect(timeout, &QTimer::timeout, proc, [proc, finish]() {
        proc->kill();
        finish(false, "weather plugin timed out");
    });

    connect(proc, &QProcess::errorOccurred, proc, [proc, finish](QProcess::ProcessError) {
        finish(false, proc->errorString().toStdString());
    });

    connect(
        proc,
        qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
        proc,
        [proc, finish](int code, QProcess::ExitStatus status) {
            const QByteArray stdoutBytes = proc->readAllStandardOutput();
            const QByteArray stderrBytes = proc->readAllStandardError();
            if (status != QProcess::NormalExit || code != 0) {
                const QByteArray trimmedErr = stderrBytes.trimmed();
                finish(false, trimmedErr.isEmpty() ? ("plugin exit " + std::to_string(code)) : trimmedErr.toStdString());
                return;
            }
            if (stdoutBytes.size() > kMaxResponseBytes) {
                finish(false, "weather plugin response too large");
                return;
            }
            finish(true, stdoutBytes.trimmed().toStdString());
        });

    QStringList qArgs;
    for (size_t i = 1; i < argv.size(); ++i) {
        qArgs << QString::fromStdString(argv[i]);
    }
    proc->start(QString::fromStdString(argv[0]), qArgs);
    if (!proc->waitForStarted(1500)) {
        finish(false, "failed to start weather plugin: " + argv[0]);
        return;
    }

    ipc::JsonMutDoc qdoc;
    yyjson_mut_val* root = qdoc.setRootObj();
    qdoc.addDouble(root, "latitude", latitude);
    qdoc.addDouble(root, "longitude", longitude);
    const std::string query = qdoc.toNdjson();
    proc->write(query.data(), static_cast<qint64>(query.size()));
    proc->closeWriteChannel();
    timeout->start();
}

void QtWeatherFetcher::fetchOpenMeteo(double latitude, double longitude, DoneFn onDone) {
    fetchUrl(WeatherManager::buildOpenMeteoUrl(latitude, longitude), std::move(onDone));
}

void QtWeatherFetcher::fetchProvider(
    const std::string& provider, double latitude, double longitude, DoneFn onDone) {
    if (provider == "openmeteo") {
        fetchOpenMeteo(latitude, longitude, std::move(onDone));
        return;
    }
    if (provider == "metno") {
        fetchUrl(WeatherManager::buildMetNoUrl(latitude, longitude), std::move(onDone), true, latitude, longitude);
        return;
    }
    if (provider.starts_with("plugin_")) {
        fetchPlugin(provider.substr(7), latitude, longitude, std::move(onDone));
        return;
    }
    onDone(false, "unknown weather provider: " + provider);
}

WeatherManager::WeatherManager(std::unique_ptr<IWeatherFetcher> fetcher, QObject* parent)
    : QObject(parent),
      fetcher_(fetcher ? std::move(fetcher) : std::make_unique<QtWeatherFetcher>()) {}

std::string WeatherManager::buildOpenMeteoUrl(double latitude, double longitude) {
    char url[768];
    std::snprintf(
        url,
        sizeof(url),
        "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
        "&current=temperature_2m,relative_humidity_2m,apparent_temperature,is_day,precipitation,"
        "weather_code,surface_pressure,wind_speed_10m,wind_direction_10m"
        "&hourly=temperature_2m,weather_code,precipitation_probability,wind_speed_10m,"
        "apparent_temperature,relative_humidity_2m,surface_pressure,visibility,cloud_cover,uv_index,dew_point_2m"
        "&daily=sunrise,sunset,moonrise,moonset,temperature_2m_max,temperature_2m_min,"
        "weather_code,precipitation_probability_max"
        "&timezone=auto&forecast_days=7",
        latitude,
        longitude);
    return url;
}

std::string WeatherManager::buildMetNoUrl(double latitude, double longitude) {
    char url[256];
    std::snprintf(
        url,
        sizeof(url),
        "https://api.met.no/weatherapi/locationforecast/2.0/complete?lat=%.4f&lon=%.4f",
        latitude,
        longitude);
    return url;
}

bool WeatherManager::convertMetNoToOpenMeteo(
    std::string_view metNoJson,
    double latitude,
    double longitude,
    std::string& openMeteoJsonOut,
    std::string* errOut) {
    auto doc = ipc::JsonDoc::parse(metNoJson);
    if (!doc.valid() || !yyjson_is_obj(doc.root())) {
        if (errOut != nullptr) *errOut = "invalid MET Norway JSON";
        return false;
    }
    yyjson_val* props = yyjson_obj_get(doc.root(), "properties");
    yyjson_val* ts = props != nullptr ? yyjson_obj_get(props, "timeseries") : nullptr;
    if (ts == nullptr || !yyjson_is_arr(ts) || yyjson_arr_size(ts) == 0) {
        if (errOut != nullptr) *errOut = "MET Norway returned no timeseries";
        return false;
    }

    auto parsePeriod = [](yyjson_val* dataObj, const char* key, std::optional<double>& codeOut,
                          std::optional<double>& popOut, std::optional<double>* maxT = nullptr,
                          std::optional<double>* minT = nullptr) {
        yyjson_val* p = yyjson_obj_get(dataObj, key);
        if (p == nullptr || !yyjson_is_obj(p)) return;
        if (yyjson_val* sum = yyjson_obj_get(p, "summary")) {
            if (auto sym = ipc::json::getStr(sum, "symbol_code")) {
                codeOut = metnoWmoCode(*sym);
            }
        }
        if (yyjson_val* det = yyjson_obj_get(p, "details")) {
            popOut = getNumOpt(det, "probability_of_precipitation");
            if (maxT != nullptr) *maxT = getNumOpt(det, "air_temperature_max");
            if (minT != nullptr) *minT = getNumOpt(det, "air_temperature_min");
        }
    };

    std::vector<MetNoStep> series;
    series.reserve(yyjson_arr_size(ts));
    size_t idx = 0, max = 0;
    yyjson_val* item = nullptr;
    yyjson_arr_foreach(ts, idx, max, item) {
        if (!yyjson_is_obj(item)) continue;
        auto timeStr = ipc::json::getStr(item, "time");
        if (!timeStr.has_value()) continue;
        const QDateTime dt = QDateTime::fromString(
            QString::fromUtf8(timeStr->data(), static_cast<qsizetype>(timeStr->size())), Qt::ISODate);
        if (!dt.isValid()) continue;

        MetNoStep step;
        step.localAt = dt.toTimeZone(QTimeZone::systemTimeZone());
        if (yyjson_val* dataObj = yyjson_obj_get(item, "data"); dataObj != nullptr && yyjson_is_obj(dataObj)) {
            if (yyjson_val* inst = yyjson_obj_get(dataObj, "instant")) {
                if (yyjson_val* det = yyjson_obj_get(inst, "details")) {
                    step.temp = getNumOpt(det, "air_temperature");
                    step.apparentTemp = getNumOpt(det, "apparent_air_temperature");
                    step.humidity = getNumOpt(det, "relative_humidity");
                    step.dewPoint = getNumOpt(det, "dew_point_temperature");
                    if (auto ws = getNumOpt(det, "wind_speed")) {
                        step.windKmh = *ws * 3.6;
                    }
                    step.windDir = getNumOpt(det, "wind_from_direction");
                }
            }
            std::optional<double> dummyPop;
            parsePeriod(dataObj, "next_1_hours", step.code1h, step.pop1h);
            parsePeriod(dataObj, "next_6_hours", step.code6h, step.pop6h, &step.sixMaxTemp, &step.sixMinTemp);
            parsePeriod(dataObj, "next_12_hours", step.code12h, dummyPop);
        }
        series.push_back(std::move(step));
    }

    if (series.empty()) {
        if (errOut != nullptr) *errOut = "MET Norway returned no valid timeseries entries";
        return false;
    }

    const QDateTime nowLocal = QDateTime::currentDateTime();
    const int utcOffsetSec = nowLocal.offsetFromUtc();
    const QString tzName = QString::fromUtf8(QTimeZone::systemTimeZoneId());

    const MetNoStep* curStep = &series.front();
    for (const auto& s : series) {
        if (s.localAt <= nowLocal && nowLocal < s.localAt.addSecs(3600)) {
            curStep = &s;
            break;
        }
    }

    ipc::JsonMutDoc outDoc;
    yyjson_mut_val* root = outDoc.setRootObj();
    outDoc.addDouble(root, "latitude", latitude);
    outDoc.addDouble(root, "longitude", longitude);
    outDoc.addStr(root, "timezone", tzName.toStdString());
    outDoc.addInt(root, "utc_offset_seconds", utcOffsetSec);

    yyjson_mut_val* cur = yyjson_mut_obj_add_obj(outDoc.raw(), root, "current");
    outDoc.addStr(cur, "time", curStep->localAt.toString(QStringLiteral("yyyy-MM-ddTHH:mm")).toStdString());
    addOptDoubleOrNull(outDoc, cur, "temperature_2m", curStep->temp);
    addOptDoubleOrNull(outDoc, cur, "apparent_temperature", curStep->apparentTemp);
    addOptDoubleOrNull(outDoc, cur, "relative_humidity_2m", curStep->humidity);
    outDoc.addDouble(cur, "is_day", sunUp(nowLocal.toMSecsSinceEpoch(), latitude, longitude) ? 1.0 : 0.0);
    addOptDoubleOrNull(outDoc, cur, "weather_code", curStep->bestCode());
    addOptDoubleOrNull(outDoc, cur, "wind_speed_10m", curStep->windKmh);
    addOptDoubleOrNull(outDoc, cur, "wind_direction_10m", curStep->windDir);

    // Build contiguous hourly array from local midnight of first step.
    std::unordered_map<qint64, const MetNoStep*> hourMap;
    hourMap.emplace(series[0].localAt.toSecsSinceEpoch(), &series[0]);
    QDateTime lastHour = series[0].localAt;
    for (size_t i = 1; i < series.size(); ++i) {
        if (series[i - 1].localAt.secsTo(series[i].localAt) != 3600) {
            break;
        }
        hourMap.emplace(series[i].localAt.toSecsSinceEpoch(), &series[i]);
        lastHour = series[i].localAt;
    }

    yyjson_mut_val* hourly = yyjson_mut_obj_add_obj(outDoc.raw(), root, "hourly");
    yyjson_mut_val* hTime = yyjson_mut_obj_add_arr(outDoc.raw(), hourly, "time");
    yyjson_mut_val* hTemp = yyjson_mut_obj_add_arr(outDoc.raw(), hourly, "temperature_2m");
    yyjson_mut_val* hApp = yyjson_mut_obj_add_arr(outDoc.raw(), hourly, "apparent_temperature");
    yyjson_mut_val* hHum = yyjson_mut_obj_add_arr(outDoc.raw(), hourly, "relative_humidity_2m");
    yyjson_mut_val* hDew = yyjson_mut_obj_add_arr(outDoc.raw(), hourly, "dew_point_2m");
    yyjson_mut_val* hWind = yyjson_mut_obj_add_arr(outDoc.raw(), hourly, "wind_speed_10m");
    yyjson_mut_val* hCode = yyjson_mut_obj_add_arr(outDoc.raw(), hourly, "weather_code");
    yyjson_mut_val* hPop = yyjson_mut_obj_add_arr(outDoc.raw(), hourly, "precipitation_probability");
    yyjson_mut_val* hIsDay = yyjson_mut_obj_add_arr(outDoc.raw(), hourly, "is_day");

    const QDateTime firstMidnight(series[0].localAt.date(), QTime(0, 0), QTimeZone::systemTimeZone());
    for (QDateTime t = firstMidnight; t <= lastHour; t = t.addSecs(3600)) {
        const auto it = hourMap.find(t.toSecsSinceEpoch());
        const MetNoStep* st = (it != hourMap.end()) ? it->second : &series[0];
        outDoc.arrAddStr(hTime, t.toString(QStringLiteral("yyyy-MM-ddTHH:mm")).toStdString());
        arrAddOptDoubleOrNull(outDoc, hTemp, st->temp);
        arrAddOptDoubleOrNull(outDoc, hApp, st->apparentTemp);
        arrAddOptDoubleOrNull(outDoc, hHum, st->humidity);
        arrAddOptDoubleOrNull(outDoc, hDew, st->dewPoint);
        arrAddOptDoubleOrNull(outDoc, hWind, st->windKmh);
        arrAddOptDoubleOrNull(outDoc, hCode, st->bestCode());
        arrAddOptDoubleOrNull(outDoc, hPop, st->pop1h);
        yyjson_mut_arr_add_real(outDoc.raw(), hIsDay, sunUp(t.toMSecsSinceEpoch(), latitude, longitude) ? 1.0 : 0.0);
    }

    yyjson_mut_val* daily = yyjson_mut_obj_add_obj(outDoc.raw(), root, "daily");
    yyjson_mut_val* dTime = yyjson_mut_obj_add_arr(outDoc.raw(), daily, "time");
    yyjson_mut_val* dRise = yyjson_mut_obj_add_arr(outDoc.raw(), daily, "sunrise");
    yyjson_mut_val* dSet = yyjson_mut_obj_add_arr(outDoc.raw(), daily, "sunset");
    yyjson_mut_val* dMax = yyjson_mut_obj_add_arr(outDoc.raw(), daily, "temperature_2m_max");
    yyjson_mut_val* dMin = yyjson_mut_obj_add_arr(outDoc.raw(), daily, "temperature_2m_min");
    yyjson_mut_val* dCode = yyjson_mut_obj_add_arr(outDoc.raw(), daily, "weather_code");
    yyjson_mut_val* dPop = yyjson_mut_obj_add_arr(outDoc.raw(), daily, "precipitation_probability_max");

    const QDate firstDate = series.front().localAt.date();
    const QDate endDate = series.back().localAt.date();
    for (QDate d = firstDate; d <= endDate; d = d.addDays(1)) {
        std::vector<const MetNoStep*> daySteps;
        for (const auto& s : series) {
            if (s.localAt.date() == d) {
                daySteps.push_back(&s);
            }
        }
        const MetNoStep* summary = nullptr;
        for (const auto* s : daySteps) {
            if (s->localAt.time().hour() >= 6) {
                summary = s;
                break;
            }
        }
        if (summary == nullptr && d == firstDate && !daySteps.empty()) {
            summary = daySteps.front();
        }
        if (summary == nullptr) {
            break;
        }

        std::optional<double> maxTemp, minTemp, maxPop;
        auto accMax = [](std::optional<double>& dst, std::optional<double> val) {
            if (val && (!dst || *val > *dst)) dst = *val;
        };
        auto accMin = [](std::optional<double>& dst, std::optional<double> val) {
            if (val && (!dst || *val < *dst)) dst = *val;
        };
        for (const auto* s : daySteps) {
            accMax(maxTemp, s->temp);
            accMax(maxTemp, s->sixMaxTemp);
            accMin(minTemp, s->temp);
            accMin(minTemp, s->sixMinTemp);
            accMax(maxPop, s->bestPop());
        }

        const auto [riseStr, setStr] = computeSunriseSunset(d, latitude, longitude);
        outDoc.arrAddStr(dTime, d.toString(QStringLiteral("yyyy-MM-dd")).toStdString());
        outDoc.arrAddStr(dRise, riseStr.toStdString());
        outDoc.arrAddStr(dSet, setStr.toStdString());
        arrAddOptDoubleOrNull(outDoc, dMax, maxTemp);
        arrAddOptDoubleOrNull(outDoc, dMin, minTemp);
        arrAddOptDoubleOrNull(outDoc, dCode, summary->daySummaryCode());
        arrAddOptDoubleOrNull(outDoc, dPop, maxPop);
    }

    openMeteoJsonOut = outDoc.toNdjson();
    if (!openMeteoJsonOut.empty() && openMeteoJsonOut.back() == '\n') {
        openMeteoJsonOut.pop_back();
    }
    return true;
}

void WeatherManager::replyForecast(
    ipc::IpcServer& server,
    uint64_t connId,
    const ipc::RequestId& reqId,
    const std::string& source,
    std::string_view forecastJson) {
    ipc::JsonDoc parsed = ipc::JsonDoc::parse(forecastJson);
    if (!parsed.valid() || !yyjson_is_obj(parsed.root())) {
        server.respondAsyncError(connId, reqId, "invalid weather json payload");
        return;
    }

    server.respondAsync(connId, reqId, [&parsed, &source](ipc::JsonMutDoc& doc) {
        yyjson_mut_val* obj = doc.newObj();
        doc.addStr(obj, "source", source);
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
    if (std::abs(*lat) > 90.0 || std::abs(*lon) > 180.0 || std::isnan(*lat) || std::isnan(*lon)) {
        conn.respondError(req.id, "invalid weather location");
        return;
    }

    std::vector<std::string> providers;
    yyjson_val* provVal = (req.params != nullptr) ? yyjson_obj_get(req.params, "providers") : nullptr;
    if (provVal != nullptr && yyjson_is_arr(provVal)) {
        std::unordered_set<std::string> seen;
        size_t idx = 0, max = 0;
        yyjson_val* item = nullptr;
        yyjson_arr_foreach(provVal, idx, max, item) {
            if (!yyjson_is_str(item)) continue;
            const std::string id(yyjson_get_str(item), yyjson_get_len(item));
            if (!id.empty() && id != "openmeteo_air_quality" && seen.insert(id).second) {
                providers.push_back(id);
            }
        }
        if (providers.empty()) {
            providers.push_back("openmeteo");
        }
    } else {
        providers = {"openmeteo", "metno"};
    }

    const std::string key = cacheKey(*lat, *lon, providers);
    const int64_t now = nowMs();
    if (auto it = cache_.find(key); it != cache_.end() && it->second.expiresMs > now) {
        ipc::JsonDoc parsed = ipc::JsonDoc::parse(it->second.forecastJson);
        if (parsed.valid()) {
            const std::string src = it->second.source;
            conn.respondWith(req.id, [&parsed, &src](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                doc.addStr(obj, "source", src);
                doc.addVal(obj, "filled", doc.newArr());
                doc.addVal(obj, "forecast", yyjson_val_mut_copy(doc.raw(), parsed.root()));
                return obj;
            });
            return;
        }
    }

    struct ProviderSlot {
        std::string id;
        bool finished = false;
        bool ok = false;
        std::string payload;
    };
    struct PendingLookup {
        uint64_t cid = 0;
        ipc::RequestId rid;
        std::string cacheKeyStr;
        bool replied = false;
        std::vector<ProviderSlot> entries;
    };

    auto pending = std::make_shared<PendingLookup>();
    pending->cid = conn.connectionId();
    pending->rid = req.id;
    pending->cacheKeyStr = key;
    pending->entries.reserve(providers.size());
    for (const auto& p : providers) {
        pending->entries.push_back(ProviderSlot{p, false, false, {}});
    }

    for (size_t i = 0; i < providers.size(); ++i) {
        const std::string provId = providers[i];
        fetcher_->fetchProvider(provId, *lat, *lon, [this, pending, i](bool ok, std::string payload) {
            if (pending->replied || ipcServer_ == nullptr) {
                return;
            }
            auto& entry = pending->entries[i];
            entry.finished = true;
            if (ok) {
                auto parsed = ipc::JsonDoc::parse(payload);
                if (!parsed.valid() || !yyjson_is_obj(parsed.root()) ||
                    (!isValidForecastRoot(parsed.root()) && yyjson_obj_get(parsed.root(), "current") == nullptr)) {
                    entry.ok = false;
                    entry.payload = "invalid weather forecast payload";
                } else {
                    entry.ok = true;
                    entry.payload = std::move(payload);
                }
            } else {
                entry.ok = false;
                entry.payload = std::move(payload);
            }

            // Pick the highest-priority provider once all higher-priority entries have failed.
            bool allFinished = true;
            for (size_t k = 0; k < pending->entries.size(); ++k) {
                const auto& s = pending->entries[k];
                if (!s.finished) {
                    allFinished = false;
                    break;
                }
                if (s.ok) {
                    pending->replied = true;
                    cache_[pending->cacheKeyStr] =
                        CacheEntry{.expiresMs = nowMs() + kCacheTtlMs, .source = s.id, .forecastJson = s.payload};
                    replyForecast(*ipcServer_, pending->cid, pending->rid, s.id, s.payload);
                    return;
                }
            }

            if (allFinished) {
                pending->replied = true;
                std::string combined = "no weather forecast";
                for (size_t k = 0; k < pending->entries.size(); ++k) {
                    combined += (k == 0 ? ": " : "; ") + pending->entries[k].id + ": " + pending->entries[k].payload;
                }
                ipcServer_->respondAsyncError(pending->cid, pending->rid, combined);
            }
        });
    }
}

void WeatherManager::registerIpc(ipc::IpcServer& server) {
    ipcServer_ = &server;
    server.addCapability("weather");
    server.addCapability("weather.plugins");
    server.router().handlePrefix("weather.", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        if (req.method == "weather.get") {
            handleGet(conn, req);
            return;
        }
        conn.respondError(req.id, "unknown method: " + std::string(req.method));
    });
}

}  // namespace dms::weather
