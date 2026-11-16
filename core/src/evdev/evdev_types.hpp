#pragma once

namespace dms::evdev {

struct State {
    bool available = false;
    bool capsLock = false;
    bool numLock = false;

    bool operator==(const State& other) const noexcept = default;
};

}  // namespace dms::evdev
