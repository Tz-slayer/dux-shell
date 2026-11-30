#include "wellbeing/wellbeing_manager.hpp"

#include <QDateTime>
#include <QTimeZone>
#include <sqlite3.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>

namespace fs = std::filesystem;

namespace dms::wellbeing {

namespace {

std::string defaultDbPath() {
    const char* data = std::getenv("XDG_DATA_HOME");
    std::string base = (data != nullptr && data[0] != '\0') ? data : "";
    if (base.empty()) {
        const char* home = std::getenv("HOME");
        base = (home != nullptr && home[0] != '\0') ? (std::string(home) + "/.local/share") : "/tmp";
    }
    return base + "/dms/wellbeing.db";
}

int64_t systemNowSec() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

}  // namespace

WellbeingManager::WellbeingManager(std::string dbPath, ClockFn nowSec, QObject* parent)
    : QObject(parent),
      dbPath_(dbPath.empty() ? defaultDbPath() : std::move(dbPath)),
      nowSec_(nowSec ? std::move(nowSec) : ClockFn(systemNowSec)) {
    curSince_ = nowSec_();
    openDatabase();
    tickTimer_.setInterval(60000);
    connect(&tickTimer_, &QTimer::timeout, this, &WellbeingManager::flushTick);
}

WellbeingManager::~WellbeingManager() {
    tickTimer_.stop();
    if (db_ != nullptr) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
}

bool WellbeingManager::openDatabase() {
    std::error_code ec;
    fs::create_directories(fs::path(dbPath_).parent_path(), ec);
    if (sqlite3_open_v2(dbPath_.c_str(), &db_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr) != SQLITE_OK) {
        db_ = nullptr;
        return false;
    }
    const char* kSchema =
        "PRAGMA journal_mode=WAL;"
        "PRAGMA synchronous=NORMAL;"
        "CREATE TABLE IF NOT EXISTS daily_usage ("
        "  date TEXT NOT NULL,"
        "  app_id TEXT NOT NULL,"
        "  seconds INTEGER NOT NULL DEFAULT 0,"
        "  PRIMARY KEY(date, app_id)"
        ");"
        "CREATE TABLE IF NOT EXISTS daily_breaks ("
        "  date TEXT PRIMARY KEY,"
        "  completed INTEGER NOT NULL DEFAULT 0,"
        "  skipped INTEGER NOT NULL DEFAULT 0,"
        "  snoozed INTEGER NOT NULL DEFAULT 0"
        ");";
    return sqlite3_exec(db_, kSchema, nullptr, nullptr, nullptr) == SQLITE_OK;
}

std::string WellbeingManager::dateFromEpoch(int64_t epochSec) {
    return QDateTime::fromSecsSinceEpoch(epochSec, QTimeZone::systemTimeZone())
        .date()
        .toString(Qt::ISODate)
        .toStdString();
}

void WellbeingManager::addUsageLocked(const std::string& dateStr, const std::string& appId, int64_t deltaSec) {
    if (db_ == nullptr || deltaSec <= 0) {
        return;
    }
    auto upsert = [&](const std::string& key) {
        sqlite3_stmt* stmt = nullptr;
        const char* sql =
            "INSERT INTO daily_usage(date, app_id, seconds) VALUES(?, ?, ?) "
            "ON CONFLICT(date, app_id) DO UPDATE SET seconds = seconds + excluded.seconds;";
        if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
            sqlite3_bind_text(stmt, 1, dateStr.c_str(), static_cast<int>(dateStr.size()), SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 2, key.c_str(), static_cast<int>(key.size()), SQLITE_TRANSIENT);
            sqlite3_bind_int64(stmt, 3, deltaSec);
            sqlite3_step(stmt);
            sqlite3_finalize(stmt);
        }
    };
    upsert("");  // Total active seconds key.
    if (!appId.empty()) {
        upsert(appId);
    }
}

void WellbeingManager::pruneOldDaysLocked(const std::string& minDateStr) {
    if (db_ == nullptr) {
        return;
    }
    for (const char* sql : {"DELETE FROM daily_usage WHERE date < ?;", "DELETE FROM daily_breaks WHERE date < ?;"}) {
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
            sqlite3_bind_text(stmt, 1, minDateStr.c_str(), static_cast<int>(minDateStr.size()), SQLITE_TRANSIENT);
            sqlite3_step(stmt);
            sqlite3_finalize(stmt);
        }
    }
}

