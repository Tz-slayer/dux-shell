#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace dms::screenshot {

enum class Mode {
    Region,
    Window,
    Full,
    All,
    Output,
    Last,
    Scroll,
    List,
    Draw,
    Finish,
};

enum class Format {
    Png,
    Jpeg,
    Ppm,
};

struct Region {
    int32_t x = 0;
    int32_t y = 0;
    int32_t width = 0;
    int32_t height = 0;
    std::string output;

    [[nodiscard]] bool isEmpty() const {
        return width <= 0 || height <= 0;
    }

    [[nodiscard]] std::string geometryString() const {
        return std::to_string(x) + "," + std::to_string(y) + " " + std::to_string(width) + "x" +
               std::to_string(height);
    }
};

struct OutputInfo {
    std::string name;
    int32_t rawX = 0;
    int32_t rawY = 0;
    int32_t modeWidth = 0;
    int32_t modeHeight = 0;
    int32_t scale = 1;
    int32_t transform = 0;
    bool hasLogicalPos = false;
    int32_t logicalX = 0;
    int32_t logicalY = 0;
    bool hasLogicalSize = false;
    int32_t logicalWidth = 0;
    int32_t logicalHeight = 0;

    [[nodiscard]] double effectiveScale() const;
    [[nodiscard]] Region logicalBounds() const;
};

/// Normalized top-down tightly packed RGBA8888 pixel buffer.
struct ImageBuffer {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgba;

    [[nodiscard]] bool valid() const {
        return width > 0 && height > 0 && rgba.size() == static_cast<size_t>(width) * static_cast<size_t>(height) * 4U;
    }
};

struct ScreenshotOptions {
    Mode mode = Mode::Region;
    std::string outputName;
    bool cursor = false;
    Format format = Format::Png;
    int quality = 90;
    std::string outputDir;
    std::string filename;
    bool clipboard = true;
    bool clipboardFile = false;
    bool saveFile = true;
    bool notify = true;
    bool noConfirm = false;
    bool annotate = false;
    bool reset = false;
    bool toStdout = false;
    bool json = false;
    bool geometryOnly = false;
    bool allowMultiple = false;
    std::string hud = "auto";
    int intervalMs = 45;
    bool showHelp = false;

    std::string finishMode;
    std::string finishPath;
    int finishWidth = 0;
    int finishHeight = 0;

    struct ExplicitFlags {
        bool dir = false;
        bool format = false;
        bool quality = false;
        bool cursor = false;
        bool hud = false;
        bool interval = false;
        bool noClipboard = false;
        bool noFile = false;
        bool clipboardFile = false;
        bool noNotify = false;
        bool noConfirm = false;
        bool annotate = false;
    } explicitFlags;
};

/// Parses `dms screenshot ...` CLI arguments (args[0] == "screenshot").
[[nodiscard]] bool parseScreenshotArgs(
    const std::vector<std::string>& args,
    ScreenshotOptions& opts,
    std::string& errOut);

[[nodiscard]] std::string formatMimeType(Format fmt);
[[nodiscard]] std::string formatExtension(Format fmt);

}  // namespace dms::screenshot
