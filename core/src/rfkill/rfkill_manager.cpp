#include "rfkill/rfkill_manager.hpp"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <linux/rfkill.h>
#include <unistd.h>

namespace dms::rfkill {

RfkillManager::RfkillManager(std::string devicePath, bool autoStart, QObject* parent)
    : QObject(parent), devicePath_(std::move(devicePath)) {
    if (!autoStart) {
        return;
    }
    fd_ = ::open(devicePath_.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd_ < 0) {
        return;
    }
    drainEvents();
    state_ = computeState(devices_);

    notifier_ = std::make_unique<QSocketNotifier>(fd_, QSocketNotifier::Read, this);
    connect(notifier_.get(), &QSocketNotifier::activated, this, &RfkillManager::onReadable);
}

RfkillManager::~RfkillManager() {
    notifier_.reset();
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
}

bool RfkillManager::isWirelessType(uint8_t type) noexcept {
    switch (type) {
    case RFKILL_TYPE_WLAN:
    case RFKILL_TYPE_BLUETOOTH:
    case RFKILL_TYPE_UWB:
    case RFKILL_TYPE_WIMAX:
    case RFKILL_TYPE_WWAN:
    case RFKILL_TYPE_NFC:
        return true;
    default:
        return false;
    }
}

void RfkillManager::applyEvent(
    std::unordered_map<uint32_t, DeviceState>& devices,
    uint32_t idx,
    uint8_t type,
    uint8_t op,
    uint8_t soft,
    uint8_t hard) {
    switch (op) {
    case RFKILL_OP_ADD:
    case RFKILL_OP_CHANGE:
        devices[idx] = DeviceState{.type = type, .soft = soft != 0, .hard = hard != 0};
        break;
    case RFKILL_OP_DEL:
        devices.erase(idx);
        break;
    case RFKILL_OP_CHANGE_ALL:
        for (auto& [k, dev] : devices) {
            if (type == RFKILL_TYPE_ALL || dev.type == type) {
                dev.soft = soft != 0;
            }
        }
        break;
    default:
        break;
    }
}

State RfkillManager::computeState(const std::unordered_map<uint32_t, DeviceState>& devices) noexcept {
    bool hasWireless = false;
    bool allBlocked = true;
    for (const auto& [idx, dev] : devices) {
        (void)idx;
        if (!isWirelessType(dev.type)) {
            continue;
        }
        hasWireless = true;
        if (!dev.soft && !dev.hard) {
            allBlocked = false;
            break;
        }
    }
    return State{
        .available = hasWireless,
        .airplaneMode = hasWireless && allBlocked,
    };
}

bool RfkillManager::drainEvents() {
    if (fd_ < 0) {
        return false;
    }
    struct rfkill_event ev{};
    bool any = false;
    while (true) {
        const ssize_t n = ::read(fd_, &ev, sizeof(ev));
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                return any;
            }
            return any;
        }
        if (n < static_cast<ssize_t>(RFKILL_EVENT_SIZE_V1)) {
            return any;
        }
        applyEvent(devices_, ev.idx, ev.type, ev.op, ev.soft, ev.hard);
        any = true;
    }
}

void RfkillManager::onReadable() {
    const State prev = state_;
    drainEvents();
    const State next = computeState(devices_);
    if (next == prev) {
        return;
    }
    state_ = next;
    emit stateChanged(state_);
    if (ipcServer_ != nullptr) {
        ipcServer_->publishEvent("rfkill", [st = state_](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            serializeState(doc, obj, st);
            return obj;
        });
    }
}

bool RfkillManager::setAirplaneMode(bool enabled, std::string* errOut) {
    const int wfd = ::open(devicePath_.c_str(), O_WRONLY | O_CLOEXEC);
    if (wfd < 0) {
        if (errOut != nullptr) {
            *errOut = std::string("failed to open ") + devicePath_ + ": " + std::strerror(errno);
        }
        return false;
    }
    struct rfkill_event ev{};
    ev.type = RFKILL_TYPE_ALL;
    ev.op = RFKILL_OP_CHANGE_ALL;
    ev.soft = enabled ? 1 : 0;

    const ssize_t n = ::write(wfd, &ev, RFKILL_EVENT_SIZE_V1);
    const int savedErr = errno;
    ::close(wfd);
    if (n < static_cast<ssize_t>(RFKILL_EVENT_SIZE_V1)) {
        if (errOut != nullptr) {
            *errOut = std::string("failed to write rfkill event: ") + std::strerror(savedErr);
        }
        return false;
    }
    return true;
}

void RfkillManager::serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const State& st) {
    doc.addBool(obj, "available", st.available);
    doc.addBool(obj, "airplaneMode", st.airplaneMode);
}

void RfkillManager::registerIpc(ipc::IpcServer& server) {
    ipcServer_ = &server;
    if (isAvailable()) {
        server.addCapability("rfkill");
    }

    server.registerSubscriptionService("rfkill", [this](ipc::JsonMutDoc& doc) {
        const State st = getState();
        yyjson_mut_val* obj = doc.newObj();
        serializeState(doc, obj, st);
        return obj;
    });

    server.router().handlePrefix("rfkill.", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        if (req.method == "rfkill.getState") {
            const State st = getState();
            conn.respondWith(req.id, [&st](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                serializeState(doc, obj, st);
                return obj;
            });
            return;
        }
        if (req.method == "rfkill.setAirplaneMode") {
            const auto enabled = ipc::json::getBool(req.params, "enabled");
            if (!enabled.has_value()) {
                conn.respondError(req.id, "enabled is required");
                return;
            }
            std::string err;
            if (!setAirplaneMode(*enabled, &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondSuccess(req.id);
            return;
        }
        conn.respondError(req.id, "unknown method: " + std::string(req.method));
    });
}

}  // namespace dms::rfkill
