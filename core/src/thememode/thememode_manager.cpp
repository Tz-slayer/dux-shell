#include "thememode/thememode_manager.hpp"

#include <QDateTime>
#include <QTime>
#include <QTimeZone>

#include <algorithm>
#include <chrono>
#include <mutex>

namespace dms::thememode {

namespace {

int64_t systemNowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::string formatIso8601Utc(int64_t ms) {
    if (ms <= 0) {
        return "1970-01-01T00:00:00Z";
    }
    return QDateTime::fromMSecsSinceEpoch(ms, QTimeZone::UTC).toString(Qt::ISODate).toStdString();
}

}  // namespace

ThemeModeManager::ThemeModeManager(ClockFn nowMs, QObject* parent)
    : QObject(parent), nowMs_(nowMs ? std::move(nowMs) : ClockFn(systemNowMs)) {
    transitionTimer_.setSingleShot(true);
    connect(&transitionTimer_, &QTimer::timeout, this, [this]() { recomputeAndArm(true); });
    recomputeAndArm(false);
}

bool ThemeModeManager::evaluateIsLightAtMinutes(int nowMin, int startMin, int endMin) noexcept {
    if (startMin == endMin) {
        return true;
    }
    if (startMin < endMin) {
        return nowMin >= startMin && nowMin < endMin;
    }
    // Wrap across midnight (e.g. light 20:00 -> 06:00).
    return nowMin >= startMin || nowMin < endMin;
}

void ThemeModeManager::recomputeAndArm(bool forcePublish) {
    const int64_t now = nowMs_();
    const QDateTime dt = QDateTime::fromMSecsSinceEpoch(now, QTimeZone::systemTimeZone());
    const int nowMin = dt.time().hour() * 60 + dt.time().minute();

    bool changed = false;
    bool armed = false;
    int64_t delayMs = 0;

    {
        std::unique_lock lock(mu_);
        const int startMin = state_.config.startHour * 60 + state_.config.startMinute;
        const int endMin = state_.config.endHour * 60 + state_.config.endMinute;
        const bool nextLight = evaluateIsLightAtMinutes(nowMin, startMin, endMin);

        QDateTime nextTrans = dt;
        const int targetMin = nextLight ? endMin : startMin;
        const QTime targetTime(targetMin / 60, targetMin % 60, 0);
        nextTrans.setTime(targetTime);
        if (nextTrans <= dt) {
            nextTrans = nextTrans.addDays(1);
        }
        const int64_t nextTransMs = nextTrans.toMSecsSinceEpoch();

        if (state_.isLight != nextLight || state_.nextTransitionMs != nextTransMs) {
            state_.isLight = nextLight;
            state_.nextTransitionMs = nextTransMs;
            changed = true;
        }
        if (state_.config.enabled && nextTransMs > now) {
            delayMs = std::min<int64_t>(nextTransMs - now, 24LL * 3600LL * 1000LL);
            armed = true;
        }
    }

    if (armed) {
        transitionTimer_.start(static_cast<int>(delayMs));
    } else {
        transitionTimer_.stop();
    }

    if ((changed || forcePublish) && ipcServer_ != nullptr) {
        const State st = getState();
        ipcServer_->publishEvent("theme.auto", [&st](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            serializeState(doc, obj, st);
            return obj;
        });
    }
}

State ThemeModeManager::getState() const {
    std::shared_lock lock(mu_);
    return state_;
}

bool ThemeModeManager::setEnabled(bool enabled) {
    {
        std::unique_lock lock(mu_);
        state_.config.enabled = enabled;
    }
    recomputeAndArm(true);
    return true;
}

bool ThemeModeManager::setMode(const std::string& mode, std::string* errOut) {
    if (mode != "time" && mode != "location") {
        if (errOut != nullptr) {
            *errOut = "invalid mode: " + mode;
        }
        return false;
    }
    {
        std::unique_lock lock(mu_);
        state_.config.mode = mode;
    }
    recomputeAndArm(true);
    return true;
}

bool ThemeModeManager::setSchedule(
    int startHour, int startMinute, int endHour, int endMinute, std::string* errOut) {
    if (startHour < 0 || startHour > 23 || endHour < 0 || endHour > 23 ||
        startMinute < 0 || startMinute > 59 || endMinute < 0 || endMinute > 59) {
        if (errOut != nullptr) {
            *errOut = "invalid schedule time";
        }
        return false;
    }
    {
        std::unique_lock lock(mu_);
        state_.config.startHour = startHour;
        state_.config.startMinute = startMinute;
        state_.config.endHour = endHour;
        state_.config.endMinute = endMinute;
    }
    recomputeAndArm(true);
    return true;
}

bool ThemeModeManager::setLocation(double lat, double lon, std::string* errOut) {
    if (lat < -90.0 || lat > 90.0 || lon < -180.0 || lon > 180.0) {
        if (errOut != nullptr) {
            *errOut = "invalid coordinates";
        }
        return false;
    }
    {
        std::unique_lock lock(mu_);
        state_.config.latitude = lat;
        state_.config.longitude = lon;
    }
    recomputeAndArm(true);
    return true;
}

bool ThemeModeManager::setUseIPLocation(bool use) {
    {
        std::unique_lock lock(mu_);
        state_.config.useIPLocation = use;
    }
    recomputeAndArm(true);
    return true;
}

void ThemeModeManager::trigger() {
    recomputeAndArm(true);
}

void ThemeModeManager::serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const State& st) {
    yyjson_mut_val* cfg = doc.newObj();
    doc.addBool(cfg, "enabled", st.config.enabled);
    doc.addStr(cfg, "mode", st.config.mode);
    doc.addInt(cfg, "startHour", st.config.startHour);
    doc.addInt(cfg, "startMinute", st.config.startMinute);
    doc.addInt(cfg, "endHour", st.config.endHour);
    doc.addInt(cfg, "endMinute", st.config.endMinute);
    if (st.config.latitude.has_value()) {
        doc.addDouble(cfg, "latitude", *st.config.latitude);
    }
    if (st.config.longitude.has_value()) {
        doc.addDouble(cfg, "longitude", *st.config.longitude);
    }
    doc.addBool(cfg, "useIPLocation", st.config.useIPLocation);
    doc.addDouble(cfg, "elevationTwilight", st.config.elevationTwilight);
    doc.addDouble(cfg, "elevationDaylight", st.config.elevationDaylight);
    doc.addVal(obj, "config", cfg);

    doc.addBool(obj, "isLight", st.isLight);
    doc.addStr(obj, "nextTransition", formatIso8601Utc(st.nextTransitionMs));
}

