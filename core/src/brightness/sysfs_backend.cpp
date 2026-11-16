#include "brightness/sysfs_backend.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <mutex>

namespace fs = std::filesystem;

namespace dms::brightness {

namespace {

std::optional<int> readIntFile(const fs::path& path) {
    std::ifstream in(path);
    if (!in.is_open()) {
        return std::nullopt;
    }
    std::string content;
    std::getline(in, content);
    std::string_view sv(content);
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
        sv.remove_suffix(1);
    }
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t')) {
        sv.remove_prefix(1);
    }
    int value = 0;
    auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), value);
    if (ec != std::errc{} || ptr != sv.data() + sv.size()) {
        return std::nullopt;
    }
    return value;
}

}  // namespace

SysfsBackend::SysfsBackend(std::string basePath) : basePath_(std::move(basePath)) {
    rescan();
}

bool SysfsBackend::shouldSuppressDevice(std::string_view name) noexcept {
    constexpr std::array<std::string_view, 6> kSuppressedSuffixes = {
        "::lan", "::scrolllock", "::capslock", "::numlock", "::kana", "::compose",
    };
    for (const auto suffix : kSuppressedSuffixes) {
        if (name.ends_with(suffix)) {
            return true;
        }
    }
    return false;
}

bool SysfsBackend::isIndicatorLed(std::string_view name) const {
    const fs::path triggerPath = fs::path(basePath_) / "leds" / std::string(name) / "trigger";
    std::ifstream in(triggerPath);
    if (!in.is_open()) {
        return false;
    }
    std::string token;
    while (in >> token) {
        if (token.size() >= 2 && token.front() == '[' && token.back() == ']') {
            return token != "[none]";
        }
    }
    return false;
}

bool SysfsBackend::rescan() {
    std::unordered_map<std::string, SysfsDeviceInfo> scanned;
    constexpr std::array<const char*, 2> kClasses = {kClassBacklight, kClassLed};

    for (const char* cls : kClasses) {
        const fs::path classPath = fs::path(basePath_) / cls;
        std::error_code ec;
        if (!fs::exists(classPath, ec)) {
            continue;
        }
        for (const auto& entry : fs::directory_iterator(classPath, ec)) {
            if (ec) {
                break;
            }
            std::error_code dirEc;
            if (!entry.is_directory(dirEc)) {
                continue;
            }
            const std::string devName = entry.path().filename().string();
            const auto maxVal = readIntFile(entry.path() / "max_brightness");
            if (!maxVal.has_value() || *maxVal <= 0) {
                continue;
            }

            const std::string id = std::string(cls) + ":" + devName;
            const int minVal = (std::string_view(cls) == kClassLed) ? 0 : 1;
            scanned.emplace(id, SysfsDeviceInfo{
                                    .deviceClass = cls,
                                    .id = id,
                                    .name = devName,
                                    .maxBrightness = *maxVal,
                                    .minValue = minVal,
                                });
        }
    }

    std::unique_lock lock(cacheMu_);
    deviceCache_ = std::move(scanned);
    return true;
}

std::vector<Device> SysfsBackend::getDevices() const {
    std::vector<SysfsDeviceInfo> snapshot;
    {
        std::shared_lock lock(cacheMu_);
        snapshot.reserve(deviceCache_.size());
        for (const auto& [_, dev] : deviceCache_) {
            snapshot.push_back(dev);
        }
    }

    std::vector<Device> devices;
    devices.reserve(snapshot.size());
    for (const auto& dev : snapshot) {
        if (shouldSuppressDevice(dev.name) || (dev.deviceClass == kClassLed && isIndicatorLed(dev.name))) {
            continue;
        }
        const fs::path brightnessPath = fs::path(basePath_) / dev.deviceClass / dev.name / "brightness";
        const auto current = readIntFile(brightnessPath);
        if (!current.has_value()) {
            continue;
        }
        const int percent = valueToPercentWithExponent(*current, dev, false);
        devices.push_back(Device{
            .deviceClass = dev.deviceClass,
            .id = dev.id,
            .name = dev.name,
            .current = *current,
            .max = dev.maxBrightness,
            .currentPercent = percent,
            .backend = "sysfs",
        });
    }
    return devices;
}

std::optional<SysfsDeviceInfo> SysfsBackend::getDevice(const std::string& id) const {
    std::shared_lock lock(cacheMu_);
    const auto it = deviceCache_.find(id);
    if (it == deviceCache_.end()) {
        return std::nullopt;
    }
    return it->second;
}

bool SysfsBackend::setBrightnessWithExponent(
    const std::string& id, int percent, bool exponential, double exponent, std::string* errOut) const {
    const auto dev = getDevice(id);
    if (!dev.has_value()) {
        if (errOut != nullptr) {
            *errOut = "device not found: " + id;
        }
        return false;
    }
    if (percent < 0) {
        if (errOut != nullptr) {
            *errOut = "percent out of range: " + std::to_string(percent);
        }
        return false;
    }

    const int value = percentToValueWithExponent(percent, *dev, exponential, exponent);
    const fs::path brightnessPath = fs::path(basePath_) / dev->deviceClass / dev->name / "brightness";
    std::ofstream out(brightnessPath);
    if (!out.is_open()) {
        if (errOut != nullptr) {
            *errOut = "write brightness: cannot open " + brightnessPath.string();
        }
        return false;
    }
    out << value;
    out.flush();
    if (!out.good()) {
        if (errOut != nullptr) {
            *errOut = "write brightness failed for " + id;
        }
        return false;
    }
    return true;
}

int SysfsBackend::percentToValueWithExponent(
    int percent, const SysfsDeviceInfo& dev, bool exponential, double exponent) noexcept {
    if (percent <= 0) {
        return dev.minValue;
    }
    const int clampedPercent = std::min(percent, 100);
    const int usableRange = dev.maxBrightness - dev.minValue;
    int value = 0;

    if (exponential) {
        const double normalizedPercent = static_cast<double>(clampedPercent - 1) / 99.0;
        const double hardwarePercent = std::pow(normalizedPercent, exponent);
        value = dev.minValue + static_cast<int>(std::llround(hardwarePercent * static_cast<double>(usableRange)));
    } else {
        value = dev.minValue + ((clampedPercent - 1) * usableRange / 99);
    }

    return std::clamp(value, dev.minValue, dev.maxBrightness);
}

int SysfsBackend::valueToPercentWithExponent(
    int value, const SysfsDeviceInfo& dev, bool exponential, double exponent) noexcept {
    if (value <= dev.minValue) {
        if (dev.minValue == 0 && value == 0) {
            return 0;
        }
        return 1;
    }

    const int usableRange = dev.maxBrightness - dev.minValue;
    if (usableRange <= 0) {
        return 100;
    }

    int percent = 0;
    if (exponential) {
        const double hardwarePercent = static_cast<double>(value - dev.minValue) / static_cast<double>(usableRange);
        const double normalizedPercent = std::pow(hardwarePercent, 1.0 / exponent);
        percent = 1 + static_cast<int>(std::llround(normalizedPercent * 99.0));
    } else {
        percent = 1 + static_cast<int>(
                          std::llround(static_cast<double>(value - dev.minValue) * 99.0 / static_cast<double>(usableRange)));
    }

    return std::clamp(percent, 1, 100);
}

}  // namespace dms::brightness