void WellbeingManager::creditLocked(int64_t now) {
    if (!curActive_) {
        curSince_ = now;
        return;
    }
    const int64_t delta = now - curSince_;
    curSince_ = now;
    // Drop gaps > kMaxCreditGapSec (e.g. system suspend/hibernate).
    if (delta <= 0 || delta > kMaxCreditGapSec) {
        return;
    }
    const std::string today = dateFromEpoch(now);
    addUsageLocked(today, curAppId_, delta);
    pruneOldDaysLocked(dateFromEpoch(now - static_cast<int64_t>(kRetentionDays) * 86400LL));
    checkLimitsLocked(today);
}

void WellbeingManager::checkLimitsLocked(const std::string& dateStr) {
    if (!limitsSet_ || ipcServer_ == nullptr) {
        return;
    }
    if (alertedDate_ != dateStr) {
        alertedDate_ = dateStr;
        alertedKeys_.clear();
    }
    const DayUsage usage = readDayLocked(dateStr);

    auto maybeEmit = [&](const std::string& key, const std::string& kind, const std::string& appId, int64_t used, int64_t lim) {
        if (lim <= 0 || used < lim) {
            return;
        }
        if (std::find(alertedKeys_.begin(), alertedKeys_.end(), key) != alertedKeys_.end()) {
            return;
        }
        alertedKeys_.push_back(key);
        const State evState{
            .today = usage,
            .limit = LimitEvent{.kind = kind, .appId = appId, .used = used, .limit = lim},
            .resync = false,
        };
        ipcServer_->postEvent("wellbeing", [evState](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            serializeState(doc, obj, evState);
            return obj;
        });
    };

    maybeEmit("daily", "daily", {}, usage.active, limits_.daily);
    for (const auto& [appId, lim] : limits_.apps) {
        auto it = usage.apps.find(appId);
        if (it != usage.apps.end()) {
            maybeEmit("app:" + appId, "app", appId, it->second, lim);
        }
    }
}

DayUsage WellbeingManager::readDayLocked(const std::string& dateStr) const {
    DayUsage d;
    d.date = dateStr;
    if (db_ == nullptr) {
        return d;
    }
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT app_id, seconds FROM daily_usage WHERE date = ?;", -1, &stmt, nullptr) ==
        SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, dateStr.c_str(), static_cast<int>(dateStr.size()), SQLITE_TRANSIENT);
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            const unsigned char* rawKey = sqlite3_column_text(stmt, 0);
            const std::string key = rawKey ? reinterpret_cast<const char*>(rawKey) : "";
            const int64_t secs = sqlite3_column_int64(stmt, 1);
            if (key.empty()) {
                d.active = secs;
            } else {
                d.apps[key] = secs;
            }
        }
        sqlite3_finalize(stmt);
    }
    return d;
}

void WellbeingManager::flushTick() {
    std::lock_guard lock(mu_);
    creditLocked(nowSec_());
}

State WellbeingManager::getState() {
    std::lock_guard lock(mu_);
    const int64_t now = nowSec_();
    creditLocked(now);
    return State{.today = readDayLocked(dateFromEpoch(now)), .limit = std::nullopt, .resync = false};
}

std::vector<DayUsage> WellbeingManager::summary(int days) {
    std::lock_guard lock(mu_);
    const int64_t now = nowSec_();
    creditLocked(now);
    const int count = std::clamp(days, 1, kRetentionDays);
    std::vector<DayUsage> out;
    out.reserve(static_cast<size_t>(count));
    for (int i = count - 1; i >= 0; --i) {
        out.push_back(readDayLocked(dateFromEpoch(now - static_cast<int64_t>(i) * 86400LL)));
    }
    return out;
}

void WellbeingManager::setState(const std::string& appId, bool active, int64_t seq) {
    std::lock_guard lock(mu_);
    if (seq != 0 && seq <= seq_) {
        return;
    }
    if (seq != 0) {
        seq_ = seq;
    }
    if (curAppId_ == appId && curActive_ == active) {
        return;
    }
    const int64_t now = nowSec_();
    creditLocked(now);
    curAppId_ = appId;
    curActive_ = active;
    curSince_ = now;

    if (active && !tickTimer_.isActive()) {
        tickTimer_.start();
    } else if (!active && tickTimer_.isActive()) {
        tickTimer_.stop();
    }
}

