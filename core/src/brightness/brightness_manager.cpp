#include "brightness/brightness_manager.hpp"

#include <algorithm>
#include <limits>
#include <mutex>

namespace dms::brightness {

namespace {

int classRank(const std::string& cls) noexcept {
    if (cls == kClassBacklight) {
        return 0;
    }
    if (cls == kClassDdc) {
        return 1;
    }
    if (cls == kClassSoftware) {
        return 2;
    }
    if (cls == kClassLed) {
        return 3;
    }
    return 4;
}

bool statesDiffer(const State& a, const State& b) noexcept {
    if (a.devices.size() != b.devices.size()) {
        return true;
    }
    for (const auto& newDev : b.devices) {
        auto it = std::find_if(a.devices.begin(), a.devices.end(), [&](const Device& oldDev) {
            return oldDev.id == newDev.id;
        });
        if (it == a.devices.end()) {
            return true;
        }
        if (it->current != newDev.current || it->max != newDev.max) {
            return true;
        }
    }
    return false;
}

}  // namespace

BrightnessManager::BrightnessManager(
    std::string sysfsBasePath,
    std::unique_ptr<ILogindClient> logind,
    bool exponential,
    QObject* parent)
    : QObject(parent),
      sysfs_(std::move(sysfsBasePath)),
      logind_(std::move(logind)),
      exponential_(exponential) {
    broadcastTimer_.setSingleShot(true);
    broadcastTimer_.setInterval(150);
    connect(&broadcastTimer_, &QTimer::timeout, this, &BrightnessManager::flushDeviceBroadcast);
    updateState();
}

void BrightnessManager::sortDevices(std::vector<Device>& devices) {
    std::sort(devices.begin(), devices.end(), [](const Device& a, const Device& b) {
        const int rankA = classRank(a.deviceClass);
        const int rankB = classRank(b.deviceClass);
        if (rankA != rankB) {
            return rankA < rankB;
        }
        return a.name < b.name;
    });
}

void BrightnessManager::rescan() {
    sysfs_.rescan();
    updateState();
}

State BrightnessManager::getState() const {
    std::shared_lock lock(stateMu_);
    return state_;
}

void BrightnessManager::updateState() {
    std::vector<Device> devices = sysfs_.getDevices();
    sortDevices(devices);
    State next{std::move(devices)};

    bool changed = false;
    {
        std::unique_lock lock(stateMu_);
        if (statesDiffer(state_, next)) {
            state_ = std::move(next);
            changed = true;
        }
    }

    if (changed && ipcServer_ != nullptr) {
        const State snapshot = getState();
        ipcServer_->publishEvent("brightness", [&snapshot](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            serializeState(doc, obj, snapshot);
            return obj;
        });
    }
}

bool BrightnessManager::setBrightnessWithExponent(
    const std::string& deviceId, int percent, bool exponential, double exponent, std::string* errOut) {
    if (percent < 0) {
        if (errOut != nullptr) {
            *errOut = "percent out of range: " + std::to_string(percent);
        }
        return false;
    }

    {
        std::unique_lock lock(stateMu_);
        auto it = std::find_if(state_.devices.begin(), state_.devices.end(), [&](const Device& d) {
            return d.id == deviceId;
        });
        if (it == state_.devices.end()) {
            if (errOut != nullptr) {
                *errOut = "device not found: " + deviceId;
            }
            return false;
        }
        it->currentPercent = std::min(percent, 100);
    }

    if (!setViaLogindOrSysfs(deviceId, percent, exponential, exponent, errOut)) {
        updateState();
        return false;
    }

    queueDeviceBroadcast(deviceId);
    return true;
}

bool BrightnessManager::incrementBrightnessWithExponent(
    const std::string& deviceId, int step, bool exponential, double exponent, std::string* errOut) {
    int currentPercent = 0;
    bool found = false;
    {
        std::shared_lock lock(stateMu_);
        for (const auto& dev : state_.devices) {
            if (dev.id == deviceId) {
                currentPercent = dev.currentPercent;
                found = true;
                break;
            }
        }
    }
    if (!found) {
        if (errOut != nullptr) {
            *errOut = "device not found: " + deviceId;
        }
        return false;
    }
    const int nextPercent = std::clamp(currentPercent + step, 0, 100);
    return setBrightnessWithExponent(deviceId, nextPercent, exponential, exponent, errOut);
}

bool BrightnessManager::setViaLogindOrSysfs(
    const std::string& deviceId, int percent, bool exponential, double exponent, std::string* errOut) {
    if (logind_ != nullptr && logind_->isAvailable()) {
        const size_t colon = deviceId.find(':');
        const auto dev = sysfs_.getDevice(deviceId);
        if (colon != std::string::npos && dev.has_value()) {
            const std::string subsystem = deviceId.substr(0, colon);
            const std::string name = deviceId.substr(colon + 1);
            const int value = SysfsBackend::percentToValueWithExponent(percent, *dev, exponential, exponent);
            if (logind_->setBrightness(subsystem, name, static_cast<uint32_t>(std::max(0, value)))) {
                return true;
            }
        }
    }
    return sysfs_.setBrightnessWithExponent(deviceId, percent, exponential, exponent, errOut);
}

void BrightnessManager::queueDeviceBroadcast(const std::string& deviceId) {
    pendingBroadcastDeviceId_ = deviceId;
    broadcastTimer_.start();
}

void BrightnessManager::flushDeviceBroadcast() {
    if (pendingBroadcastDeviceId_.empty() || ipcServer_ == nullptr) {
        return;
    }
    const std::string targetId = std::move(pendingBroadcastDeviceId_);
    pendingBroadcastDeviceId_.clear();

    std::optional<Device> target;
    {
        std::shared_lock lock(stateMu_);
        for (const auto& dev : state_.devices) {
            if (dev.id == targetId) {
                target = dev;
                break;
            }
        }
    }
    if (!target.has_value()) {
        return;
    }

    ipcServer_->publishEvent("brightness.update", [&target](ipc::JsonMutDoc& doc) {
        yyjson_mut_val* obj = doc.newObj();
        yyjson_mut_val* devObj = doc.newObj();
        serializeDevice(doc, devObj, *target);
        doc.addVal(obj, "device", devObj);
        return obj;
    });
}

void BrightnessManager::serializeDevice(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const Device& dev) {
    doc.addStr(obj, "class", dev.deviceClass);
    doc.addStr(obj, "id", dev.id);
    doc.addStr(obj, "name", dev.name);
    doc.addInt(obj, "current", dev.current);
    doc.addInt(obj, "max", dev.max);
    doc.addInt(obj, "currentPercent", dev.currentPercent);
    doc.addStr(obj, "backend", dev.backend);
}

void BrightnessManager::serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const State& state) {
    yyjson_mut_val* arr = doc.newArr();
    for (const auto& dev : state.devices) {
        yyjson_mut_val* item = doc.newObj();
        serializeDevice(doc, item, dev);
        doc.arrAddVal(arr, item);
    }
    doc.addVal(obj, "devices", arr);
}

