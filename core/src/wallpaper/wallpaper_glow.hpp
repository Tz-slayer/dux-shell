#pragma once

#include <string>

namespace dms::wallpaper {

struct GlowMaskRequest {
    std::string imagePath;
    std::string cacheDir;
    int threshold = 50;          // 0..100
    std::string colors = "hue";  // "hue" | "all" | "light"
    bool force = false;
};

struct GlowMaskResult {
    std::string corePath;
    std::string infoPath;
    std::string distPath;
    std::string colorsPath;
    int width = 0;
    int height = 0;
    std::string color;
    double share = 0.0;
    int spots = 0;
    double minX = 0.0;
    double minY = 0.0;
    double maxX = 1.0;
    double maxY = 1.0;
    bool cached = false;
};

/// Returns the default cache folder for wallpaper glow masks (`~/.cache/dms/wallpaper-glow`).
[[nodiscard]] std::string defaultGlowCacheDir();

/// Computes (or loads from disk cache) the glow mask textures and bounding box for a wallpaper image.
bool computeGlowMask(const GlowMaskRequest& req, GlowMaskResult* out, std::string* errOut = nullptr);

}  // namespace dms::wallpaper