void WellbeingManager::setLimits(const Limits& limits) {
    std::lock_guard lock(mu_);
    if (limitsSet_) {
        std::vector<std::string> keep;
        for (const auto& k : alertedKeys_) {
            const int64_t prevLim = (k == "daily") ? limits_.daily
                                                   : (k.starts_with("app:") && limits_.apps.count(k.substr(4))
                                                          ? limits_.apps.at(k.substr(4))
                                                          : 0);
            const int64_t nextLim = (k == "daily") ? limits.daily
                                                   : (k.starts_with("app:") && limits.apps.count(k.substr(4))
                                                          ? limits.apps.at(k.substr(4))
                                                          : 0);
            if (prevLim == nextLim) {
                keep.push_back(k);
            }
        }
        alertedKeys_ = std::move(keep);
    }
    limits_ = limits;
    limitsSet_ = true;
    checkLimitsLocked(dateFromEpoch(nowSec_()));
}

void WellbeingManager::clear() {
    std::lock_guard lock(mu_);
    if (db_ != nullptr) {
        sqlite3_exec(db_, "DELETE FROM daily_usage;", nullptr, nullptr, nullptr);
    }
    alertedKeys_.clear();
}

BreakCounts WellbeingManager::readBreaksLocked(const std::string& dateStr) const {
    BreakCounts out;
    out.date = dateStr;
    if (db_ == nullptr) {
        return out;
    }
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT completed, skipped, snoozed FROM daily_breaks WHERE date = ?;", -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, dateStr.c_str(), static_cast<int>(dateStr.size()), SQLITE_TRANSIENT);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            out.completed = sqlite3_column_int64(stmt, 0);
            out.skipped = sqlite3_column_int64(stmt, 1);
            out.snoozed = sqlite3_column_int64(stmt, 2);
        }
        sqlite3_finalize(stmt);
    }
    return out;
}

bool WellbeingManager::logBreak(const std::string& outcome, std::string* errOut) {
    const char* col = nullptr;
    if (outcome == "completed") {
        col = "completed";
    } else if (outcome == "skipped") {
        col = "skipped";
    } else if (outcome == "snoozed") {
        col = "snoozed";
    } else {
        if (errOut != nullptr) {
            *errOut = "invalid break outcome: " + outcome;
        }
        return false;
    }

    std::lock_guard lock(mu_);
    if (db_ == nullptr) {
        if (errOut != nullptr) {
            *errOut = "wellbeing database not open";
        }
        return false;
    }
    const int64_t now = nowSec_();
    const std::string today = dateFromEpoch(now);
    const std::string sql =
        std::string("INSERT INTO daily_breaks(date, ") + col + ") VALUES(?, 1) "
        "ON CONFLICT(date) DO UPDATE SET " + col + " = " + col + " + 1;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        if (errOut != nullptr) {
            *errOut = "failed to prepare break update";
        }
        return false;
    }
    sqlite3_bind_text(stmt, 1, today.c_str(), static_cast<int>(today.size()), SQLITE_TRANSIENT);
    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        if (errOut != nullptr) {
            *errOut = "failed to record break";
        }
        return false;
    }
    pruneOldDaysLocked(dateFromEpoch(now - static_cast<int64_t>(kRetentionDays) * 86400LL));
    return true;
}

std::vector<BreakCounts> WellbeingManager::breakSummary(int days) {
    std::lock_guard lock(mu_);
    const int64_t now = nowSec_();
    const int count = std::clamp(days, 1, kRetentionDays);
    std::vector<BreakCounts> out;
    out.reserve(static_cast<size_t>(count));
    for (int i = count - 1; i >= 0; --i) {
        out.push_back(readBreaksLocked(dateFromEpoch(now - static_cast<int64_t>(i) * 86400LL)));
    }
    return out;
}

void WellbeingManager::clearBreaks() {
    std::lock_guard lock(mu_);
    if (db_ != nullptr) {
        sqlite3_exec(db_, "DELETE FROM daily_breaks;", nullptr, nullptr, nullptr);
    }
}

void WellbeingManager::serializeBreakCounts(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const BreakCounts& b) {
    doc.addStr(obj, "date", b.date);
    doc.addInt(obj, "completed", b.completed);
    doc.addInt(obj, "skipped", b.skipped);
    doc.addInt(obj, "snoozed", b.snoozed);
}

void WellbeingManager::serializeDayUsage(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const DayUsage& d) {
    doc.addStr(obj, "date", d.date);
    doc.addInt(obj, "active", d.active);
    yyjson_mut_val* apps = doc.newObj();
    for (const auto& [appId, secs] : d.apps) {
        doc.addInt(apps, appId.c_str(), secs);
    }
    doc.addVal(obj, "apps", apps);
}

