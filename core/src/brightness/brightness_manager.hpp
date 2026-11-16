#pragma once

#include "brightness/brightness_types.hpp"
#include "brightness/logind_backend.hpp"
#include "brightness/sysfs_backend.hpp"
#include "ipc/ipc_server.hpp"

#include <QObject>
#include <QTimer>

#include <memory>
#include <shared_mutex>
#include <string>

namespace dms::brightness {

/// Manages brightness devices (sysfs + logind D-Bus fallback), debounced updates, and IPC routes.
class BrightnessManager : public QObject {
    Q_OBJECT

public:
    BrightnessManager(
        std::string sysfsBasePath = "/sys/class",
        std::unique_ptr<ILogindClient> logind = nullptr,
        bool exponential = false,
        QObject* parent = nullptr);

    void rescan();
    [[nodiscard]] State getState() const;

    bool setBrightnessWithExponent(
        const std::string& deviceId, int percent, bool exponential, double exponent, std::string* errOut = nullptr);
    bool incrementBrightnessWithExponent(
        const std::string& deviceId, int step, bool exponential, double exponent, std::string* errOut = nullptr);

    void registerIpc(ipc::IpcServer& server);

    static void sortDevices(std::vector<Device>& devices);
    static void serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const State& state);
    static void serializeDevice(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const Device& dev);

private:
    void updateState();
    void queueDeviceBroadcast(const std::string& deviceId);
    void flushDeviceBroadcast();
    bool setViaLogindOrSysfs(
        const std::string& deviceId, int percent, bool exponential, double exponent, std::string* errOut);

    SysfsBackend sysfs_;
    std::unique_ptr<ILogindClient> logind_;
    bool exponential_ = false;

    mutable std::shared_mutex stateMu_;
    State state_;

    QTimer broadcastTimer_;
    std::string pendingBroadcastDeviceId_;
    ipc::IpcServer* ipcServer_ = nullptr;
};

}  // namespace dms::brightness
