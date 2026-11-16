#pragma once

#include <string>
#include <vector>

namespace dms::brightness {

inline constexpr const char* kClassBacklight = "backlight";
inline constexpr const char* kClassLed = "leds";
inline constexpr const char* kClassDdc = "ddc";
inline constexpr const char* kClassSoftware = "software";

struct Device {
    std::string deviceClass;
    std::string id;
    std::string name;
    int current = 0;
    int max = 0;
    int currentPercent = 0;
    std::string backend;

    bool operator==(const Device& other) const noexcept = default;
};

struct State {
    std::vector<Device> devices;

    bool operator==(const State& other) const noexcept = default;
};

}  // namespace dms::brightness