void BrightnessManager::registerIpc(ipc::IpcServer& server) {
    ipcServer_ = &server;
    server.addCapability("brightness");

    server.registerSubscriptionService("brightness", [this](ipc::JsonMutDoc& doc) {
        const State snapshot = getState();
        yyjson_mut_val* obj = doc.newObj();
        serializeState(doc, obj, snapshot);
        return obj;
    });

    server.router().handlePrefix("brightness.", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        if (req.method == "brightness.getState") {
            const State snapshot = getState();
            conn.respondWith(req.id, [&snapshot](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                serializeState(doc, obj, snapshot);
                return obj;
            });
            return;
        }

        if (req.method == "brightness.rescan") {
            rescan();
            const State snapshot = getState();
            conn.respondWith(req.id, [&snapshot](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                serializeState(doc, obj, snapshot);
                return obj;
            });
            return;
        }

        if (req.method == "brightness.setBrightness") {
            const auto dev = ipc::json::getStr(req.params, "device");
            const auto pct = ipc::json::getInt(req.params, "percent");
            if (!dev.has_value() || dev->empty()) {
                conn.respondError(req.id, "device is required");
                return;
            }
            if (!pct.has_value()) {
                conn.respondError(req.id, "percent is required");
                return;
            }
            const bool exp = ipc::json::getBool(req.params, "exponential").value_or(exponential_);
            const double exponent = ipc::json::getDouble(req.params, "exponent").value_or(1.2);
            std::string err;
            if (!setBrightnessWithExponent(std::string(*dev), static_cast<int>(*pct), exp, exponent, &err)) {
                conn.respondError(req.id, err);
                return;
            }
            const State snapshot = getState();
            conn.respondWith(req.id, [&snapshot](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                serializeState(doc, obj, snapshot);
                return obj;
            });
            return;
        }

        if (req.method == "brightness.increment" || req.method == "brightness.decrement") {
            const auto dev = ipc::json::getStr(req.params, "device");
            if (!dev.has_value() || dev->empty()) {
                conn.respondError(req.id, "device is required");
                return;
            }
            const int step = static_cast<int>(ipc::json::getInt(req.params, "step").value_or(10));
            const int signedStep = (req.method == "brightness.decrement") ? -step : step;
            const bool exp = ipc::json::getBool(req.params, "exponential").value_or(exponential_);
            const double exponent = ipc::json::getDouble(req.params, "exponent").value_or(1.2);
            std::string err;
            if (!incrementBrightnessWithExponent(std::string(*dev), signedStep, exp, exponent, &err)) {
                conn.respondError(req.id, err);
                return;
            }
            const State snapshot = getState();
            conn.respondWith(req.id, [&snapshot](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                serializeState(doc, obj, snapshot);
                return obj;
            });
            return;
        }

        conn.respondError(req.id, "unknown method: " + std::string(req.method));
    });
}

}  // namespace dms::brightness
