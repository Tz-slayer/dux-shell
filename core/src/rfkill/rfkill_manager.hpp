#pragma once

#include "ipc/ipc_server.hpp"

#include <QObject>
#include <QSocketNotifier>

#include <cstdint>
#include <memory>
#include <unordered_map>

namespace dms::rfkill {

struct DeviceState {
    uint8_t type = 0;
    bool soft = false;
    bool hard = false;
};

struct State {
    bool available = false;
    bool airplaneMode = false;

    bool operator==(const State& other) const noexcept = default;
};

/// Event-driven /dev/rfkill monitor and airplane-mode controller.
class RfkillManager : public QObject {
    Q_OBJECT

public:
    explicit RfkillManager(std::string devicePath = "/dev/rfkill", bool autoStart = true, QObject* parent = nullptr);
    ~RfkillManager() override;

    [[nodiscard]] bool isAvailable() const noexcept { return fd_ >= 0; }
    [[nodiscard]] State getState() const noexcept { return state_; }

    bool setAirplaneMode(bool enabled, std::string* errOut = nullptr);

    void registerIpc(ipc::IpcServer& server);

    static bool isWirelessType(uint8_t type) noexcept;
    static void applyEvent(
        std::unordered_map<uint32_t, DeviceState>& devices,
        uint32_t idx,
        uint8_t type,
        uint8_t op,
        uint8_t soft,
        uint8_t hard);
    static State computeState(const std::unordered_map<uint32_t, DeviceState>& devices) noexcept;
    static void serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const State& st);

signals:
    void stateChanged(const State& st);

private slots:
    void onReadable();

private:
    bool drainEvents();

    std::string devicePath_;
    int fd_ = -1;
    std::unique_ptr<QSocketNotifier> notifier_;
    std::unordered_map<uint32_t, DeviceState> devices_;
    State state_;
    ipc::IpcServer* ipcServer_ = nullptr;
};

}  // namespace dms::rfkill
