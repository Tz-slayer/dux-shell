#pragma once

#include "ipc/ipc_server.hpp"

#include <QObject>
#include <QTimer>

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

struct sqlite3;

namespace dms::wellbeing {

struct DayUsage {
    std::string date;
    int64_t active = 0;
    std::map<std::string, int64_t> apps;
};

struct BreakCounts {
    std::string date;
    int64_t completed = 0;
    int64_t skipped = 0;
    int64_t snoozed = 0;
};

struct Limits {
    int64_t daily = 0;
    std::map<std::string, int64_t> apps;
};

struct LimitEvent {
    std::string kind;  // "daily" or "app"
    std::string appId;
    int64_t used = 0;
    int64_t limit = 0;
};

struct State {
    DayUsage today;
    std::optional<LimitEvent> limit;
    bool resync = false;
};

/// SQLite-WAL backed screen-time & per-app limit tracker with suspend-gap protection.
class WellbeingManager : public QObject {
    Q_OBJECT

public:
    using ClockFn = std::function<int64_t()>;

    explicit WellbeingManager(std::string dbPath = {}, ClockFn nowSec = {}, QObject* parent = nullptr);
    ~WellbeingManager() override;

    [[nodiscard]] State getState();
    [[nodiscard]] std::vector<DayUsage> summary(int days);
    [[nodiscard]] std::vector<BreakCounts> breakSummary(int days);

    void setState(const std::string& appId, bool active, int64_t seq = 0);
    void setLimits(const Limits& limits);
    void clear();
    bool logBreak(const std::string& outcome, std::string* errOut = nullptr);
    void clearBreaks();
    void flushTick();

    void registerIpc(ipc::IpcServer& server);

    static void serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const State& st);
    static void serializeDayUsage(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const DayUsage& d);
    static void serializeBreakCounts(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const BreakCounts& b);

private:
    static constexpr int64_t kMaxCreditGapSec = 120;
    static constexpr int kRetentionDays = 92;

    bool openDatabase();
    void creditLocked(int64_t nowSec);
    void checkLimitsLocked(const std::string& dateStr);
    DayUsage readDayLocked(const std::string& dateStr) const;
    BreakCounts readBreaksLocked(const std::string& dateStr) const;
    void addUsageLocked(const std::string& dateStr, const std::string& appId, int64_t deltaSec);
    void pruneOldDaysLocked(const std::string& minDateStr);
    static std::string dateFromEpoch(int64_t epochSec);

    std::string dbPath_;
    ClockFn nowSec_;
    sqlite3* db_ = nullptr;

    std::mutex mu_;
    std::string curAppId_;
    bool curActive_ = false;
    int64_t curSince_ = 0;
    int64_t seq_ = 0;

    Limits limits_;
    bool limitsSet_ = false;
    std::string alertedDate_;
    std::vector<std::string> alertedKeys_;

    QTimer tickTimer_;
    ipc::IpcServer* ipcServer_ = nullptr;
};

}  // namespace dms::wellbeing
