#pragma once

#include "ipc/ipc_server.hpp"

#include <QObject>
#include <QTimer>

#include <cstdint>
#include <functional>
#include <optional>
#include <shared_mutex>
#include <string>

namespace dms::thememode {

struct Config {
    bool enabled = false;
    std::string mode = "time";
    int startHour = 7;
    int startMinute = 0;
    int endHour = 19;
    int endMinute = 0;
    std::optional<double> latitude;
    std::optional<double> longitude;
    bool useIPLocation = false;
    double elevationTwilight = -6.0;
    double elevationDaylight = 0.0;
};

struct State {
    Config config;
    bool isLight = true;
    int64_t nextTransitionMs = 0;
};

/// Schedules automatic light/dark theme mode transitions on a single event-driven QTimer.
class ThemeModeManager : public QObject {
    Q_OBJECT

public:
    using ClockFn = std::function<int64_t()>;

    explicit ThemeModeManager(ClockFn nowMs = {}, QObject* parent = nullptr);

    [[nodiscard]] State getState() const;

    bool setEnabled(bool enabled);
    bool setMode(const std::string& mode, std::string* errOut = nullptr);
    bool setSchedule(int startHour, int startMinute, int endHour, int endMinute, std::string* errOut = nullptr);
    bool setLocation(double lat, double lon, std::string* errOut = nullptr);
    bool setUseIPLocation(bool use);
    void trigger();

    void registerIpc(ipc::IpcServer& server);

    static bool evaluateIsLightAtMinutes(int nowMin, int startMin, int endMin) noexcept;
    static void serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const State& st);

private:
    void recomputeAndArm(bool forcePublish = false);

    ClockFn nowMs_;
    mutable std::shared_mutex mu_;
    State state_;
    QTimer transitionTimer_;
    ipc::IpcServer* ipcServer_ = nullptr;
};

}  // namespace dms::thememode
