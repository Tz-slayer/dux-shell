#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace dms::matugen {

struct HctColor {
    double hue = 0.0;
    double chroma = 0.0;
    double tone = 0.0;
};

/// Normalizes a 6-digit hex color to lowercase "#rrggbb".
std::optional<std::string> normalizeHexColor(std::string_view value, std::string* errOut = nullptr);

/// Parses "#rrggbb" or "rrggbb" into ARGB (0xffRRGGBB).
std::optional<uint32_t> parseHexArgb(std::string_view hex);

/// Formats ARGB into lowercase "#rrggbb".
std::string argbToHex(uint32_t argb);

/// Normalizes an angle in degrees into [0, 360].
double normalizeDegrees(double deg);

/// Normalizes an integer angle in degrees into [0, 359].
int normalizeDegreesInt(int deg);

/// Linear interpolation between start and stop by amount.
double lerpDouble(double start, double stop, double amount);

/// Converts CIE L* [0..100] to relative luminance Y [0..100].
double yFromLstar(double lstar);

/// Converts relative luminance Y [0..100] to CIE L* [0..100].
double lstarFromY(double y);

/// Reports whether hue falls in Material's yellow range [105, 125).
bool isYellowHue(double hue);

/// Reports whether hue falls in Material's blue range [250, 270).
bool isBlueHue(double hue);

/// Reports whether hue falls in Material's cyan range [170, 207).
bool isCyanHue(double hue);

/// Lightens dark yellow-green ("disliked") HCT colors to tone 70.
HctColor fixIfDisliked(const HctColor& c);

/// Computes Material contrast ratio [1..21] between two CIE L* tones.
double ratioOfTones(double toneA, double toneB);

/// Returns a tone >= tone satisfying ratio, or -1 if impossible.
double lighterTone(double tone, double ratio);

/// Returns a tone <= tone satisfying ratio, or -1 if impossible.
double darkerTone(double tone, double ratio);

/// Like lighterTone, returning 100.0 when impossible.
double lighterToneUnsafe(double tone, double ratio);

/// Like darkerTone, returning 0.0 when impossible.
double darkerToneUnsafe(double tone, double ratio);

/// Converts ARGB to Material Design 3 HCT (CAM16 hue/chroma + CIE L* tone).
HctColor argbToHct(uint32_t argb);

/// Solves HCT back into the closest in-gamut sRGB ARGB using Material's exact solver.
uint32_t hctToArgb(double hue, double chroma, double tone);

/// Quantizes an image with Celebi (Wu + K-means) and picks the prominent colorful seed color (#rrggbb).
std::optional<std::string> extractSourceColor(const std::string& imagePath, std::string* errOut = nullptr);

/// Rasterizes an SVG wallpaper to a temporary PNG file (max 512px) for matugen 4.x compatibility.
std::optional<std::string> stageSvgToTempPng(const std::string& svgPath, std::string* errOut = nullptr);

/// Generates the full 16-color dank16 / dank16term variant JSON object consumed by matugen templates.
std::string generateDank16VariantJson(
    std::string_view primaryDark,
    std::string_view primaryLight,
    std::string_view surfaceDark,
    std::string_view surfaceLight,
    std::string_view containerDark,
    std::string_view containerLight,
    bool lightMode,
    std::string_view profile);

/// Reports whether spec ("2025" / "dms") overrides the given matugen scheme type.
bool specSupportsScheme(std::string_view spec, std::string_view schemeType);

/// Generates the Material role map JSON ({"role":{"dark":{"color":"#..."},"light":...,"default":...}}).
std::optional<std::string> generateSpecColorsJson(
    std::string_view seedHex,
    std::string_view schemeType,
    double contrast,
    bool lightMode,
    std::string_view spec,
    std::string* errOut = nullptr,
    std::string_view surfaceTint = {});

/// Maps a hex primary color to the nearest GNOME/Adwaita accent-color name.
std::string closestAdwaitaAccent(std::string_view primaryHex);

}  // namespace dms::matugen
