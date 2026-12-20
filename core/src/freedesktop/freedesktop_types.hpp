#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace dms::freedesktop {

struct AccountsState {
    bool available = false;
    std::string userPath;
    std::string iconFile;
    std::string realName;
    std::string userName;
    int32_t accountType = 0;
    std::string homeDirectory;
    std::string shell;
    std::string email;
    std::string language;
    std::string location;
    bool locked = false;
    int32_t passwordMode = 0;
    uint64_t uid = 0;

    bool operator==(const AccountsState& other) const noexcept = default;
};

struct SettingsState {
    bool available = false;
    uint32_t colorScheme = 0;
    bool reducedMotion = false;
    uint64_t reducedMotionRevision = 0;
    std::string iconTheme;
    uint64_t iconThemeRevision = 0;

    bool operator==(const SettingsState& other) const noexcept = default;
};

struct ScreensaverInhibitor {
    uint32_t cookie = 0;
    std::string appName;
    std::string reason;
    std::string peer;
    int64_t startTime = 0;

    bool operator==(const ScreensaverInhibitor& other) const noexcept = default;
};

struct ScreensaverState {
    bool available = false;
    bool active = false;
    bool inhibited = false;
    std::vector<ScreensaverInhibitor> inhibitors;

    bool operator==(const ScreensaverState& other) const noexcept = default;
};

struct FreedeskState {
    AccountsState accounts;
    SettingsState settings;
    ScreensaverState screensaver;

    bool operator==(const FreedeskState& other) const noexcept = default;
};

}  // namespace dms::freedesktop
