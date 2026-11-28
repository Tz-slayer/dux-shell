#pragma once

#include "screenshot/screenshot_types.hpp"

#include <optional>
#include <string>
#include <vector>

namespace dms::screenshot {

struct CapturedFrame {
    ImageBuffer image;
    Region region;
    double scale = 1.0;
};

struct InteractiveOutcome {
    bool cancelled = false;
    bool hasCapture = false;
    CapturedFrame capture;
};

/// Short-lived synchronous Wayland client for screencopy and interactive layer-shell selection.
class WaylandCaptureSession {
  public:
    WaylandCaptureSession();
    ~WaylandCaptureSession();

    WaylandCaptureSession(const WaylandCaptureSession&) = delete;
    WaylandCaptureSession& operator=(const WaylandCaptureSession&) = delete;

    [[nodiscard]] bool connect(std::string& errOut);
    void disconnect();

    [[nodiscard]] const std::vector<OutputInfo>& outputs() const {
        return outputs_;
    }

    [[nodiscard]] std::optional<CapturedFrame> captureFullOutput(
        const std::string& preferredName, bool includeCursor, std::string& errOut);

    [[nodiscard]] std::optional<CapturedFrame> captureNamedOutput(
        const std::string& name, bool includeCursor, std::string& errOut);

    [[nodiscard]] std::optional<CapturedFrame> captureAllOutputs(bool includeCursor, std::string& errOut);

    [[nodiscard]] std::optional<CapturedFrame> captureLogicalRegion(
        const Region& region, bool includeCursor, std::string& errOut);

    [[nodiscard]] InteractiveOutcome selectAndCaptureRegion(
        const ScreenshotOptions& opts, const std::optional<Region>& initialSelection, std::string& errOut);

    struct Impl;

  private:
    Impl* impl_ = nullptr;
    std::vector<OutputInfo> outputs_;
};

}  // namespace dms::screenshot
