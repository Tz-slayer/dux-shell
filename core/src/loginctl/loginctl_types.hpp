#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace dms::loginctl {

struct SessionState {
    std::string sessionId;
    std::string sessionPath;
    bool locked = false;
    bool active = false;
    bool idleHint = false;
    uint64_t idleSinceHint = 0;
    bool lockedHint = false;
    std::string sessionType;
    std::string sessionClass;
    uint32_t user = 0;
    std::string userName;
    std::string remoteHost;
    std::string service;
    std::string tty;
    std::string display;
    bool remote = false;
    std::string seat;
    uint32_t vtnr = 0;
    bool preparingForSleep = false;

    bool operator==(const SessionState& other) const noexcept = default;
};

struct LockPolicy {
    std::optional<bool> lockBeforeSuspend;
    std::optional<bool> loginctlLockIntegration;

    /// Returns {enabled, managed} when policy locks down the sleep inhibitor state.
    [[nodiscard]] std::pair<bool, bool> sleepInhibitor() const noexcept {
        if ((lockBeforeSuspend.has_value() && !*lockBeforeSuspend) ||
            (loginctlLockIntegration.has_value() && !*loginctlLockIntegration)) {
            return {false, true};
        }
        if (lockBeforeSuspend.has_value() && loginctlLockIntegration.has_value()) {
            return {true, true};
        }
        return {false, false};
    }
};

}  // namespace dms::loginctl
