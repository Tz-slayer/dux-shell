#pragma once

#include "brightness/brightness_types.hpp"

#include <optional>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace dms::brightness {

struct SysfsDeviceInfo {
    std::string deviceClass;
    std::string id;
    std::string name;
    int maxBrightness = 0;
    int minValue = 0;
};

/// Discovers and controls /sys/class/{backlight,leds} devices with exact Go parity.
class SysfsBackend {
public:
    explicit SysfsBackend(std::string basePath = "/sys/class");

    bool rescan();
    [[nodiscard]] std::vector<Device> getDevices() const;
    [[nodiscard]] std::optional<SysfsDeviceInfo> getDevice(const std::string& id) const;

    bool setBrightnessWithExponent(
        const std::string& id, int percent, bool exponential, double exponent, std::string* errOut = nullptr) const;

    static bool shouldSuppressDevice(std::string_view name) noexcept;
    [[nodiscard]] bool isIndicatorLed(std::string_view name) const;

    static int percentToValueWithExponent(
        int percent, const SysfsDeviceInfo& dev, bool exponential, double exponent = 1.2) noexcept;
    static int valueToPercentWithExponent(
        int value, const SysfsDeviceInfo& dev, bool exponential, double exponent = 1.2) noexcept;

private:
    std::string basePath_;
    mutable std::shared_mutex cacheMu_;
    std::unordered_map<std::string, SysfsDeviceInfo> deviceCache_;
};

}  // namespace dms::brightness
