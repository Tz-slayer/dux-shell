#pragma once

#include "screenshot/screenshot_types.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace dms::screenshot {

/// Converts a raw wl_shm buffer into normalized top-down RGBA8888.
[[nodiscard]] ImageBuffer normalizeShmPixels(
    const uint8_t* src,
    int width,
    int height,
    int stride,
    uint32_t wlShmFormat,
    bool yInverted);

/// Applies the inverse of a wl_output_transform (0..7) so rotated/flipped outputs become upright.
[[nodiscard]] ImageBuffer applyInverseTransform(const ImageBuffer& src, int32_t wlTransform);

/// Crops a sub-rectangle clamped to image bounds.
[[nodiscard]] ImageBuffer cropImage(const ImageBuffer& src, int x, int y, int width, int height);

/// Bilinear/nearest blit from `src` into `dst` at `(dstX, dstY, dstW, dstH)`.
void blitScaledImage(ImageBuffer& dst, const ImageBuffer& src, int dstX, int dstY, int dstW, int dstH);

/// Decodes a PNG file from disk into normalized RGBA8888.
[[nodiscard]] bool decodePngFile(const std::string& path, ImageBuffer& out, std::string& errOut);

/// Decodes a binary 8-bit P6 PPM file from disk into normalized RGBA8888.
[[nodiscard]] bool decodePpmFile(const std::string& path, ImageBuffer& out, std::string& errOut);

/// Encodes `img` to memory bytes in `fmt` (`quality` 1-100 for JPEG).
[[nodiscard]] bool encodeImageBytes(
    const ImageBuffer& img,
    Format fmt,
    int quality,
    std::vector<uint8_t>& outBytes,
    std::string& errOut);

/// Writes `img` atomically (parent dirs created) to `filePath`.
[[nodiscard]] bool writeImageToFile(
    const ImageBuffer& img,
    const std::string& filePath,
    Format fmt,
    int quality,
    std::string& errOut);

}  // namespace dms::screenshot
