#pragma once

#include "evdev/evdev_types.hpp"
#include "ipc/ipc_server.hpp"

#include <QObject>
#include <QSocketNotifier>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>

struct libevdev;

namespace dms::evdev {

/// Zero-thread, QSocketNotifier-driven libevdev + inotify keyboard lock-state tracker.
class EvdevManager : public QObject {
    Q_OBJECT

public:
    explicit EvdevManager(std::string inputDir = "/dev/input", bool autoStart = true, QObject* parent = nullptr);
    ~EvdevManager() override;

    EvdevManager(const EvdevManager&) = delete;
    EvdevManager& operator=(const EvdevManager&) = delete;

    /// Discovers existing keyboards in `inputDir` and begins watching hotplug via inotify.
    bool start();
    void stop();

    [[nodiscard]] State getState() const noexcept { return state_; }
    void registerIpc(ipc::IpcServer& server);

    /// Pure heuristic matching Go evdev.isKeyboard device-name rules.
    static bool isKeyboardName(std::string_view name) noexcept;

    /// Processes a single raw evdev event (exposed for deterministic unit tests).
    void handleInputEvent(uint16_t type, uint16_t code, int32_t value);

    static void serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const State& state);

private:
    struct KeyboardHandle {
        int fd = -1;
        libevdev* dev = nullptr;
        std::unique_ptr<QSocketNotifier> notifier;

        ~KeyboardHandle();
    };

    bool tryAttachDevice(const std::string& path);
    void detachDevice(const std::string& path);
    void onDeviceReadable(const std::string& path);
    void onInotifyReadable();
    void updateLockState(bool capsLock, bool numLock);
    void publishCurrentState();

    std::string inputDir_;
    State state_;
    int inotifyFd_ = -1;
    int inotifyWd_ = -1;
    std::unique_ptr<QSocketNotifier> inotifyNotifier_;
    std::unordered_map<std::string, std::unique_ptr<KeyboardHandle>> devices_;
    ipc::IpcServer* ipcServer_ = nullptr;
};

}  // namespace dms::evdev
