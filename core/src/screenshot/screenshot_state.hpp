#pragma once

#include "screenshot/screenshot_types.hpp"

#include <optional>
#include <string>

namespace dms::screenshot {

class SelectorLock {
  public:
    SelectorLock() = default;
    ~SelectorLock();
    SelectorLock(const SelectorLock&) = delete;
    SelectorLock& operator=(const SelectorLock&) = delete;
    SelectorLock(SelectorLock&& other) noexcept;
    SelectorLock& operator=(SelectorLock&& other) noexcept;

    [[nodiscard]] bool acquired() const {
        return fd_ >= 0;
    }

  private:
    friend SelectorLock acquireSelectorLock(std::string& errOut);
    explicit SelectorLock(int fd) : fd_(fd) {}
    int fd_ = -1;
};

[[nodiscard]] SelectorLock acquireSelectorLock(std::string& errOut);

[[nodiscard]] std::string runtimeDir();
[[nodiscard]] std::string getDefaultOutputDir();
[[nodiscard]] std::string generateFilename(Format fmt);
[[nodiscard]] std::string lastRegionStatePath();

[[nodiscard]] Region loadLastRegion(const std::string& statePath);
bool saveLastRegion(const std::string& statePath, const Region& reg);
bool resetLastRegion(const std::string& statePath);

[[nodiscard]] std::string detectFocusedOutputName();

/// Captures the active window on niri using NIRI_SOCKET (`ScreenshotWindow` + `EventStream`).
[[nodiscard]] bool captureNiriWindowImage(bool showPointer, ImageBuffer& out, std::string& errOut);

struct HyprWindowGeom {
    Region region;
    std::string output;
};

/// Queries active window geometry via `hyprctl -j activewindow`.
[[nodiscard]] std::optional<HyprWindowGeom> getHyprlandActiveWindow();

}  // namespace dms::screenshot