void WellbeingManager::serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const State& st) {
    yyjson_mut_val* today = doc.newObj();
    serializeDayUsage(doc, today, st.today);
    doc.addVal(obj, "today", today);
    if (st.limit.has_value()) {
        yyjson_mut_val* lim = doc.newObj();
        doc.addStr(lim, "kind", st.limit->kind);
        if (!st.limit->appId.empty()) {
            doc.addStr(lim, "appId", st.limit->appId);
        }
        doc.addInt(lim, "used", st.limit->used);
        doc.addInt(lim, "limit", st.limit->limit);
        doc.addVal(obj, "limit", lim);
    }
    if (st.resync) {
        doc.addBool(obj, "resync", true);
    }
}

void WellbeingManager::registerIpc(ipc::IpcServer& server) {
    ipcServer_ = &server;
    server.addCapability("wellbeing");

    server.registerSubscriptionService("wellbeing", [this](ipc::JsonMutDoc& doc) {
        State st = getState();
        st.resync = true;
        yyjson_mut_val* obj = doc.newObj();
        serializeState(doc, obj, st);
        return obj;
    });

    server.router().handlePrefix("wellbeing.", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        if (req.method == "wellbeing.getState") {
            const State st = getState();
            conn.respondWith(req.id, [&st](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                serializeState(doc, obj, st);
                return obj;
            });
            return;
        }
        if (req.method == "wellbeing.setState") {
            const auto active = ipc::json::getBool(req.params, "active");
            if (!active.has_value()) {
                conn.respondError(req.id, "active is required");
                return;
            }
            const std::string appId(ipc::json::getStr(req.params, "appId").value_or(""));
            const int64_t seq = ipc::json::getInt(req.params, "seq").value_or(0);
            setState(appId, *active, seq);
            conn.respondSuccess(req.id, "wellbeing state set");
            return;
        }
        if (req.method == "wellbeing.setLimits") {
            Limits lim;
            lim.daily = ipc::json::getInt(req.params, "daily").value_or(0);
            if (req.params != nullptr && yyjson_is_obj(req.params)) {
                if (yyjson_val* apps = yyjson_obj_get(req.params, "apps"); apps != nullptr && yyjson_is_obj(apps)) {
                    yyjson_obj_iter it = yyjson_obj_iter_with(apps);
                    yyjson_val* k = nullptr;
                    while ((k = yyjson_obj_iter_next(&it)) != nullptr) {
                        yyjson_val* v = yyjson_obj_iter_get_val(k);
                        if (yyjson_is_num(v) && yyjson_get_num(v) > 0 && yyjson_get_len(k) > 0) {
                            lim.apps.emplace(
                                std::string(yyjson_get_str(k), yyjson_get_len(k)),
                                static_cast<int64_t>(yyjson_get_num(v)));
                        }
                    }
                }
            }
            setLimits(lim);
            conn.respondSuccess(req.id, "wellbeing limits set");
            return;
        }
        if (req.method == "wellbeing.summary") {
            const int days = static_cast<int>(ipc::json::getInt(req.params, "days").value_or(7));
            const auto list = summary(days);
            conn.respondWith(req.id, [&list](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                yyjson_mut_val* arr = doc.newArr();
                for (const auto& d : list) {
                    yyjson_mut_val* item = doc.newObj();
                    serializeDayUsage(doc, item, d);
                    doc.arrAddVal(arr, item);
                }
                doc.addVal(obj, "days", arr);
                return obj;
            });
            return;
        }
        if (req.method == "wellbeing.clear") {
            clear();
            conn.respondSuccess(req.id, "wellbeing history cleared");
            return;
        }
        if (req.method == "wellbeing.logBreak") {
            const std::string outcome(ipc::json::getStr(req.params, "outcome").value_or(""));
            std::string err;
            if (!logBreak(outcome, &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondSuccess(req.id, "break outcome logged");
            return;
        }
        if (req.method == "wellbeing.breaks") {
            const int days = static_cast<int>(ipc::json::getInt(req.params, "days").value_or(7));
            const auto list = breakSummary(days);
            conn.respondWith(req.id, [&list](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                yyjson_mut_val* arr = doc.newArr();
                for (const auto& b : list) {
                    yyjson_mut_val* item = doc.newObj();
                    serializeBreakCounts(doc, item, b);
                    doc.arrAddVal(arr, item);
                }
                doc.addVal(obj, "days", arr);
                return obj;
            });
            return;
        }
        if (req.method == "wellbeing.clearBreaks") {
            clearBreaks();
            conn.respondSuccess(req.id, "wellbeing break stats cleared");
            return;
        }
        conn.respondError(req.id, "unknown method: " + std::string(req.method));
    });
}

}  // namespace dms::wellbeing