void ThemeModeManager::registerIpc(ipc::IpcServer& server) {
    ipcServer_ = &server;
    server.addCapability("theme.auto");
    server.registerSubscriptionService("theme.auto", [this](ipc::JsonMutDoc& doc) {
        const State st = getState();
        yyjson_mut_val* obj = doc.newObj();
        serializeState(doc, obj, st);
        return obj;
    });

    server.router().handlePrefix("theme.auto.", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        if (req.method == "theme.auto.getState") {
            const State st = getState();
            conn.respondWith(req.id, [&st](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                serializeState(doc, obj, st);
                return obj;
            });
            return;
        }
        if (req.method == "theme.auto.trigger") {
            trigger();
            conn.respondSuccess(req.id, "triggered");
            return;
        }

        std::string err;
        bool ok = false;
        if (req.method == "theme.auto.setEnabled") {
            const auto en = ipc::json::getBool(req.params, "enabled");
            if (!en.has_value()) {
                conn.respondError(req.id, "enabled is required");
                return;
            }
            ok = setEnabled(*en);
        } else if (req.method == "theme.auto.setMode") {
            const auto mode = ipc::json::getStr(req.params, "mode");
            if (!mode.has_value()) {
                conn.respondError(req.id, "mode is required");
                return;
            }
            ok = setMode(std::string(*mode), &err);
        } else if (req.method == "theme.auto.setSchedule") {
            const auto sh = ipc::json::getInt(req.params, "startHour");
            const auto sm = ipc::json::getInt(req.params, "startMinute");
            const auto eh = ipc::json::getInt(req.params, "endHour");
            const auto em = ipc::json::getInt(req.params, "endMinute");
            if (!sh || !sm || !eh || !em) {
                conn.respondError(req.id, "startHour, startMinute, endHour, endMinute are required");
                return;
            }
            ok = setSchedule(static_cast<int>(*sh), static_cast<int>(*sm), static_cast<int>(*eh), static_cast<int>(*em), &err);
        } else if (req.method == "theme.auto.setLocation") {
            const auto lat = ipc::json::getDouble(req.params, "latitude");
            const auto lon = ipc::json::getDouble(req.params, "longitude");
            if (!lat || !lon) {
                conn.respondError(req.id, "latitude and longitude are required");
                return;
            }
            ok = setLocation(*lat, *lon, &err);
        } else if (req.method == "theme.auto.setUseIPLocation") {
            const auto use = ipc::json::getBool(req.params, "useIPLocation");
            if (!use.has_value()) {
                conn.respondError(req.id, "useIPLocation is required");
                return;
            }
            ok = setUseIPLocation(*use);
        } else {
            conn.respondError(req.id, "unknown method: " + std::string(req.method));
            return;
        }

        if (!ok) {
            conn.respondError(req.id, err);
            return;
        }
        conn.respondSuccess(req.id);
    });
}

}  // namespace dms::thememode
