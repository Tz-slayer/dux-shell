#include "matugen/matugen_color.hpp"

#include "ipc/json_codec.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace dms::matugen {

namespace {

enum class Variant {
    Monochrome,
    Neutral,
    TonalSpot,
    Vibrant,
    Expressive,
    Fidelity,
    Content,
    Rainbow,
    FruitSalad,
};

enum class Version {
    V2021,
    V2025,
};

enum class Platform {
    Phone,
    Watch,
};

enum class TonePolarity {
    Darker,
    Lighter,
    Nearer,
    Farther,
    RelativeDarker,
    RelativeLighter,
};

enum class Constraint {
    Exact,
    Nearer,
    Farther,
};

struct ContrastCurve {
    double low = 1.0;
    double normal = 1.0;
    double medium = 1.0;
    double high = 1.0;

    double get(double contrast) const {
        if (contrast <= -1.0) {
            return low;
        }
        if (contrast < 0.0) {
            return lerpDouble(low, normal, contrast + 1.0);
        }
        if (contrast < 0.5) {
            return lerpDouble(normal, medium, contrast / 0.5);
        }
        if (contrast < 1.0) {
            return lerpDouble(medium, high, (contrast - 0.5) / 0.5);
        }
        return high;
    }
};

ContrastCurve getCurve(double defaultContrast) {
    if (defaultContrast == 1.5) return {1.5, 1.5, 3.0, 5.5};
    if (defaultContrast == 3.0) return {3.0, 3.0, 4.5, 7.0};
    if (defaultContrast == 4.5) return {4.5, 4.5, 7.0, 11.0};
    if (defaultContrast == 6.0) return {6.0, 6.0, 7.0, 11.0};
    if (defaultContrast == 7.0) return {7.0, 7.0, 11.0, 21.0};
    if (defaultContrast == 9.0) return {9.0, 9.0, 11.0, 21.0};
    if (defaultContrast == 11.0) return {11.0, 11.0, 21.0, 21.0};
    if (defaultContrast == 21.0) return {21.0, 21.0, 21.0, 21.0};
    return {defaultContrast, defaultContrast, 7.0, 21.0};
}

class KeyColor {
public:
    KeyColor(double hue, double requestedChroma) : hue_(hue), requestedChroma_(requestedChroma) {}

    HctColor create() {
        constexpr double kPivotTone = 50.0;
        constexpr double kStep = 1.0;
        constexpr double kEpsilon = 0.01;
        double lower = 0.0;
        double upper = 100.0;
        while (lower < upper) {
            const double mid = std::floor((lower + upper) / 2.0);
            const bool ascending = maxChroma(mid) < maxChroma(mid + kStep);
            const bool sufficient = maxChroma(mid) >= requestedChroma_ - kEpsilon;
            if (sufficient) {
                if (std::abs(lower - kPivotTone) < std::abs(upper - kPivotTone)) {
                    upper = mid;
                } else {
                    if (lower == mid) {
                        return argbToHct(hctToArgb(hue_, requestedChroma_, lower));
                    }
                    lower = mid;
                }
            } else {
                if (ascending) {
                    lower = mid + kStep;
                } else {
                    upper = mid;
                }
            }
        }
        return argbToHct(hctToArgb(hue_, requestedChroma_, lower));
    }

private:
    double maxChroma(double tone) {
        if (auto it = cache_.find(tone); it != cache_.end()) {
            return it->second;
        }
        const double ch = argbToHct(hctToArgb(hue_, 200.0, tone)).chroma;
        cache_[tone] = ch;
        return ch;
    }

    double hue_ = 0.0;
    double requestedChroma_ = 0.0;
    std::unordered_map<double, double> cache_;
};

class TonalPalette {
public:
    double hue = 0.0;
    double chroma = 0.0;
    HctColor keyColor;

    static TonalPalette fromHct(const HctColor& hct) {
        TonalPalette tp;
        tp.hue = hct.hue;
        tp.chroma = hct.chroma;
        tp.keyColor = hct;
        return tp;
    }

    static TonalPalette fromHueAndChroma(double h, double c) {
        TonalPalette tp;
        tp.hue = h;
        tp.chroma = c;
        tp.keyColor = KeyColor(h, c).create();
        return tp;
    }

    uint32_t tone(double t) const {
        if (auto it = cache_.find(t); it != cache_.end()) {
            return it->second;
        }
        uint32_t argb = 0;
        if (t == 99.0 && isYellowHue(hue)) {
            const uint32_t a = tone(98.0);
            const uint32_t b = tone(100.0);
            auto mean = [](uint32_t x, uint32_t y, int shift) -> uint32_t {
                const double vx = static_cast<double>((x >> shift) & 0xFFu);
                const double vy = static_cast<double>((y >> shift) & 0xFFu);
                return static_cast<uint32_t>(std::lround((vx + vy) / 2.0)) & 0xFFu;
            };
            argb = 0xFF000000u | (mean(a, b, 16) << 16) | (mean(a, b, 8) << 8) | mean(a, b, 0);
        } else {
            argb = hctToArgb(hue, chroma, t);
        }
        cache_[t] = argb;
        return argb;
    }

    HctColor getHct(double t) const { return argbToHct(tone(t)); }

    bool isBlue() const { return isBlueHue(hue); }
    bool isYellow() const { return isYellowHue(hue); }
    bool isCyan() const { return isCyanHue(hue); }

private:
    mutable std::unordered_map<double, uint32_t> cache_;
};

double findBestToneForChroma(double hue, double chroma, double tone, bool byDecreasingTone) {
    double answer = tone;
    HctColor best = argbToHct(hctToArgb(hue, chroma, answer));
    while (best.chroma < chroma) {
        if (tone < 0.0 || tone > 100.0) {
            break;
        }
        tone += byDecreasingTone ? -1.0 : 1.0;
        const HctColor candidate = argbToHct(hctToArgb(hue, chroma, tone));
        if (best.chroma < candidate.chroma) {
            best = candidate;
            answer = tone;
        }
    }
    return answer;
}

double tMaxC(const TonalPalette& palette, double lowerBound = 0.0, double upperBound = 100.0, double chromaMultiplier = 1.0) {
    const double answer = findBestToneForChroma(palette.hue, palette.chroma * chromaMultiplier, 100.0, true);
    return std::clamp(answer, lowerBound, upperBound);
}

double tMinC(const TonalPalette& palette, double lowerBound = 0.0, double upperBound = 100.0) {
    const double answer = findBestToneForChroma(palette.hue, palette.chroma, 0.0, false);
    return std::clamp(answer, lowerBound, upperBound);
}

double findDesiredChromaByTone(double hue, double chroma, double tone, bool byDecreasingTone) {
    double answer = tone;
    HctColor closest = argbToHct(hctToArgb(hue, chroma, tone));
    if (closest.chroma < chroma) {
        double chromaPeak = closest.chroma;
        while (closest.chroma < chroma) {
            answer += byDecreasingTone ? -1.0 : 1.0;
            const HctColor candidate = argbToHct(hctToArgb(hue, chroma, answer));
            if (chromaPeak > candidate.chroma) {
                break;
            }
            if (std::abs(candidate.chroma - chroma) < 0.4) {
                break;
            }
            if (std::abs(candidate.chroma - chroma) < std::abs(closest.chroma - chroma)) {
                closest = candidate;
            }
            chromaPeak = std::max(chromaPeak, candidate.chroma);
        }
    }
    return answer;
}

double getPiecewiseHue(const HctColor& source, const std::vector<double>& breakpoints, const std::vector<double>& hues) {
    const size_t size = std::min(hues.size(), breakpoints.size() - 1);
    for (size_t i = 0; i < size; ++i) {
        if (source.hue >= breakpoints[i] && source.hue < breakpoints[i + 1]) {
            return normalizeDegrees(hues[i]);
        }
    }
    return source.hue;
}

double getRotatedHue(const HctColor& source, const std::vector<double>& breakpoints, const std::vector<double>& rotations) {
    double rotation = getPiecewiseHue(source, breakpoints, rotations);
    if (breakpoints.size() <= 1 || rotations.empty()) {
        rotation = 0.0;
    }
    return normalizeDegrees(source.hue + rotation);
}

struct Scheme;
struct DynamicColor;

struct ToneDeltaPair {
    const DynamicColor* roleA = nullptr;
    const DynamicColor* roleB = nullptr;
    double delta = 0.0;
    TonePolarity polarity = TonePolarity::Darker;
    bool stayTogether = false;
    Constraint constraint = Constraint::Exact;
};

struct DynamicColor {
    using PaletteFn = std::function<TonalPalette(const Scheme&)>;
    using ToneFn = std::function<double(const Scheme&)>;
    using BgFn = std::function<const DynamicColor*(const Scheme&)>;
    using DeltaFn = std::function<std::optional<ToneDeltaPair>(const Scheme&)>;
    using CurveFn = std::function<std::optional<ContrastCurve>(const Scheme&)>;

    std::string name;
    PaletteFn palette;
    ToneFn tone;
    ToneFn chromaMultiplier;
    bool isBackground = false;
    BgFn background;
    BgFn secondBackground;
    DeltaFn toneDeltaPair;
    CurveFn contrastCurve;

    DynamicColor() = default;
    DynamicColor(std::string n,
                 PaletteFn pal,
                 ToneFn t,
                 ToneFn mult = {},
                 bool isBg = false,
                 BgFn bg = {},
                 BgFn bg2 = {},
                 DeltaFn tdp = {},
                 CurveFn cc = {})
        : name(std::move(n)),
          palette(std::move(pal)),
          tone(std::move(t)),
          chromaMultiplier(std::move(mult)),
          isBackground(isBg),
          background(std::move(bg)),
          secondBackground(std::move(bg2)),
          toneDeltaPair(std::move(tdp)),
          contrastCurve(std::move(cc)) {}

    double getTone(const Scheme& scheme) const;
    uint32_t getArgb(const Scheme& scheme) const;
};

struct Scheme {
    HctColor sourceColorHct;
    Variant variant = Variant::TonalSpot;
    bool dark = false;
    Platform platform = Platform::Phone;
    Version version = Version::V2021;
    double contrast = 0.0;
    TonalPalette primaryPalette;
    TonalPalette secondaryPalette;
    TonalPalette tertiaryPalette;
    TonalPalette neutralPalette;
    TonalPalette neutralVariantPalette;
    TonalPalette errorPalette;
};

bool tonePrefersLightForeground(double tone) {
    return std::llround(tone) < 60;
}

double foregroundTone(double bgTone, double ratio) {
    const double lighterT = lighterToneUnsafe(bgTone, ratio);
    const double darkerT = darkerToneUnsafe(bgTone, ratio);
    const double lighterR = ratioOfTones(lighterT, bgTone);
    const double darkerR = ratioOfTones(darkerT, bgTone);
    if (tonePrefersLightForeground(bgTone)) {
        const bool negligible =
            std::abs(lighterR - darkerR) < 0.1 && lighterR < ratio && darkerR < ratio;
        if (lighterR >= ratio || lighterR >= darkerR || negligible) {
            return lighterT;
        }
        return darkerT;
    }
    if (darkerR >= ratio || darkerR >= lighterR) {
        return darkerT;
    }
    return lighterT;
}

double getTone2021(const Scheme& scheme, const DynamicColor& dc) {
    const bool decreasingContrast = scheme.contrast < 0.0;
    if (dc.toneDeltaPair) {
        if (const auto tdp = dc.toneDeltaPair(scheme); tdp.has_value()) {
            const DynamicColor* roleA = tdp->roleA;
            const DynamicColor* roleB = tdp->roleB;
            const double delta = tdp->delta;
            const TonePolarity polarity = tdp->polarity;
            const bool stayTogether = tdp->stayTogether;

            const bool aIsNearer = polarity == TonePolarity::Nearer ||
                                   (polarity == TonePolarity::Lighter && !scheme.dark) ||
                                   (polarity == TonePolarity::Darker && scheme.dark);
            const DynamicColor* nearer = aIsNearer ? roleA : roleB;
            const DynamicColor* farther = aIsNearer ? roleB : roleA;
            const bool amNearer = (dc.name == nearer->name);
            const double expansionDir = scheme.dark ? 1.0 : -1.0;

            double nTone = nearer->tone(scheme);
            double fTone = farther->tone(scheme);

            if (dc.background && nearer->contrastCurve && farther->contrastCurve) {
                const DynamicColor* bg = dc.background(scheme);
                const auto nCurve = nearer->contrastCurve(scheme);
                const auto fCurve = farther->contrastCurve(scheme);
                if (bg != nullptr && nCurve.has_value() && fCurve.has_value()) {
                    const double bgTone = bg->getTone(scheme);
                    const double nContrast = nCurve->get(scheme.contrast);
                    const double fContrast = fCurve->get(scheme.contrast);
                    if (ratioOfTones(bgTone, nTone) < nContrast) {
                        nTone = foregroundTone(bgTone, nContrast);
                    }
                    if (ratioOfTones(bgTone, fTone) < fContrast) {
                        fTone = foregroundTone(bgTone, fContrast);
                    }
                    if (decreasingContrast) {
                        nTone = foregroundTone(bgTone, nContrast);
                        fTone = foregroundTone(bgTone, fContrast);
                    }
                }
            }

            if ((fTone - nTone) * expansionDir < delta) {
                fTone = std::clamp(nTone + delta * expansionDir, 0.0, 100.0);
                if ((fTone - nTone) * expansionDir < delta) {
                    nTone = std::clamp(fTone - delta * expansionDir, 0.0, 100.0);
                }
            }

            if (nTone >= 50.0 && nTone < 60.0) {
                if (expansionDir > 0.0) {
                    nTone = 60.0;
                    fTone = std::max(fTone, nTone + delta * expansionDir);
                } else {
                    nTone = 49.0;
                    fTone = std::min(fTone, nTone + delta * expansionDir);
                }
            } else if (fTone >= 50.0 && fTone < 60.0) {
                if (stayTogether) {
                    if (expansionDir > 0.0) {
                        nTone = 60.0;
                        fTone = std::max(fTone, nTone + delta * expansionDir);
                    } else {
                        nTone = 49.0;
                        fTone = std::min(fTone, nTone + delta * expansionDir);
                    }
                } else {
                    fTone = (expansionDir > 0.0) ? 60.0 : 49.0;
                }
            }

            return amNearer ? nTone : fTone;
        }
    }

    double answer = dc.tone(scheme);
    const DynamicColor* bg = dc.background ? dc.background(scheme) : nullptr;
    const std::optional<ContrastCurve> cc = dc.contrastCurve ? dc.contrastCurve(scheme) : std::nullopt;
    if (bg == nullptr || !cc.has_value()) {
        return answer;
    }

    const double bgTone = bg->getTone(scheme);
    const double desiredRatio = cc->get(scheme.contrast);
    if (ratioOfTones(bgTone, answer) < desiredRatio || decreasingContrast) {
        answer = foregroundTone(bgTone, desiredRatio);
    }

    if (dc.isBackground && answer >= 50.0 && answer < 60.0) {
        answer = (ratioOfTones(49.0, bgTone) >= desiredRatio) ? 49.0 : 60.0;
    }

    const DynamicColor* bg2 = dc.secondBackground ? dc.secondBackground(scheme) : nullptr;
    if (bg2 == nullptr) {
        return answer;
    }

    const double bgTone1 = bgTone;
    const double bgTone2 = bg2->getTone(scheme);
    const double upper = std::max(bgTone1, bgTone2);
    const double lower = std::min(bgTone1, bgTone2);
    if (ratioOfTones(upper, answer) >= desiredRatio && ratioOfTones(lower, answer) >= desiredRatio) {
        return answer;
    }

    const double lightOpt = lighterTone(upper, desiredRatio);
    const double darkOpt = darkerTone(lower, desiredRatio);
    std::vector<double> avail;
    if (lightOpt != -1.0) avail.push_back(lightOpt);
    if (darkOpt != -1.0) avail.push_back(darkOpt);

    if (tonePrefersLightForeground(bgTone1) || tonePrefersLightForeground(bgTone2)) {
        return (lightOpt < 0.0) ? 100.0 : lightOpt;
    }
    if (avail.size() == 1) {
        return avail[0];
    }
    return (darkOpt < 0.0) ? 0.0 : darkOpt;
}

double getTone2025(const Scheme& scheme, const DynamicColor& dc) {
    if (dc.toneDeltaPair) {
        if (const auto tdp = dc.toneDeltaPair(scheme); tdp.has_value()) {
            const DynamicColor* roleA = tdp->roleA;
            const DynamicColor* roleB = tdp->roleB;
            const TonePolarity polarity = tdp->polarity;
            const Constraint constraint = tdp->constraint;
            const double delta = tdp->delta;

            double absoluteDelta = delta;
            if (polarity == TonePolarity::Darker ||
                (polarity == TonePolarity::RelativeLighter && scheme.dark) ||
                (polarity == TonePolarity::RelativeDarker && !scheme.dark)) {
                absoluteDelta = -delta;
            }

            const bool amRoleA = (dc.name == roleA->name);
            const DynamicColor* selfRole = amRoleA ? roleA : roleB;
            const DynamicColor* refRole = amRoleA ? roleB : roleA;

            double selfTone = selfRole->tone(scheme);
            const double refTone = refRole->getTone(scheme);
            const double relativeDelta = amRoleA ? absoluteDelta : -absoluteDelta;

            switch (constraint) {
            case Constraint::Exact:
                selfTone = std::clamp(refTone + relativeDelta, 0.0, 100.0);
                break;
            case Constraint::Nearer:
                if (relativeDelta > 0.0) {
                    selfTone = std::clamp(std::clamp(selfTone, refTone, refTone + relativeDelta), 0.0, 100.0);
                } else {
                    selfTone = std::clamp(std::clamp(selfTone, refTone + relativeDelta, refTone), 0.0, 100.0);
                }
                break;
            case Constraint::Farther:
                if (relativeDelta > 0.0) {
                    selfTone = std::clamp(selfTone, refTone + relativeDelta, 100.0);
                } else {
                    selfTone = std::clamp(selfTone, 0.0, refTone + relativeDelta);
                }
                break;
            }

            if (dc.background && dc.contrastCurve) {
                if (const DynamicColor* bg = dc.background(scheme)) {
                    if (const auto cc = dc.contrastCurve(scheme)) {
                        const double bgTone = bg->getTone(scheme);
                        const double desired = cc->get(scheme.contrast);
                        if (ratioOfTones(bgTone, selfTone) < desired || scheme.contrast < 0.0) {
                            selfTone = foregroundTone(bgTone, desired);
                        }
                    }
                }
            }

            if (dc.isBackground && !dc.name.ends_with("_fixed_dim")) {
                selfTone = (selfTone >= 57.0) ? std::clamp(selfTone, 65.0, 100.0) : std::clamp(selfTone, 0.0, 49.0);
            }
            return selfTone;
        }
    }

    double answer = dc.tone(scheme);
    const DynamicColor* bg = dc.background ? dc.background(scheme) : nullptr;
    const std::optional<ContrastCurve> cc = dc.contrastCurve ? dc.contrastCurve(scheme) : std::nullopt;
    if (bg == nullptr || !cc.has_value()) {
        return answer;
    }

    const double bgTone = bg->getTone(scheme);
    const double desiredRatio = cc->get(scheme.contrast);
    if (ratioOfTones(bgTone, answer) < desiredRatio || scheme.contrast < 0.0) {
        answer = foregroundTone(bgTone, desiredRatio);
    }

    if (dc.isBackground && !dc.name.ends_with("_fixed_dim")) {
        answer = (answer >= 57.0) ? std::clamp(answer, 65.0, 100.0) : std::clamp(answer, 0.0, 49.0);
    }

    const DynamicColor* bg2 = dc.secondBackground ? dc.secondBackground(scheme) : nullptr;
    if (bg2 == nullptr) {
        return answer;
    }

    const double bgTone1 = bgTone;
    const double bgTone2 = bg2->getTone(scheme);
    const double upper = std::max(bgTone1, bgTone2);
    const double lower = std::min(bgTone1, bgTone2);
    if (ratioOfTones(upper, answer) >= desiredRatio && ratioOfTones(lower, answer) >= desiredRatio) {
        return answer;
    }

    const double lightOpt = lighterTone(upper, desiredRatio);
    const double darkOpt = darkerTone(lower, desiredRatio);
    std::vector<double> avail;
    if (lightOpt != -1.0) avail.push_back(lightOpt);
    if (darkOpt != -1.0) avail.push_back(darkOpt);

    if (tonePrefersLightForeground(bgTone1) || tonePrefersLightForeground(bgTone2)) {
        return (lightOpt < 0.0) ? 100.0 : lightOpt;
    }
    if (avail.size() == 1) {
        return avail[0];
    }
    return (darkOpt < 0.0) ? 0.0 : darkOpt;
}

double DynamicColor::getTone(const Scheme& scheme) const {
    return (scheme.version == Version::V2025) ? getTone2025(scheme, *this) : getTone2021(scheme, *this);
}

uint32_t DynamicColor::getArgb(const Scheme& scheme) const {
    const TonalPalette tp = palette(scheme);
    const double t = getTone(scheme);
    if (scheme.version == Version::V2025) {
        const double mult = chromaMultiplier ? chromaMultiplier(scheme) : 1.0;
        if (mult != 1.0) {
            const double ch = tp.chroma * mult;
            if (t == 99.0 && isYellowHue(tp.hue)) {
                return TonalPalette::fromHueAndChroma(tp.hue, ch).tone(t);
            }
            return hctToArgb(tp.hue, ch, t);
        }
    }
    return tp.tone(t);
}

DynamicColor makeColorDefaults(DynamicColor dc) {
    if (!dc.tone) {
        if (!dc.background) {
            dc.tone = [](const Scheme&) { return 50.0; };
        } else {
            auto bgFn = dc.background;
            dc.tone = [bgFn](const Scheme& s) {
                const DynamicColor* bg = bgFn(s);
                return bg != nullptr ? bg->getTone(s) : 50.0;
            };
        }
    }
    return dc;
}

DynamicColor extend2025(const DynamicColor& orig, DynamicColor ext) {
    ext = makeColorDefaults(std::move(ext));
    DynamicColor out;
    out.name = orig.name;
    out.isBackground = orig.isBackground;
    out.palette = [orig, ext](const Scheme& s) {
        return (s.version == Version::V2025) ? ext.palette(s) : orig.palette(s);
    };
    out.tone = [orig, ext](const Scheme& s) {
        return (s.version == Version::V2025) ? ext.tone(s) : orig.tone(s);
    };
    out.chromaMultiplier = [orig, ext](const Scheme& s) {
        const auto& fn = (s.version == Version::V2025) ? ext.chromaMultiplier : orig.chromaMultiplier;
        return fn ? fn(s) : 1.0;
    };
    out.background = [orig, ext](const Scheme& s) -> const DynamicColor* {
        const auto& fn = (s.version == Version::V2025) ? ext.background : orig.background;
        return fn ? fn(s) : nullptr;
    };
    out.secondBackground = [orig, ext](const Scheme& s) -> const DynamicColor* {
        const auto& fn = (s.version == Version::V2025) ? ext.secondBackground : orig.secondBackground;
        return fn ? fn(s) : nullptr;
    };
    out.contrastCurve = [orig, ext](const Scheme& s) -> std::optional<ContrastCurve> {
        const auto& fn = (s.version == Version::V2025) ? ext.contrastCurve : orig.contrastCurve;
        return fn ? fn(s) : std::nullopt;
    };
    out.toneDeltaPair = [orig, ext](const Scheme& s) -> std::optional<ToneDeltaPair> {
        const auto& fn = (s.version == Version::V2025) ? ext.toneDeltaPair : orig.toneDeltaPair;
        return fn ? fn(s) : std::nullopt;
    };
    return out;
}

// Holds all Material role definitions (both 2021 and 2025-extended) without recursion issues.
struct MaterialSpecRegistry {
    // 2021 roles
    DynamicColor r21_primaryKey, r21_secondaryKey, r21_tertiaryKey, r21_neutralKey, r21_neutralVariantKey, r21_errorKey;
    DynamicColor r21_background, r21_onBackground, r21_surface, r21_surfaceDim, r21_surfaceBright;
    DynamicColor r21_surfaceContainerLowest, r21_surfaceContainerLow, r21_surfaceContainer, r21_surfaceContainerHigh, r21_surfaceContainerHighest;
    DynamicColor r21_onSurface, r21_surfaceVariant, r21_onSurfaceVariant, r21_inverseSurface, r21_inverseOnSurface;
    DynamicColor r21_outline, r21_outlineVariant, r21_shadow, r21_scrim, r21_surfaceTint;
    DynamicColor r21_primary, r21_onPrimary, r21_primaryContainer, r21_onPrimaryContainer, r21_inversePrimary;
    DynamicColor r21_secondary, r21_onSecondary, r21_secondaryContainer, r21_onSecondaryContainer;
    DynamicColor r21_tertiary, r21_onTertiary, r21_tertiaryContainer, r21_onTertiaryContainer;
    DynamicColor r21_error, r21_onError, r21_errorContainer, r21_onErrorContainer;
    DynamicColor r21_primaryFixed, r21_primaryFixedDim, r21_onPrimaryFixed, r21_onPrimaryFixedVariant;
    DynamicColor r21_secondaryFixed, r21_secondaryFixedDim, r21_onSecondaryFixed, r21_onSecondaryFixedVariant;
    DynamicColor r21_tertiaryFixed, r21_tertiaryFixedDim, r21_onTertiaryFixed, r21_onTertiaryFixedVariant;

    // 2025-extended roles (+ *_dim)
    DynamicColor background, onBackground, surface, surfaceDim, surfaceBright;
    DynamicColor surfaceContainerLowest, surfaceContainerLow, surfaceContainer, surfaceContainerHigh, surfaceContainerHighest;
    DynamicColor onSurface, surfaceVariant, onSurfaceVariant, inverseSurface, inverseOnSurface;
    DynamicColor outline, outlineVariant, surfaceTint;
    DynamicColor primary, primaryDim, onPrimary, primaryContainer, onPrimaryContainer, inversePrimary;
    DynamicColor secondary, secondaryDim, onSecondary, secondaryContainer, onSecondaryContainer;
    DynamicColor tertiary, tertiaryDim, onTertiary, tertiaryContainer, onTertiaryContainer;
    DynamicColor error, errorDim, onError, errorContainer, onErrorContainer;
    DynamicColor primaryFixed, primaryFixedDim, onPrimaryFixed, onPrimaryFixedVariant;
    DynamicColor secondaryFixed, secondaryFixedDim, onSecondaryFixed, onSecondaryFixedVariant;
    DynamicColor tertiaryFixed, tertiaryFixedDim, onTertiaryFixed, onTertiaryFixedVariant;

    static const MaterialSpecRegistry& instance() {
        static const MaterialSpecRegistry kReg;
        return kReg;
    }

    const DynamicColor* highestSurface2021(const Scheme& s) const {
        return s.dark ? &r21_surfaceBright : &r21_surfaceDim;
    }
    const DynamicColor* highestSurface2025(const Scheme& s) const {
        return s.dark ? &surfaceBright : &surfaceDim;
    }
    const DynamicColor* accentBackground2025(const Scheme& s) const {
        return (s.platform == Platform::Phone) ? highestSurface2025(s) : &surfaceContainerHigh;
    }
    const DynamicColor* containerBackground2025(const Scheme& s) const {
        return (s.platform == Platform::Phone) ? highestSurface2025(s) : nullptr;
    }

    MaterialSpecRegistry() {
        auto isFidelity = [](const Scheme& s) {
            return s.variant == Variant::Fidelity || s.variant == Variant::Content;
        };
        auto isMono = [](const Scheme& s) { return s.variant == Variant::Monochrome; };
        auto isPhone = [](const Scheme& s) { return s.platform == Platform::Phone; };
        auto phoneCurve = [&](const Scheme& s, double phone, double watch) -> ContrastCurve {
            return isPhone(s) ? getCurve(phone) : getCurve(watch);
        };
        auto containerCurve = [&](const Scheme& s) -> std::optional<ContrastCurve> {
            if (isPhone(s) && s.contrast > 0.0) return getCurve(1.5);
            return std::nullopt;
        };
        auto lightStd = [](const Scheme& s) {
            Scheme l = s;
            l.dark = false;
            l.contrast = 0.0;
            return l;
        };
        auto neutralTone = [](const Scheme& s, double yellow, double vibrant, double other) {
            if (s.neutralPalette.isYellow()) return yellow;
            if (s.variant == Variant::Vibrant) return vibrant;
            return other;
        };
        auto surfaceChroma = [](const Scheme& s, double neutral, double tonalSpot, double expressive, double expYellow, double vibrant) {
            switch (s.variant) {
            case Variant::Neutral: return neutral;
            case Variant::TonalSpot: return tonalSpot;
            case Variant::Expressive: return s.neutralPalette.isYellow() ? expYellow : expressive;
            case Variant::Vibrant: return vibrant;
            default: return 1.0;
            }
        };
        auto onSurfaceChroma = [isPhone, surfaceChroma](const Scheme& s) {
            if (!isPhone(s)) return 1.0;
            return surfaceChroma(s, 2.2, 1.7, 1.6, s.dark ? 3.0 : 2.3, 1.0);
        };

        auto priOf = [](const Scheme& s) { return s.primaryPalette; };
        auto secOf = [](const Scheme& s) { return s.secondaryPalette; };
        auto terOf = [](const Scheme& s) { return s.tertiaryPalette; };
        auto neuOf = [](const Scheme& s) { return s.neutralPalette; };
        auto nvOf = [](const Scheme& s) { return s.neutralVariantPalette; };
        auto errOf = [](const Scheme& s) { return s.errorPalette; };

        // --- Palette Key Colors ---
        r21_primaryKey = makeColorDefaults({"primary_palette_key_color", priOf, [](const Scheme& s) { return s.primaryPalette.keyColor.tone; }});
        r21_secondaryKey = makeColorDefaults({"secondary_palette_key_color", secOf, [](const Scheme& s) { return s.secondaryPalette.keyColor.tone; }});
        r21_tertiaryKey = makeColorDefaults({"tertiary_palette_key_color", terOf, [](const Scheme& s) { return s.tertiaryPalette.keyColor.tone; }});
        r21_neutralKey = makeColorDefaults({"neutral_palette_key_color", neuOf, [](const Scheme& s) { return s.neutralPalette.keyColor.tone; }});
        r21_neutralVariantKey = makeColorDefaults({"neutral_variant_palette_key_color", nvOf, [](const Scheme& s) { return s.neutralVariantPalette.keyColor.tone; }});
        r21_errorKey = makeColorDefaults({"error_palette_key_color", errOf, [](const Scheme& s) { return s.errorPalette.keyColor.tone; }});

        // --- 2021 Roles ---
        r21_background = makeColorDefaults({"background", neuOf, [](const Scheme& s) { return s.dark ? 6.0 : 98.0; }, {}, true});
        r21_onBackground = makeColorDefaults({"on_background", neuOf, [](const Scheme& s) { return s.dark ? 90.0 : 10.0; }, {}, false, [this](const Scheme&) { return &r21_background; }, {}, {}, [](const Scheme&) { return ContrastCurve{3.0, 3.0, 4.5, 7.0}; }});
        r21_surface = makeColorDefaults({"surface", neuOf, [](const Scheme& s) { return s.dark ? 6.0 : 98.0; }, {}, true});
        r21_surfaceDim = makeColorDefaults({"surface_dim", neuOf, [](const Scheme& s) { return s.dark ? 6.0 : ContrastCurve{87.0, 87.0, 80.0, 75.0}.get(s.contrast); }, {}, true});
        r21_surfaceBright = makeColorDefaults({"surface_bright", neuOf, [](const Scheme& s) { return s.dark ? ContrastCurve{24.0, 24.0, 29.0, 34.0}.get(s.contrast) : 98.0; }, {}, true});
        r21_surfaceContainerLowest = makeColorDefaults({"surface_container_lowest", neuOf, [](const Scheme& s) { return s.dark ? ContrastCurve{4.0, 4.0, 2.0, 0.0}.get(s.contrast) : 100.0; }, {}, true});
        r21_surfaceContainerLow = makeColorDefaults({"surface_container_low", neuOf, [](const Scheme& s) { return s.dark ? ContrastCurve{10.0, 10.0, 11.0, 12.0}.get(s.contrast) : ContrastCurve{96.0, 96.0, 96.0, 95.0}.get(s.contrast); }, {}, true});
        r21_surfaceContainer = makeColorDefaults({"surface_container", neuOf, [](const Scheme& s) { return s.dark ? ContrastCurve{12.0, 12.0, 16.0, 20.0}.get(s.contrast) : ContrastCurve{94.0, 94.0, 92.0, 90.0}.get(s.contrast); }, {}, true});
        r21_surfaceContainerHigh = makeColorDefaults({"surface_container_high", neuOf, [](const Scheme& s) { return s.dark ? ContrastCurve{17.0, 17.0, 21.0, 25.0}.get(s.contrast) : ContrastCurve{92.0, 92.0, 88.0, 85.0}.get(s.contrast); }, {}, true});
        r21_surfaceContainerHighest = makeColorDefaults({"surface_container_highest", neuOf, [](const Scheme& s) { return s.dark ? ContrastCurve{22.0, 22.0, 26.0, 30.0}.get(s.contrast) : ContrastCurve{90.0, 90.0, 84.0, 80.0}.get(s.contrast); }, {}, true});
        r21_onSurface = makeColorDefaults({"on_surface", neuOf, [](const Scheme& s) { return s.dark ? 90.0 : 10.0; }, {}, false, [this](const Scheme& s) { return highestSurface2021(s); }, {}, {}, [](const Scheme&) { return ContrastCurve{4.5, 7.0, 11.0, 21.0}; }});
        r21_surfaceVariant = makeColorDefaults({"surface_variant", nvOf, [](const Scheme& s) { return s.dark ? 30.0 : 90.0; }, {}, true});
        r21_onSurfaceVariant = makeColorDefaults({"on_surface_variant", nvOf, [](const Scheme& s) { return s.dark ? 80.0 : 30.0; }, {}, false, [this](const Scheme& s) { return highestSurface2021(s); }, {}, {}, [](const Scheme&) { return ContrastCurve{3.0, 4.5, 7.0, 11.0}; }});
        r21_inverseSurface = makeColorDefaults({"inverse_surface", neuOf, [](const Scheme& s) { return s.dark ? 90.0 : 20.0; }, {}, true});
        r21_inverseOnSurface = makeColorDefaults({"inverse_on_surface", neuOf, [](const Scheme& s) { return s.dark ? 20.0 : 95.0; }, {}, false, [this](const Scheme&) { return &r21_inverseSurface; }, {}, {}, [](const Scheme&) { return ContrastCurve{4.5, 7.0, 11.0, 21.0}; }});
        r21_outline = makeColorDefaults({"outline", nvOf, [](const Scheme& s) { return s.dark ? 60.0 : 50.0; }, {}, false, [this](const Scheme& s) { return highestSurface2021(s); }, {}, {}, [](const Scheme&) { return ContrastCurve{1.5, 3.0, 4.5, 7.0}; }});
        r21_outlineVariant = makeColorDefaults({"outline_variant", nvOf, [](const Scheme& s) { return s.dark ? 30.0 : 80.0; }, {}, false, [this](const Scheme& s) { return highestSurface2021(s); }, {}, {}, [](const Scheme&) { return ContrastCurve{1.0, 1.0, 3.0, 4.5}; }});
        r21_shadow = makeColorDefaults({"shadow", neuOf, [](const Scheme&) { return 0.0; }});
        r21_scrim = makeColorDefaults({"scrim", neuOf, [](const Scheme&) { return 0.0; }});
        r21_surfaceTint = makeColorDefaults({"surface_tint", priOf, [](const Scheme& s) { return s.dark ? 80.0 : 40.0; }, {}, true});

        r21_primary = makeColorDefaults({"primary", priOf, [isMono](const Scheme& s) { return isMono(s) ? (s.dark ? 100.0 : 0.0) : (s.dark ? 80.0 : 40.0); }, {}, true, [this](const Scheme& s) { return highestSurface2021(s); }, {}, [this](const Scheme&) { return ToneDeltaPair{&r21_primaryContainer, &r21_primary, 10.0, TonePolarity::Nearer, false}; }, [](const Scheme&) { return ContrastCurve{3.0, 4.5, 7.0, 7.0}; }});
        r21_onPrimary = makeColorDefaults({"on_primary", priOf, [isMono](const Scheme& s) { return isMono(s) ? (s.dark ? 10.0 : 90.0) : (s.dark ? 20.0 : 100.0); }, {}, false, [this](const Scheme&) { return &r21_primary; }, {}, {}, [](const Scheme&) { return ContrastCurve{4.5, 7.0, 11.0, 21.0}; }});
        r21_primaryContainer = makeColorDefaults({"primary_container", priOf, [isFidelity, isMono](const Scheme& s) { return isFidelity(s) ? s.sourceColorHct.tone : (isMono(s) ? (s.dark ? 85.0 : 25.0) : (s.dark ? 30.0 : 90.0)); }, {}, true, [this](const Scheme& s) { return highestSurface2021(s); }, {}, [this](const Scheme&) { return ToneDeltaPair{&r21_primaryContainer, &r21_primary, 10.0, TonePolarity::Nearer, false}; }, [](const Scheme&) { return ContrastCurve{1.0, 1.0, 3.0, 4.5}; }});
        r21_onPrimaryContainer = makeColorDefaults({"on_primary_container", priOf, [this, isFidelity, isMono](const Scheme& s) { return isFidelity(s) ? foregroundTone(r21_primaryContainer.tone(s), 4.5) : (isMono(s) ? (s.dark ? 0.0 : 100.0) : (s.dark ? 90.0 : 30.0)); }, {}, false, [this](const Scheme&) { return &r21_primaryContainer; }, {}, {}, [](const Scheme&) { return ContrastCurve{3.0, 4.5, 7.0, 11.0}; }});
        r21_inversePrimary = makeColorDefaults({"inverse_primary", priOf, [](const Scheme& s) { return s.dark ? 40.0 : 80.0; }, {}, false, [this](const Scheme&) { return &r21_inverseSurface; }, {}, {}, [](const Scheme&) { return ContrastCurve{3.0, 4.5, 7.0, 7.0}; }});

        r21_secondary = makeColorDefaults({"secondary", secOf, [](const Scheme& s) { return s.dark ? 80.0 : 40.0; }, {}, true, [this](const Scheme& s) { return highestSurface2021(s); }, {}, [this](const Scheme&) { return ToneDeltaPair{&r21_secondaryContainer, &r21_secondary, 10.0, TonePolarity::Nearer, false}; }, [](const Scheme&) { return ContrastCurve{3.0, 4.5, 7.0, 7.0}; }});
        r21_onSecondary = makeColorDefaults({"on_secondary", secOf, [isMono](const Scheme& s) { return isMono(s) ? (s.dark ? 10.0 : 100.0) : (s.dark ? 20.0 : 100.0); }, {}, false, [this](const Scheme&) { return &r21_secondary; }, {}, {}, [](const Scheme&) { return ContrastCurve{4.5, 7.0, 11.0, 21.0}; }});
        r21_secondaryContainer = makeColorDefaults({"secondary_container", secOf, [isFidelity, isMono](const Scheme& s) {
            const double init = s.dark ? 30.0 : 90.0;
            if (isMono(s)) return s.dark ? 30.0 : 85.0;
            if (!isFidelity(s)) return init;
            return findDesiredChromaByTone(s.secondaryPalette.hue, s.secondaryPalette.chroma, init, !s.dark);
        }, {}, true, [this](const Scheme& s) { return highestSurface2021(s); }, {}, [this](const Scheme&) { return ToneDeltaPair{&r21_secondaryContainer, &r21_secondary, 10.0, TonePolarity::Nearer, false}; }, [](const Scheme&) { return ContrastCurve{1.0, 1.0, 3.0, 4.5}; }});
        r21_onSecondaryContainer = makeColorDefaults({"on_secondary_container", secOf, [this, isFidelity, isMono](const Scheme& s) { return isMono(s) ? (s.dark ? 90.0 : 10.0) : (!isFidelity(s) ? (s.dark ? 90.0 : 30.0) : foregroundTone(r21_secondaryContainer.tone(s), 4.5)); }, {}, false, [this](const Scheme&) { return &r21_secondaryContainer; }, {}, {}, [](const Scheme&) { return ContrastCurve{3.0, 4.5, 7.0, 11.0}; }});

        r21_tertiary = makeColorDefaults({"tertiary", terOf, [isMono](const Scheme& s) { return isMono(s) ? (s.dark ? 90.0 : 25.0) : (s.dark ? 80.0 : 40.0); }, {}, true, [this](const Scheme& s) { return highestSurface2021(s); }, {}, [this](const Scheme&) { return ToneDeltaPair{&r21_tertiaryContainer, &r21_tertiary, 10.0, TonePolarity::Nearer, false}; }, [](const Scheme&) { return ContrastCurve{3.0, 4.5, 7.0, 7.0}; }});
        r21_onTertiary = makeColorDefaults({"on_tertiary", terOf, [isMono](const Scheme& s) { return isMono(s) ? (s.dark ? 10.0 : 90.0) : (s.dark ? 20.0 : 100.0); }, {}, false, [this](const Scheme&) { return &r21_tertiary; }, {}, {}, [](const Scheme&) { return ContrastCurve{4.5, 7.0, 11.0, 21.0}; }});
        r21_tertiaryContainer = makeColorDefaults({"tertiary_container", terOf, [isFidelity, isMono](const Scheme& s) {
            if (isMono(s)) return s.dark ? 60.0 : 49.0;
            if (!isFidelity(s)) return s.dark ? 30.0 : 90.0;
            return fixIfDisliked(s.tertiaryPalette.getHct(s.sourceColorHct.tone)).tone;
        }, {}, true, [this](const Scheme& s) { return highestSurface2021(s); }, {}, [this](const Scheme&) { return ToneDeltaPair{&r21_tertiaryContainer, &r21_tertiary, 10.0, TonePolarity::Nearer, false}; }, [](const Scheme&) { return ContrastCurve{1.0, 1.0, 3.0, 4.5}; }});
        r21_onTertiaryContainer = makeColorDefaults({"on_tertiary_container", terOf, [this, isFidelity, isMono](const Scheme& s) { return isMono(s) ? (s.dark ? 0.0 : 100.0) : (!isFidelity(s) ? (s.dark ? 90.0 : 30.0) : foregroundTone(r21_tertiaryContainer.tone(s), 4.5)); }, {}, false, [this](const Scheme&) { return &r21_tertiaryContainer; }, {}, {}, [](const Scheme&) { return ContrastCurve{3.0, 4.5, 7.0, 11.0}; }});

        r21_error = makeColorDefaults({"error", errOf, [](const Scheme& s) { return s.dark ? 80.0 : 40.0; }, {}, true, [this](const Scheme& s) { return highestSurface2021(s); }, {}, [this](const Scheme&) { return ToneDeltaPair{&r21_errorContainer, &r21_error, 10.0, TonePolarity::Nearer, false}; }, [](const Scheme&) { return ContrastCurve{3.0, 4.5, 7.0, 7.0}; }});
        r21_onError = makeColorDefaults({"on_error", errOf, [](const Scheme& s) { return s.dark ? 20.0 : 100.0; }, {}, false, [this](const Scheme&) { return &r21_error; }, {}, {}, [](const Scheme&) { return ContrastCurve{4.5, 7.0, 11.0, 21.0}; }});
        r21_errorContainer = makeColorDefaults({"error_container", errOf, [](const Scheme& s) { return s.dark ? 30.0 : 90.0; }, {}, true, [this](const Scheme& s) { return highestSurface2021(s); }, {}, [this](const Scheme&) { return ToneDeltaPair{&r21_errorContainer, &r21_error, 10.0, TonePolarity::Nearer, false}; }, [](const Scheme&) { return ContrastCurve{1.0, 1.0, 3.0, 4.5}; }});
        r21_onErrorContainer = makeColorDefaults({"on_error_container", errOf, [](const Scheme& s) { return s.dark ? 90.0 : 30.0; }, {}, false, [this](const Scheme&) { return &r21_errorContainer; }, {}, {}, [](const Scheme&) { return ContrastCurve{3.0, 4.5, 7.0, 11.0}; }});

        r21_primaryFixed = makeColorDefaults({"primary_fixed", priOf, [isMono](const Scheme& s) { return isMono(s) ? 40.0 : 90.0; }, {}, true, [this](const Scheme& s) { return highestSurface2021(s); }, {}, [this](const Scheme&) { return ToneDeltaPair{&r21_primaryFixed, &r21_primaryFixedDim, 10.0, TonePolarity::Lighter, true}; }, [](const Scheme&) { return ContrastCurve{1.0, 1.0, 3.0, 4.5}; }});
        r21_primaryFixedDim = makeColorDefaults({"primary_fixed_dim", priOf, [isMono](const Scheme& s) { return isMono(s) ? 30.0 : 80.0; }, {}, true, [this](const Scheme& s) { return highestSurface2021(s); }, {}, [this](const Scheme&) { return ToneDeltaPair{&r21_primaryFixed, &r21_primaryFixedDim, 10.0, TonePolarity::Lighter, true}; }, [](const Scheme&) { return ContrastCurve{1.0, 1.0, 3.0, 4.5}; }});
        r21_onPrimaryFixed = makeColorDefaults({"on_primary_fixed", priOf, [isMono](const Scheme& s) { return isMono(s) ? 100.0 : 10.0; }, {}, false, [this](const Scheme&) { return &r21_primaryFixedDim; }, [this](const Scheme&) { return &r21_primaryFixed; }, {}, [](const Scheme&) { return ContrastCurve{4.5, 7.0, 11.0, 21.0}; }});
        r21_onPrimaryFixedVariant = makeColorDefaults({"on_primary_fixed_variant", priOf, [isMono](const Scheme& s) { return isMono(s) ? 90.0 : 30.0; }, {}, false, [this](const Scheme&) { return &r21_primaryFixedDim; }, [this](const Scheme&) { return &r21_primaryFixed; }, {}, [](const Scheme&) { return ContrastCurve{3.0, 4.5, 7.0, 11.0}; }});

        r21_secondaryFixed = makeColorDefaults({"secondary_fixed", secOf, [isMono](const Scheme& s) { return isMono(s) ? 80.0 : 90.0; }, {}, true, [this](const Scheme& s) { return highestSurface2021(s); }, {}, [this](const Scheme&) { return ToneDeltaPair{&r21_secondaryFixed, &r21_secondaryFixedDim, 10.0, TonePolarity::Lighter, true}; }, [](const Scheme&) { return ContrastCurve{1.0, 1.0, 3.0, 4.5}; }});
        r21_secondaryFixedDim = makeColorDefaults({"secondary_fixed_dim", secOf, [isMono](const Scheme& s) { return isMono(s) ? 70.0 : 80.0; }, {}, true, [this](const Scheme& s) { return highestSurface2021(s); }, {}, [this](const Scheme&) { return ToneDeltaPair{&r21_secondaryFixed, &r21_secondaryFixedDim, 10.0, TonePolarity::Lighter, true}; }, [](const Scheme&) { return ContrastCurve{1.0, 1.0, 3.0, 4.5}; }});
        r21_onSecondaryFixed = makeColorDefaults({"on_secondary_fixed", secOf, [](const Scheme&) { return 10.0; }, {}, false, [this](const Scheme&) { return &r21_secondaryFixedDim; }, [this](const Scheme&) { return &r21_secondaryFixed; }, {}, [](const Scheme&) { return ContrastCurve{4.5, 7.0, 11.0, 21.0}; }});
        r21_onSecondaryFixedVariant = makeColorDefaults({"on_secondary_fixed_variant", secOf, [isMono](const Scheme& s) { return isMono(s) ? 25.0 : 30.0; }, {}, false, [this](const Scheme&) { return &r21_secondaryFixedDim; }, [this](const Scheme&) { return &r21_secondaryFixed; }, {}, [](const Scheme&) { return ContrastCurve{3.0, 4.5, 7.0, 11.0}; }});

        r21_tertiaryFixed = makeColorDefaults({"tertiary_fixed", terOf, [isMono](const Scheme& s) { return isMono(s) ? 40.0 : 90.0; }, {}, true, [this](const Scheme& s) { return highestSurface2021(s); }, {}, [this](const Scheme&) { return ToneDeltaPair{&r21_tertiaryFixed, &r21_tertiaryFixedDim, 10.0, TonePolarity::Lighter, true}; }, [](const Scheme&) { return ContrastCurve{1.0, 1.0, 3.0, 4.5}; }});
        r21_tertiaryFixedDim = makeColorDefaults({"tertiary_fixed_dim", terOf, [isMono](const Scheme& s) { return isMono(s) ? 30.0 : 80.0; }, {}, true, [this](const Scheme& s) { return highestSurface2021(s); }, {}, [this](const Scheme&) { return ToneDeltaPair{&r21_tertiaryFixed, &r21_tertiaryFixedDim, 10.0, TonePolarity::Lighter, true}; }, [](const Scheme&) { return ContrastCurve{1.0, 1.0, 3.0, 4.5}; }});
        r21_onTertiaryFixed = makeColorDefaults({"on_tertiary_fixed", terOf, [isMono](const Scheme& s) { return isMono(s) ? 100.0 : 10.0; }, {}, false, [this](const Scheme&) { return &r21_tertiaryFixedDim; }, [this](const Scheme&) { return &r21_tertiaryFixed; }, {}, [](const Scheme&) { return ContrastCurve{4.5, 7.0, 11.0, 21.0}; }});
        r21_onTertiaryFixedVariant = makeColorDefaults({"on_tertiary_fixed_variant", terOf, [isMono](const Scheme& s) { return isMono(s) ? 90.0 : 30.0; }, {}, false, [this](const Scheme&) { return &r21_tertiaryFixedDim; }, [this](const Scheme&) { return &r21_tertiaryFixed; }, {}, [](const Scheme&) { return ContrastCurve{3.0, 4.5, 7.0, 11.0}; }});

        // --- 2025 Spec Extensions ---
        surface = extend2025(r21_surface, {"surface", neuOf, [isPhone, neutralTone](const Scheme& s) {
            if (!isPhone(s)) return 0.0;
            return s.dark ? 4.0 : neutralTone(s, 99.0, 97.0, 98.0);
        }, {}, true});
        surfaceDim = extend2025(r21_surfaceDim, {"surface_dim", neuOf, [neutralTone](const Scheme& s) {
            return s.dark ? 4.0 : neutralTone(s, 90.0, 85.0, 87.0);
        }, [surfaceChroma](const Scheme& s) {
            return s.dark ? 1.0 : surfaceChroma(s, 2.5, 1.7, 1.75, 2.7, 1.36);
        }, true});
        surfaceBright = extend2025(r21_surfaceBright, {"surface_bright", neuOf, [neutralTone](const Scheme& s) {
            return s.dark ? 18.0 : neutralTone(s, 99.0, 97.0, 98.0);
        }, [surfaceChroma](const Scheme& s) {
            return !s.dark ? 1.0 : surfaceChroma(s, 2.5, 1.7, 1.75, 2.7, 1.36);
        }, true});
        surfaceContainerLowest = extend2025(r21_surfaceContainerLowest, {"surface_container_lowest", neuOf, [](const Scheme& s) { return s.dark ? 0.0 : 100.0; }, {}, true});
        surfaceContainerLow = extend2025(r21_surfaceContainerLow, {"surface_container_low", neuOf, [isPhone, neutralTone](const Scheme& s) {
            if (!isPhone(s)) return 15.0;
            return s.dark ? 6.0 : neutralTone(s, 98.0, 95.0, 96.0);
        }, [isPhone, surfaceChroma](const Scheme& s) {
            return isPhone(s) ? surfaceChroma(s, 1.3, 1.25, 1.15, 1.3, 1.08) : 1.0;
        }, true});
        surfaceContainer = extend2025(r21_surfaceContainer, {"surface_container", neuOf, [isPhone, neutralTone](const Scheme& s) {
            if (!isPhone(s)) return 20.0;
            return s.dark ? 9.0 : neutralTone(s, 96.0, 92.0, 94.0);
        }, [isPhone, surfaceChroma](const Scheme& s) {
            return isPhone(s) ? surfaceChroma(s, 1.6, 1.4, 1.3, 1.6, 1.15) : 1.0;
        }, true});
        surfaceContainerHigh = extend2025(r21_surfaceContainerHigh, {"surface_container_high", neuOf, [isPhone, neutralTone](const Scheme& s) {
            if (!isPhone(s)) return 25.0;
            return s.dark ? 12.0 : neutralTone(s, 94.0, 90.0, 92.0);
        }, [isPhone, surfaceChroma](const Scheme& s) {
            return isPhone(s) ? surfaceChroma(s, 1.9, 1.5, 1.45, 1.95, 1.22) : 1.0;
        }, true});
        surfaceContainerHighest = extend2025(r21_surfaceContainerHighest, {"surface_container_highest", neuOf, [neutralTone](const Scheme& s) {
            return s.dark ? 15.0 : neutralTone(s, 92.0, 88.0, 90.0);
        }, [surfaceChroma](const Scheme& s) {
            return surfaceChroma(s, 2.2, 1.7, 1.6, 2.3, 1.29);
        }, true});
        onSurface = extend2025(r21_onSurface, {"on_surface", neuOf, [this](const Scheme& s) {
            if (s.variant == Variant::Vibrant) return tMaxC(s.neutralPalette, 0.0, 100.0, 1.1);
            const DynamicColor* bg = accentBackground2025(s);
            return bg != nullptr ? bg->getTone(s) : 50.0;
        }, onSurfaceChroma, false, [this](const Scheme& s) { return accentBackground2025(s); }, {}, {}, [isPhone](const Scheme& s) {
            return (s.dark && isPhone(s)) ? getCurve(11.0) : getCurve(9.0);
        }});
        onSurfaceVariant = extend2025(r21_onSurfaceVariant, {"on_surface_variant", neuOf, {}, onSurfaceChroma, false, [this](const Scheme& s) { return accentBackground2025(s); }, {}, {}, [isPhone](const Scheme& s) {
            if (!isPhone(s)) return getCurve(7.0);
            return s.dark ? getCurve(6.0) : getCurve(4.5);
        }});
        outline = extend2025(r21_outline, {"outline", neuOf, {}, onSurfaceChroma, false, [this](const Scheme& s) { return accentBackground2025(s); }, {}, {}, [phoneCurve](const Scheme& s) { return phoneCurve(s, 3.0, 4.5); }});
        outlineVariant = extend2025(r21_outlineVariant, {"outline_variant", neuOf, {}, onSurfaceChroma, false, [this](const Scheme& s) { return accentBackground2025(s); }, {}, {}, [phoneCurve](const Scheme& s) { return phoneCurve(s, 1.5, 3.0); }});
        inverseSurface = extend2025(r21_inverseSurface, {"inverse_surface", neuOf, [](const Scheme& s) { return s.dark ? 98.0 : 4.0; }, {}, true});
        inverseOnSurface = extend2025(r21_inverseOnSurface, {"inverse_on_surface", neuOf, {}, {}, false, [this](const Scheme&) { return &inverseSurface; }, {}, {}, [](const Scheme&) { return getCurve(7.0); }});

        // Primaries (2025)
        primary = extend2025(r21_primary, {"primary", priOf, [isPhone](const Scheme& s) {
            const auto& p = s.primaryPalette;
            switch (s.variant) {
            case Variant::Neutral:
                if (!isPhone(s)) return 90.0;
                return s.dark ? 80.0 : 40.0;
            case Variant::TonalSpot:
                if (!isPhone(s)) return tMaxC(p, 0.0, 90.0);
                return s.dark ? 80.0 : tMaxC(p);
            case Variant::Expressive: {
                if (!isPhone(s)) return tMaxC(p);
                double upper = 98.0;
                if (s.dark && p.isCyan()) upper = 88.0;
                else if (!s.dark && p.isYellow()) upper = 25.0;
                return tMaxC(p, 0.0, upper);
            }
            default:
                if (!isPhone(s)) return tMaxC(p);
                return tMaxC(p, 0.0, p.isCyan() ? 88.0 : 98.0);
            }
        }, {}, true, [this](const Scheme& s) { return accentBackground2025(s); }, {}, [this, isPhone](const Scheme& s) -> std::optional<ToneDeltaPair> {
            if (!isPhone(s)) return std::nullopt;
            return ToneDeltaPair{&primaryContainer, &primary, 5.0, TonePolarity::RelativeLighter, true, Constraint::Farther};
        }, [phoneCurve](const Scheme& s) { return phoneCurve(s, 4.5, 7.0); }});
        primaryDim = makeColorDefaults({"primary_dim", priOf, [](const Scheme& s) {
            if (s.variant == Variant::Neutral) return 85.0;
            if (s.variant == Variant::TonalSpot) return tMaxC(s.primaryPalette, 0.0, 90.0);
            return tMaxC(s.primaryPalette);
        }, {}, true, [this](const Scheme&) { return &surfaceContainerHigh; }, {}, [this](const Scheme&) {
            return ToneDeltaPair{&primaryDim, &primary, 5.0, TonePolarity::Darker, true, Constraint::Farther};
        }, [](const Scheme&) { return getCurve(4.5); }});
        onPrimary = extend2025(r21_onPrimary, {"on_primary", priOf, {}, {}, false, [this, isPhone](const Scheme& s) { return isPhone(s) ? &primary : &primaryDim; }, {}, {}, [phoneCurve](const Scheme& s) { return phoneCurve(s, 6.0, 7.0); }});
        primaryContainer = extend2025(r21_primaryContainer, {"primary_container", priOf, [isPhone](const Scheme& s) {
            const auto& p = s.primaryPalette;
            if (!isPhone(s)) return 30.0;
            switch (s.variant) {
            case Variant::Neutral: return s.dark ? 30.0 : 90.0;
            case Variant::TonalSpot: return s.dark ? tMinC(p, 35.0, 93.0) : tMaxC(p, 0.0, 90.0);
            case Variant::Expressive:
                if (s.dark) return tMinC(p, 30.0, 93.0);
                return tMaxC(p, 78.0, p.isCyan() ? 88.0 : 90.0);
            default:
                if (s.dark) return tMinC(p, 66.0, 93.0);
                return tMaxC(p, 66.0, p.isCyan() ? 88.0 : 93.0);
            }
        }, {}, true, [this](const Scheme& s) { return containerBackground2025(s); }, {}, [this, isPhone](const Scheme& s) -> std::optional<ToneDeltaPair> {
            if (isPhone(s)) return std::nullopt;
            return ToneDeltaPair{&primaryContainer, &primaryDim, 10.0, TonePolarity::Darker, true, Constraint::Farther};
        }, containerCurve});
        onPrimaryContainer = extend2025(r21_onPrimaryContainer, {"on_primary_container", priOf, {}, {}, false, [this](const Scheme&) { return &primaryContainer; }, {}, {}, [phoneCurve](const Scheme& s) { return phoneCurve(s, 6.0, 7.0); }});
        primaryFixed = extend2025(r21_primaryFixed, {"primary_fixed", priOf, [this, lightStd](const Scheme& s) { return primaryContainer.getTone(lightStd(s)); }, {}, true, [this](const Scheme& s) { return containerBackground2025(s); }, {}, {}, containerCurve});
        primaryFixedDim = extend2025(r21_primaryFixedDim, {"primary_fixed_dim", priOf, [this](const Scheme& s) { return primaryFixed.getTone(s); }, {}, true, {}, {}, [this](const Scheme&) {
            return ToneDeltaPair{&primaryFixedDim, &primaryFixed, 5.0, TonePolarity::Darker, true, Constraint::Exact};
        }});
        onPrimaryFixed = extend2025(r21_onPrimaryFixed, {"on_primary_fixed", priOf, {}, {}, false, [this](const Scheme&) { return &primaryFixedDim; }, {}, {}, [](const Scheme&) { return getCurve(7.0); }});
        onPrimaryFixedVariant = extend2025(r21_onPrimaryFixedVariant, {"on_primary_fixed_variant", priOf, {}, {}, false, [this](const Scheme&) { return &primaryFixedDim; }, {}, {}, [](const Scheme&) { return getCurve(4.5); }});
        inversePrimary = extend2025(r21_inversePrimary, {"inverse_primary", priOf, [](const Scheme& s) { return tMaxC(s.primaryPalette); }, {}, false, [this](const Scheme&) { return &inverseSurface; }, {}, {}, [phoneCurve](const Scheme& s) { return phoneCurve(s, 6.0, 7.0); }});

        // Secondaries (2025)
        secondary = extend2025(r21_secondary, {"secondary", secOf, [isPhone](const Scheme& s) {
            const auto& p = s.secondaryPalette;
            if (!isPhone(s)) {
                return (s.variant == Variant::Neutral) ? 90.0 : tMaxC(p, 0.0, 90.0);
            }
            if (s.variant == Variant::Neutral) {
                return s.dark ? tMinC(p, 0.0, 98.0) : tMaxC(p);
            }
            if (s.variant == Variant::Vibrant) {
                return s.dark ? tMaxC(p, 0.0, 90.0) : tMaxC(p, 0.0, 98.0);
            }
            return s.dark ? 80.0 : tMaxC(p);
        }, {}, true, [this](const Scheme& s) { return accentBackground2025(s); }, {}, [this, isPhone](const Scheme& s) -> std::optional<ToneDeltaPair> {
            if (!isPhone(s)) return std::nullopt;
            return ToneDeltaPair{&secondaryContainer, &secondary, 5.0, TonePolarity::RelativeLighter, true, Constraint::Farther};
        }, [phoneCurve](const Scheme& s) { return phoneCurve(s, 4.5, 7.0); }});
        secondaryDim = makeColorDefaults({"secondary_dim", secOf, [](const Scheme& s) {
            return (s.variant == Variant::Neutral) ? 85.0 : tMaxC(s.secondaryPalette, 0.0, 90.0);
        }, {}, true, [this](const Scheme&) { return &surfaceContainerHigh; }, {}, [this](const Scheme&) {
            return ToneDeltaPair{&secondaryDim, &secondary, 5.0, TonePolarity::Darker, true, Constraint::Farther};
        }, [](const Scheme&) { return getCurve(4.5); }});
        onSecondary = extend2025(r21_onSecondary, {"on_secondary", secOf, {}, {}, false, [this, isPhone](const Scheme& s) { return isPhone(s) ? &secondary : &secondaryDim; }, {}, {}, [phoneCurve](const Scheme& s) { return phoneCurve(s, 6.0, 7.0); }});
        secondaryContainer = extend2025(r21_secondaryContainer, {"secondary_container", secOf, [isPhone](const Scheme& s) {
            const auto& p = s.secondaryPalette;
            if (!isPhone(s)) return 30.0;
            switch (s.variant) {
            case Variant::Vibrant: return s.dark ? tMinC(p, 30.0, 40.0) : tMaxC(p, 84.0, 90.0);
            case Variant::Expressive: return s.dark ? 15.0 : tMaxC(p, 90.0, 95.0);
            default: return s.dark ? 25.0 : 90.0;
            }
        }, {}, true, [this](const Scheme& s) { return containerBackground2025(s); }, {}, [this, isPhone](const Scheme& s) -> std::optional<ToneDeltaPair> {
            if (isPhone(s)) return std::nullopt;
            return ToneDeltaPair{&secondaryContainer, &secondaryDim, 10.0, TonePolarity::Darker, true, Constraint::Farther};
        }, containerCurve});
        onSecondaryContainer = extend2025(r21_onSecondaryContainer, {"on_secondary_container", secOf, {}, {}, false, [this](const Scheme&) { return &secondaryContainer; }, {}, {}, [phoneCurve](const Scheme& s) { return phoneCurve(s, 6.0, 7.0); }});
        secondaryFixed = extend2025(r21_secondaryFixed, {"secondary_fixed", secOf, [this, lightStd](const Scheme& s) { return secondaryContainer.getTone(lightStd(s)); }, {}, true, [this](const Scheme& s) { return containerBackground2025(s); }, {}, {}, containerCurve});
        secondaryFixedDim = extend2025(r21_secondaryFixedDim, {"secondary_fixed_dim", secOf, [this](const Scheme& s) { return secondaryFixed.getTone(s); }, {}, true, {}, {}, [this](const Scheme&) {
            return ToneDeltaPair{&secondaryFixedDim, &secondaryFixed, 5.0, TonePolarity::Darker, true, Constraint::Exact};
        }});
        onSecondaryFixed = extend2025(r21_onSecondaryFixed, {"on_secondary_fixed", secOf, {}, {}, false, [this](const Scheme&) { return &secondaryFixedDim; }, {}, {}, [](const Scheme&) { return getCurve(7.0); }});
        onSecondaryFixedVariant = extend2025(r21_onSecondaryFixedVariant, {"on_secondary_fixed_variant", secOf, {}, {}, false, [this](const Scheme&) { return &secondaryFixedDim; }, {}, {}, [](const Scheme&) { return getCurve(4.5); }});

        // Tertiaries (2025)
        tertiary = extend2025(r21_tertiary, {"tertiary", terOf, [isPhone](const Scheme& s) {
            const auto& p = s.tertiaryPalette;
            if (!isPhone(s)) {
                return (s.variant == Variant::TonalSpot) ? tMaxC(p, 0.0, 90.0) : tMaxC(p);
            }
            if (s.variant == Variant::Expressive || s.variant == Variant::Vibrant) {
                if (p.isCyan()) return tMaxC(p, 0.0, 88.0);
                return tMaxC(p, 0.0, s.dark ? 98.0 : 100.0);
            }
            return s.dark ? tMaxC(p, 0.0, 98.0) : tMaxC(p);
        }, {}, true, [this](const Scheme& s) { return accentBackground2025(s); }, {}, [this, isPhone](const Scheme& s) -> std::optional<ToneDeltaPair> {
            if (!isPhone(s)) return std::nullopt;
            return ToneDeltaPair{&tertiaryContainer, &tertiary, 5.0, TonePolarity::RelativeLighter, true, Constraint::Farther};
        }, [phoneCurve](const Scheme& s) { return phoneCurve(s, 4.5, 7.0); }});
        tertiaryDim = makeColorDefaults({"tertiary_dim", terOf, [](const Scheme& s) {
            return (s.variant == Variant::TonalSpot) ? tMaxC(s.tertiaryPalette, 0.0, 90.0) : tMaxC(s.tertiaryPalette);
        }, {}, true, [this](const Scheme&) { return &surfaceContainerHigh; }, {}, [this](const Scheme&) {
            return ToneDeltaPair{&tertiaryDim, &tertiary, 5.0, TonePolarity::Darker, true, Constraint::Farther};
        }, [](const Scheme&) { return getCurve(4.5); }});
        onTertiary = extend2025(r21_onTertiary, {"on_tertiary", terOf, {}, {}, false, [this, isPhone](const Scheme& s) { return isPhone(s) ? &tertiary : &tertiaryDim; }, {}, {}, [phoneCurve](const Scheme& s) { return phoneCurve(s, 6.0, 7.0); }});
        tertiaryContainer = extend2025(r21_tertiaryContainer, {"tertiary_container", terOf, [isPhone](const Scheme& s) {
            const auto& p = s.tertiaryPalette;
            if (!isPhone(s)) {
                return (s.variant == Variant::TonalSpot) ? tMaxC(p, 0.0, 90.0) : tMaxC(p);
            }
            switch (s.variant) {
            case Variant::Neutral: return tMaxC(p, 0.0, s.dark ? 93.0 : 96.0);
            case Variant::TonalSpot: return tMaxC(p, 0.0, s.dark ? 93.0 : 100.0);
            case Variant::Expressive:
                if (p.isCyan()) return tMaxC(p, 75.0, 88.0);
                return tMaxC(p, 75.0, s.dark ? 93.0 : 100.0);
            default:
                return s.dark ? tMaxC(p, 0.0, 93.0) : tMaxC(p, 72.0, 100.0);
            }
        }, {}, true, [this](const Scheme& s) { return containerBackground2025(s); }, {}, [this, isPhone](const Scheme& s) -> std::optional<ToneDeltaPair> {
            if (isPhone(s)) return std::nullopt;
            return ToneDeltaPair{&tertiaryContainer, &tertiaryDim, 10.0, TonePolarity::Darker, true, Constraint::Farther};
        }, containerCurve});
        onTertiaryContainer = extend2025(r21_onTertiaryContainer, {"on_tertiary_container", terOf, {}, {}, false, [this](const Scheme&) { return &tertiaryContainer; }, {}, {}, [phoneCurve](const Scheme& s) { return phoneCurve(s, 6.0, 7.0); }});
        tertiaryFixed = extend2025(r21_tertiaryFixed, {"tertiary_fixed", terOf, [this, lightStd](const Scheme& s) { return tertiaryContainer.getTone(lightStd(s)); }, {}, true, [this](const Scheme& s) { return containerBackground2025(s); }, {}, {}, containerCurve});
        tertiaryFixedDim = extend2025(r21_tertiaryFixedDim, {"tertiary_fixed_dim", terOf, [this](const Scheme& s) { return tertiaryFixed.getTone(s); }, {}, true, {}, {}, [this](const Scheme&) {
            return ToneDeltaPair{&tertiaryFixedDim, &tertiaryFixed, 5.0, TonePolarity::Darker, true, Constraint::Exact};
        }});
        onTertiaryFixed = extend2025(r21_onTertiaryFixed, {"on_tertiary_fixed", terOf, {}, {}, false, [this](const Scheme&) { return &tertiaryFixedDim; }, {}, {}, [](const Scheme&) { return getCurve(7.0); }});
        onTertiaryFixedVariant = extend2025(r21_onTertiaryFixedVariant, {"on_tertiary_fixed_variant", terOf, {}, {}, false, [this](const Scheme&) { return &tertiaryFixedDim; }, {}, {}, [](const Scheme&) { return getCurve(4.5); }});

        // Errors (2025)
        error = extend2025(r21_error, {"error", errOf, [isPhone](const Scheme& s) {
            if (!isPhone(s)) return tMinC(s.errorPalette);
            return s.dark ? tMinC(s.errorPalette, 0.0, 98.0) : tMaxC(s.errorPalette);
        }, {}, true, [this](const Scheme& s) { return accentBackground2025(s); }, {}, [this, isPhone](const Scheme& s) -> std::optional<ToneDeltaPair> {
            if (!isPhone(s)) return std::nullopt;
            return ToneDeltaPair{&errorContainer, &error, 5.0, TonePolarity::RelativeLighter, true, Constraint::Farther};
        }, [phoneCurve](const Scheme& s) { return phoneCurve(s, 4.5, 7.0); }});
        errorDim = makeColorDefaults({"error_dim", errOf, [](const Scheme& s) { return tMinC(s.errorPalette); }, {}, true, [this](const Scheme&) { return &surfaceContainerHigh; }, {}, [this](const Scheme&) {
            return ToneDeltaPair{&errorDim, &error, 5.0, TonePolarity::Darker, true, Constraint::Farther};
        }, [](const Scheme&) { return getCurve(4.5); }});
        onError = extend2025(r21_onError, {"on_error", errOf, {}, {}, false, [this, isPhone](const Scheme& s) { return isPhone(s) ? &error : &errorDim; }, {}, {}, [phoneCurve](const Scheme& s) { return phoneCurve(s, 6.0, 7.0); }});
        errorContainer = extend2025(r21_errorContainer, {"error_container", errOf, [isPhone](const Scheme& s) {
            if (!isPhone(s)) return 30.0;
            return s.dark ? tMinC(s.errorPalette, 30.0, 93.0) : tMaxC(s.errorPalette, 0.0, 90.0);
        }, {}, true, [this](const Scheme& s) { return containerBackground2025(s); }, {}, [this, isPhone](const Scheme& s) -> std::optional<ToneDeltaPair> {
            if (isPhone(s)) return std::nullopt;
            return ToneDeltaPair{&errorContainer, &errorDim, 10.0, TonePolarity::Darker, true, Constraint::Farther};
        }, containerCurve});
        onErrorContainer = extend2025(r21_onErrorContainer, {"on_error_container", errOf, {}, {}, false, [this](const Scheme&) { return &errorContainer; }, {}, {}, [phoneCurve](const Scheme& s) { return phoneCurve(s, 4.5, 7.0); }});

        // Remapped roles
        surfaceVariant = surfaceContainerHighest;
        surfaceVariant.name = "surface_variant";
        surfaceVariant = extend2025(r21_surfaceVariant, std::move(surfaceVariant));

        surfaceTint = primary;
        surfaceTint.name = "surface_tint";
        surfaceTint = extend2025(r21_surfaceTint, std::move(surfaceTint));

        background = surface;
        background.name = "background";
        background = extend2025(r21_background, std::move(background));

        onBackground = onSurface;
        onBackground.name = "on_background";
        onBackground.tone = [this, isPhone](const Scheme& s) {
            return !isPhone(s) ? 100.0 : onSurface.getTone(s);
        };
        onBackground = extend2025(r21_onBackground, std::move(onBackground));
    }

    std::vector<const DynamicColor*> colorList(Version ver) const {
        std::vector<const DynamicColor*> out = {
            &r21_primaryKey, &r21_secondaryKey, &r21_tertiaryKey, &r21_neutralKey, &r21_neutralVariantKey, &r21_errorKey,
            &background, &onBackground, &surface, &surfaceDim, &surfaceBright,
            &surfaceContainerLowest, &surfaceContainerLow, &surfaceContainer, &surfaceContainerHigh, &surfaceContainerHighest,
            &onSurface, &surfaceVariant, &onSurfaceVariant, &inverseSurface, &inverseOnSurface,
            &outline, &outlineVariant, &r21_shadow, &r21_scrim, &surfaceTint,
            &primary, &onPrimary, &primaryContainer, &onPrimaryContainer, &inversePrimary,
            &secondary, &onSecondary, &secondaryContainer, &onSecondaryContainer,
            &tertiary, &onTertiary, &tertiaryContainer, &onTertiaryContainer,
            &error, &onError, &errorContainer, &onErrorContainer,
            &primaryFixed, &primaryFixedDim, &onPrimaryFixed, &onPrimaryFixedVariant,
            &secondaryFixed, &secondaryFixedDim, &onSecondaryFixed, &onSecondaryFixedVariant,
            &tertiaryFixed, &tertiaryFixedDim, &onTertiaryFixed, &onTertiaryFixedVariant,
        };
        if (ver == Version::V2025) {
            out.push_back(&primaryDim);
            out.push_back(&secondaryDim);
            out.push_back(&tertiaryDim);
            out.push_back(&errorDim);
        }
        return out;
    }
};

// TemperatureCache for 2021 VariantContent / VariantFidelity tertiary extraction.
HctColor temperatureAnalogousOrComplement(const HctColor& input, bool complement) {
    std::array<HctColor, 361> byHue;
    std::array<double, 361> temps{};
    for (int h = 0; h <= 360; ++h) {
        byHue[h] = argbToHct(hctToArgb(static_cast<double>(h), input.chroma, input.tone));
    }
    auto rawTemp = [](const HctColor& c) {
        const uint32_t argb = hctToArgb(c.hue, c.chroma, c.tone);
        // Convert ARGB -> Lab via Material XYZ constants.
        const double r = (static_cast<double>((argb >> 16) & 0xFFu) / 255.0 <= 0.040449936)
                             ? (static_cast<double>((argb >> 16) & 0xFFu) / 255.0 / 12.92 * 100.0)
                             : (std::pow((static_cast<double>((argb >> 16) & 0xFFu) / 255.0 + 0.055) / 1.055, 2.4) * 100.0);
        const double g = (static_cast<double>((argb >> 8) & 0xFFu) / 255.0 <= 0.040449936)
                             ? (static_cast<double>((argb >> 8) & 0xFFu) / 255.0 / 12.92 * 100.0)
                             : (std::pow((static_cast<double>((argb >> 8) & 0xFFu) / 255.0 + 0.055) / 1.055, 2.4) * 100.0);
        const double b = (static_cast<double>(argb & 0xFFu) / 255.0 <= 0.040449936)
                             ? (static_cast<double>(argb & 0xFFu) / 255.0 / 12.92 * 100.0)
                             : (std::pow((static_cast<double>(argb & 0xFFu) / 255.0 + 0.055) / 1.055, 2.4) * 100.0);
        const double x = 0.41233895 * r + 0.35762064 * g + 0.18051042 * b;
        const double y = 0.2126 * r + 0.7152 * g + 0.0722 * b;
        const double z = 0.01932141 * r + 0.11916382 * g + 0.95034478 * b;
        auto f = [](double t) {
            constexpr double e = 216.0 / 24389.0;
            constexpr double k = 24389.0 / 27.0;
            return (t > e) ? std::cbrt(t) : (k * t + 16.0) / 116.0;
        };
        const double fx = f(x / 95.047);
        const double fy = f(y / 100.0);
        const double fz = f(z / 108.883);
        const double labA = 500.0 * (fx - fy);
        const double labB = 200.0 * (fy - fz);
        const double hue = normalizeDegrees(std::atan2(labB, labA) * 180.0 / 3.14159265358979323846);
        const double ch = std::hypot(labA, labB);
        return -0.5 + 0.02 * std::pow(ch, 1.07) * std::cos(normalizeDegrees(hue - 50.0) * 3.14159265358979323846 / 180.0);
    };

    int coldestIdx = 0, warmestIdx = 0;
    for (int i = 0; i <= 360; ++i) {
        temps[i] = rawTemp(byHue[i]);
        if (temps[i] < temps[coldestIdx]) coldestIdx = i;
        if (temps[i] > temps[warmestIdx]) warmestIdx = i;
    }
    const double inputTemp = rawTemp(input);
    const double coldestTemp = std::min(temps[coldestIdx], inputTemp);
    const double warmestTemp = std::max(temps[warmestIdx], inputTemp);
    const double range = warmestTemp - coldestTemp;
    auto relTemp = [&](double raw) { return (range == 0.0) ? 0.5 : ((raw - coldestTemp) / range); };

    if (complement) {
        const double coldHue = byHue[coldestIdx].hue;
        const double warmHue = byHue[warmestIdx].hue;
        auto isBetween = [](double angle, double a, double b) {
            return (a < b) ? (a <= angle && angle <= b) : (a <= angle || angle <= b);
        };
        const bool startColdToWarm = isBetween(input.hue, coldHue, warmHue);
        const double startHue = startColdToWarm ? warmHue : coldHue;
        const double endHue = startColdToWarm ? coldHue : warmHue;
        const double compRel = 1.0 - relTemp(inputTemp);
        double smallestErr = 1000.0;
        HctColor ans = byHue[static_cast<int>(std::lround(input.hue)) % 361];
        for (int add = 0; add <= 360; ++add) {
            const double h = normalizeDegrees(startHue + add);
            if (!isBetween(h, startHue, endHue)) continue;
            const int hi = static_cast<int>(std::lround(h)) % 361;
            const double err = std::abs(compRel - relTemp(temps[hi]));
            if (err < smallestErr) {
                smallestErr = err;
                ans = byHue[hi];
            }
        }
        return ans;
    }

    const int startHue = static_cast<int>(std::lround(input.hue));
    const HctColor startHct = byHue[normalizeDegreesInt(startHue)];
    std::vector<HctColor> all = {startHct};
    double lastTemp = relTemp(temps[normalizeDegreesInt(startHue)]);
    double totalAbsDelta = 0.0;
    for (int i = 0; i < 360; ++i) {
        const double t = relTemp(temps[normalizeDegreesInt(startHue + i)]);
        totalAbsDelta += std::abs(t - lastTemp);
        lastTemp = t;
    }
    const double tempStep = totalAbsDelta / 6.0;
    double totalDelta = 0.0;
    lastTemp = relTemp(temps[normalizeDegreesInt(startHue)]);
    int addend = 1;
    while (all.size() < 6) {
        const HctColor hct = byHue[normalizeDegreesInt(startHue + addend)];
        const double t = relTemp(temps[normalizeDegreesInt(startHue + addend)]);
        totalDelta += std::abs(t - lastTemp);
        double desired = static_cast<double>(all.size()) * tempStep;
        int idxAdd = 1;
        while (totalDelta >= desired && all.size() < 6) {
            all.push_back(hct);
            desired = static_cast<double>(all.size() + idxAdd) * tempStep;
            ++idxAdd;
        }
        lastTemp = t;
        ++addend;
        if (addend > 360) {
            while (all.size() < 6) all.push_back(hct);
            break;
        }
    }
    // Analogous(3, 6)[2] is the first clockwise step (index 1 in allColors).
    return all[1 % all.size()];
}

TonalPalette primaryPalette2021(Variant v, const HctColor& src) {
    switch (v) {
    case Variant::Content:
    case Variant::Fidelity: return TonalPalette::fromHueAndChroma(src.hue, src.chroma);
    case Variant::FruitSalad: return TonalPalette::fromHueAndChroma(normalizeDegrees(src.hue - 50.0), 48.0);
    case Variant::Monochrome: return TonalPalette::fromHueAndChroma(src.hue, 0.0);
    case Variant::Neutral: return TonalPalette::fromHueAndChroma(src.hue, 12.0);
    case Variant::Rainbow: return TonalPalette::fromHueAndChroma(src.hue, 48.0);
    case Variant::TonalSpot: return TonalPalette::fromHueAndChroma(src.hue, 36.0);
    case Variant::Expressive: return TonalPalette::fromHueAndChroma(normalizeDegrees(src.hue + 240.0), 40.0);
    case Variant::Vibrant: return TonalPalette::fromHueAndChroma(src.hue, 200.0);
    }
    return TonalPalette::fromHueAndChroma(src.hue, 36.0);
}

TonalPalette secondaryPalette2021(Variant v, const HctColor& src) {
    switch (v) {
    case Variant::Content:
    case Variant::Fidelity: return TonalPalette::fromHueAndChroma(src.hue, std::max(src.chroma - 32.0, src.chroma * 0.5));
    case Variant::FruitSalad: return TonalPalette::fromHueAndChroma(normalizeDegrees(src.hue - 50.0), 36.0);
    case Variant::Monochrome: return TonalPalette::fromHueAndChroma(src.hue, 0.0);
    case Variant::Neutral: return TonalPalette::fromHueAndChroma(src.hue, 8.0);
    case Variant::Rainbow:
    case Variant::TonalSpot: return TonalPalette::fromHueAndChroma(src.hue, 16.0);
    case Variant::Expressive:
        return TonalPalette::fromHueAndChroma(
            getRotatedHue(src, {0, 21, 51, 121, 151, 191, 271, 321, 360}, {45, 95, 45, 20, 45, 90, 45, 45, 45}),
            24.0);
    case Variant::Vibrant:
        return TonalPalette::fromHueAndChroma(
            getRotatedHue(src, {0, 41, 61, 101, 131, 181, 251, 301, 360}, {18, 15, 10, 12, 15, 18, 15, 12, 12}),
            24.0);
    }
    return TonalPalette::fromHueAndChroma(src.hue, 16.0);
}

TonalPalette tertiaryPalette2021(Variant v, const HctColor& src) {
    switch (v) {
    case Variant::Content:
        return TonalPalette::fromHct(fixIfDisliked(temperatureAnalogousOrComplement(src, false)));
    case Variant::Fidelity:
        return TonalPalette::fromHct(fixIfDisliked(temperatureAnalogousOrComplement(src, true)));
    case Variant::FruitSalad: return TonalPalette::fromHueAndChroma(src.hue, 36.0);
    case Variant::Monochrome: return TonalPalette::fromHueAndChroma(src.hue, 0.0);
    case Variant::Neutral: return TonalPalette::fromHueAndChroma(src.hue, 16.0);
    case Variant::Rainbow:
    case Variant::TonalSpot: return TonalPalette::fromHueAndChroma(normalizeDegrees(src.hue + 60.0), 24.0);
    case Variant::Expressive:
        return TonalPalette::fromHueAndChroma(
            getRotatedHue(src, {0, 21, 51, 121, 151, 191, 271, 321, 360}, {120, 120, 20, 45, 20, 15, 20, 120, 120}),
            32.0);
    case Variant::Vibrant:
        return TonalPalette::fromHueAndChroma(
            getRotatedHue(src, {0, 41, 61, 101, 131, 181, 251, 301, 360}, {35, 30, 20, 25, 30, 35, 30, 25, 25}),
            32.0);
    }
    return TonalPalette::fromHueAndChroma(normalizeDegrees(src.hue + 60.0), 24.0);
}

TonalPalette neutralPalette2021(Variant v, const HctColor& src) {
    switch (v) {
    case Variant::Content:
    case Variant::Fidelity: return TonalPalette::fromHueAndChroma(src.hue, src.chroma / 8.0);
    case Variant::FruitSalad:
    case Variant::Vibrant: return TonalPalette::fromHueAndChroma(src.hue, 10.0);
    case Variant::Monochrome:
    case Variant::Rainbow: return TonalPalette::fromHueAndChroma(src.hue, 0.0);
    case Variant::Neutral: return TonalPalette::fromHueAndChroma(src.hue, 2.0);
    case Variant::TonalSpot: return TonalPalette::fromHueAndChroma(src.hue, 6.0);
    case Variant::Expressive: return TonalPalette::fromHueAndChroma(normalizeDegrees(src.hue + 15.0), 8.0);
    }
    return TonalPalette::fromHueAndChroma(src.hue, 6.0);
}

TonalPalette neutralVariantPalette2021(Variant v, const HctColor& src) {
    switch (v) {
    case Variant::Content:
    case Variant::Fidelity: return TonalPalette::fromHueAndChroma(src.hue, src.chroma / 8.0 + 4.0);
    case Variant::FruitSalad: return TonalPalette::fromHueAndChroma(src.hue, 16.0);
    case Variant::Monochrome:
    case Variant::Rainbow: return TonalPalette::fromHueAndChroma(src.hue, 0.0);
    case Variant::Neutral: return TonalPalette::fromHueAndChroma(src.hue, 2.0);
    case Variant::TonalSpot: return TonalPalette::fromHueAndChroma(src.hue, 8.0);
    case Variant::Expressive: return TonalPalette::fromHueAndChroma(normalizeDegrees(src.hue + 15.0), 12.0);
    case Variant::Vibrant: return TonalPalette::fromHueAndChroma(src.hue, 12.0);
    }
    return TonalPalette::fromHueAndChroma(src.hue, 8.0);
}

double expressiveNeutralHue2025(const HctColor& src) {
    return getRotatedHue(src, {0, 71, 124, 253, 278, 300, 360}, {10, 0, 10, 0, 10, 0});
}

double expressiveNeutralChroma2025(const HctColor& src, bool dark, Platform platform) {
    const double h = expressiveNeutralHue2025(src);
    if (platform == Platform::Phone) {
        if (dark) return isYellowHue(h) ? 6.0 : 14.0;
        return 18.0;
    }
    return 12.0;
}

double vibrantNeutralHue2025(const HctColor& src) {
    return getRotatedHue(src, {0, 38, 105, 140, 333, 360}, {-14, 10, -14, 10, -14});
}

double vibrantNeutralChroma2025(const HctColor& src, Platform platform) {
    const double h = vibrantNeutralHue2025(src);
    if (platform == Platform::Phone || isBlueHue(h)) return 28.0;
    return 20.0;
}

Scheme buildDynamicScheme(
    const HctColor& src,
    Variant variant,
    double contrast,
    bool dark,
    Platform platform,
    Version version,
    const TonalPalette* optPri = nullptr,
    const TonalPalette* optSec = nullptr,
    const TonalPalette* optTer = nullptr,
    const TonalPalette* optNeu = nullptr,
    const TonalPalette* optNv = nullptr) {
    if (variant != Variant::Expressive && variant != Variant::Vibrant &&
        variant != Variant::TonalSpot && variant != Variant::Neutral) {
        version = Version::V2021;
    }

    Scheme s;
    s.sourceColorHct = src;
    s.variant = variant;
    s.dark = dark;
    s.platform = platform;
    s.version = version;
    s.contrast = contrast;

    if (version == Version::V2025) {
        if (optPri) {
            s.primaryPalette = *optPri;
        } else {
            switch (variant) {
            case Variant::Neutral:
                s.primaryPalette = TonalPalette::fromHueAndChroma(src.hue, (platform == Platform::Phone) ? (isBlueHue(src.hue) ? 12.0 : 8.0) : (isBlueHue(src.hue) ? 16.0 : 12.0));
                break;
            case Variant::TonalSpot:
                s.primaryPalette = TonalPalette::fromHueAndChroma(src.hue, (platform == Platform::Phone && dark) ? 26.0 : 32.0);
                break;
            case Variant::Expressive:
                s.primaryPalette = TonalPalette::fromHueAndChroma(src.hue, (platform == Platform::Phone) ? (dark ? 36.0 : 48.0) : 40.0);
                break;
            case Variant::Vibrant:
                s.primaryPalette = TonalPalette::fromHueAndChroma(src.hue, (platform == Platform::Phone) ? 74.0 : 56.0);
                break;
            default:
                s.primaryPalette = primaryPalette2021(variant, src);
                break;
            }
        }
        if (optSec) {
            s.secondaryPalette = *optSec;
        } else {
            switch (variant) {
            case Variant::Neutral:
                s.secondaryPalette = TonalPalette::fromHueAndChroma(src.hue, (platform == Platform::Phone) ? (isBlueHue(src.hue) ? 6.0 : 4.0) : (isBlueHue(src.hue) ? 10.0 : 6.0));
                break;
            case Variant::TonalSpot:
                s.secondaryPalette = TonalPalette::fromHueAndChroma(src.hue, 16.0);
                break;
            case Variant::Expressive:
                s.secondaryPalette = TonalPalette::fromHueAndChroma(
                    getRotatedHue(src, {0, 105, 140, 204, 253, 278, 300, 333, 360}, {-160, 155, -100, 96, -96, -156, -165, -160}),
                    (platform == Platform::Phone && dark) ? 16.0 : 24.0);
                break;
            case Variant::Vibrant:
                s.secondaryPalette = TonalPalette::fromHueAndChroma(
                    getRotatedHue(src, {0, 38, 105, 140, 333, 360}, {-14, 10, -14, 10, -14}),
                    (platform == Platform::Phone) ? 56.0 : 36.0);
                break;
            default:
                s.secondaryPalette = secondaryPalette2021(variant, src);
                break;
            }
        }
        if (optTer) {
            s.tertiaryPalette = *optTer;
        } else {
            switch (variant) {
            case Variant::Neutral:
                s.tertiaryPalette = TonalPalette::fromHueAndChroma(
                    getRotatedHue(src, {0, 38, 105, 161, 204, 278, 333, 360}, {-32, 26, 10, -39, 24, -15, -32}),
                    (platform == Platform::Phone) ? 20.0 : 36.0);
                break;
            case Variant::TonalSpot:
                s.tertiaryPalette = TonalPalette::fromHueAndChroma(
                    getRotatedHue(src, {0, 20, 71, 161, 333, 360}, {-40, 48, -32, 40, -32}),
                    (platform == Platform::Phone) ? 28.0 : 32.0);
                break;
            case Variant::Expressive:
                s.tertiaryPalette = TonalPalette::fromHueAndChroma(
                    getRotatedHue(src, {0, 105, 140, 204, 253, 278, 300, 333, 360}, {-165, 160, -105, 101, -101, -160, -170, -165}),
                    48.0);
                break;
            case Variant::Vibrant:
                s.tertiaryPalette = TonalPalette::fromHueAndChroma(
                    getRotatedHue(src, {0, 38, 71, 105, 140, 161, 253, 333, 360}, {-72, 35, 24, -24, 62, 50, 62, -72}),
                    56.0);
                break;
            default:
                s.tertiaryPalette = tertiaryPalette2021(variant, src);
                break;
            }
        }
        if (optNeu) {
            s.neutralPalette = *optNeu;
        } else {
            switch (variant) {
            case Variant::Neutral:
                s.neutralPalette = TonalPalette::fromHueAndChroma(src.hue, (platform == Platform::Phone) ? 1.4 : 6.0);
                break;
            case Variant::TonalSpot:
                s.neutralPalette = TonalPalette::fromHueAndChroma(src.hue, (platform == Platform::Phone) ? 5.0 : 10.0);
                break;
            case Variant::Expressive:
                s.neutralPalette = TonalPalette::fromHueAndChroma(expressiveNeutralHue2025(src), expressiveNeutralChroma2025(src, dark, platform));
                break;
            case Variant::Vibrant:
                s.neutralPalette = TonalPalette::fromHueAndChroma(vibrantNeutralHue2025(src), vibrantNeutralChroma2025(src, platform));
                break;
            default:
                s.neutralPalette = neutralPalette2021(variant, src);
                break;
            }
        }
        if (optNv) {
            s.neutralVariantPalette = *optNv;
        } else {
            switch (variant) {
            case Variant::Neutral: {
                const double base = (platform == Platform::Phone) ? 1.4 : 6.0;
                s.neutralVariantPalette = TonalPalette::fromHueAndChroma(src.hue, base * 2.2);
                break;
            }
            case Variant::TonalSpot: {
                const double base = (platform == Platform::Phone) ? 5.0 : 10.0;
                s.neutralVariantPalette = TonalPalette::fromHueAndChroma(src.hue, base * 1.7);
                break;
            }
            case Variant::Expressive: {
                const double h = expressiveNeutralHue2025(src);
                const double c = expressiveNeutralChroma2025(src, dark, platform);
                const double mult = (h >= 105.0 && h < 125.0) ? 1.6 : 2.3;
                s.neutralVariantPalette = TonalPalette::fromHueAndChroma(h, c * mult);
                break;
            }
            case Variant::Vibrant: {
                const double h = vibrantNeutralHue2025(src);
                const double c = vibrantNeutralChroma2025(src, platform);
                s.neutralVariantPalette = TonalPalette::fromHueAndChroma(h, c * 1.29);
                break;
            }
            default:
                s.neutralVariantPalette = neutralVariantPalette2021(variant, src);
                break;
            }
        }
        const double errHue = getPiecewiseHue(src, {0, 3, 13, 23, 33, 43, 153, 273, 360}, {12, 22, 32, 12, 22, 32, 22, 12});
        switch (variant) {
        case Variant::Neutral:
            s.errorPalette = TonalPalette::fromHueAndChroma(errHue, (platform == Platform::Phone) ? 50.0 : 40.0);
            break;
        case Variant::TonalSpot:
            s.errorPalette = TonalPalette::fromHueAndChroma(errHue, (platform == Platform::Phone) ? 60.0 : 48.0);
            break;
        case Variant::Expressive:
            s.errorPalette = TonalPalette::fromHueAndChroma(errHue, (platform == Platform::Phone) ? 64.0 : 48.0);
            break;
        case Variant::Vibrant:
            s.errorPalette = TonalPalette::fromHueAndChroma(errHue, (platform == Platform::Phone) ? 80.0 : 60.0);
            break;
        default:
            s.errorPalette = TonalPalette::fromHueAndChroma(25.0, 84.0);
            break;
        }
    } else {
        s.primaryPalette = optPri ? *optPri : primaryPalette2021(variant, src);
        s.secondaryPalette = optSec ? *optSec : secondaryPalette2021(variant, src);
        s.tertiaryPalette = optTer ? *optTer : tertiaryPalette2021(variant, src);
        s.neutralPalette = optNeu ? *optNeu : neutralPalette2021(variant, src);
        s.neutralVariantPalette = optNv ? *optNv : neutralVariantPalette2021(variant, src);
        s.errorPalette = TonalPalette::fromHueAndChroma(25.0, 84.0);
    }
    return s;
}

Scheme buildDmsScheme(const HctColor& seed, Variant variant, double contrast, bool dark) {
    const Scheme neutral = buildDynamicScheme(seed, Variant::TonalSpot, contrast, dark, Platform::Phone, Version::V2025);

    struct Recipe {
        Variant rules;
        double primary;
        double secondary;
        double tertiary;
    };
    std::optional<Recipe> recipe;
    switch (variant) {
    case Variant::TonalSpot:
        recipe = Recipe{Variant::Vibrant, 40.0, 28.0, 36.0};
        break;
    case Variant::Expressive:
        recipe = Recipe{Variant::TonalSpot, 48.0, 40.0, 48.0};
        break;
    case Variant::Neutral:
        recipe = Recipe{Variant::Neutral, 20.0, 12.0, 28.0};
        break;
    default:
        break;
    }

    if (!recipe.has_value()) {
        return buildDynamicScheme(
            seed, variant, contrast, dark, Platform::Phone, Version::V2025,
            nullptr, nullptr, nullptr, &neutral.neutralPalette, &neutral.neutralVariantPalette);
    }

    const Scheme own = buildDynamicScheme(seed, variant, contrast, dark, Platform::Phone, Version::V2025);
    double secHue = own.secondaryPalette.hue;
    double terHue = own.tertiaryPalette.hue;
    if (variant == Variant::Expressive) {
        // 2025 Expressive dropped the rotated secondary and tertiary; they are its identity.
        const Scheme old = buildDynamicScheme(seed, variant, contrast, dark, Platform::Phone, Version::V2021);
        secHue = old.secondaryPalette.hue;
        terHue = old.tertiaryPalette.hue;
    }

    const auto pri = TonalPalette::fromHueAndChroma(own.primaryPalette.hue, recipe->primary);
    const auto sec = TonalPalette::fromHueAndChroma(secHue, recipe->secondary);
    const auto ter = TonalPalette::fromHueAndChroma(terHue, recipe->tertiary);
    return buildDynamicScheme(
        seed, recipe->rules, contrast, dark, Platform::Phone, Version::V2025,
        &pri, &sec, &ter, &neutral.neutralPalette, &neutral.neutralVariantPalette);
}

std::optional<Variant> parseSchemeVariant(std::string_view schemeType) {
    if (schemeType == "scheme-tonal-spot") return Variant::TonalSpot;
    if (schemeType == "scheme-vibrant") return Variant::Vibrant;
    if (schemeType == "scheme-expressive") return Variant::Expressive;
    if (schemeType == "scheme-neutral") return Variant::Neutral;
    if (schemeType == "scheme-content") return Variant::Content;
    if (schemeType == "scheme-fidelity") return Variant::Fidelity;
    if (schemeType == "scheme-fruit-salad") return Variant::FruitSalad;
    if (schemeType == "scheme-monochrome") return Variant::Monochrome;
    if (schemeType == "scheme-rainbow") return Variant::Rainbow;
    return std::nullopt;
}

}  // namespace

bool specSupportsScheme(std::string_view spec, std::string_view schemeType) {
    if (spec != "2025" && spec != "dms") {
        return false;
    }
    return schemeType == "scheme-tonal-spot" || schemeType == "scheme-vibrant" ||
           schemeType == "scheme-expressive" || schemeType == "scheme-neutral";
}

std::optional<std::string> generateSpecColorsJson(
    std::string_view seedHex,
    std::string_view schemeType,
    double contrast,
    bool lightMode,
    std::string_view spec,
    std::string* errOut,
    std::string_view surfaceTint) {
    double tint = 1.0;
    if (surfaceTint == "off") tint = 0.0;
    else if (surfaceTint == "low") tint = 0.5;
    else if (surfaceTint == "high") tint = 2.0;
    else if (!surfaceTint.empty() && surfaceTint != "default") {
        if (errOut) *errOut = "invalid surface tint";
        return std::nullopt;
    }
    if (spec != "dms") tint = 1.0;
    const auto variant = parseSchemeVariant(schemeType);
    if (!variant.has_value()) {
        if (errOut) *errOut = "scheme is not supported by the in-process generator";
        return std::nullopt;
    }
    const auto normSeed = normalizeHexColor(seedHex, errOut);
    if (!normSeed.has_value()) {
        return std::nullopt;
    }
    const auto argb = parseHexArgb(*normSeed);
    if (!argb.has_value()) {
        if (errOut) *errOut = "invalid seed color";
        return std::nullopt;
    }

    if (spec != "2021") {
        // The 2025 spec has no reduced-contrast schemes.
        contrast = std::max(contrast, 0.0);
    }

    const HctColor seedHct = argbToHct(*argb);
    const MaterialSpecRegistry& reg = MaterialSpecRegistry::instance();

    auto generateSide = [&](bool dark) {
        Scheme s;
        if (spec == "dms") {
            s = buildDmsScheme(seedHct, *variant, contrast, dark);
        } else if (spec == "2025") {
            s = buildDynamicScheme(seedHct, *variant, contrast, dark, Platform::Phone, Version::V2025);
        } else {
            s = buildDynamicScheme(seedHct, *variant, contrast, dark, Platform::Phone, Version::V2021);
        }

        std::unordered_map<std::string, std::string> out;
        for (const DynamicColor* dc : reg.colorList(s.version)) {
            if (dc == nullptr) continue;
            uint32_t argb = dc->getArgb(s);
            if (tint != 1.0) {
                const TonalPalette palette = dc->palette(s);
                const auto matches = [&](const TonalPalette& neutral) {
                    return palette.hue == neutral.hue && palette.chroma == neutral.chroma;
                };
                if (matches(s.neutralPalette) || matches(s.neutralVariantPalette)) {
                    const auto color = argbToHct(argb);
                    argb = hctToArgb(color.hue, color.chroma * tint, color.tone);
                }
            }
            out.emplace(dc->name, argbToHex(argb));
        }
        out["source_color"] = *normSeed;
        return out;
    };

    const auto darkMap = generateSide(true);
    const auto lightMap = generateSide(false);

    ipc::JsonMutDoc doc;
    yyjson_mut_val* root = doc.setRootObj();
    for (const auto& [name, darkHex] : darkMap) {
        const auto it = lightMap.find(name);
        if (it == lightMap.end()) continue;
        yyjson_mut_val* roleObj = doc.newObj();
        auto addShade = [&](const char* k, const std::string& hex) {
            yyjson_mut_val* shadeObj = doc.newObj();
            doc.addStr(shadeObj, "color", hex);
            yyjson_mut_obj_add(roleObj, yyjson_mut_str(doc.raw(), k), shadeObj);
        };
        addShade("dark", darkHex);
        addShade("light", it->second);
        addShade("default", lightMode ? it->second : darkHex);
        yyjson_mut_obj_add(root, yyjson_mut_strncpy(doc.raw(), name.data(), name.size()), roleObj);
    }

    size_t len = 0;
    char* raw = yyjson_mut_write(doc.raw(), YYJSON_WRITE_NOFLAG, &len);
    if (raw == nullptr) {
        if (errOut) *errOut = "failed to serialize spec colors";
        return std::nullopt;
    }
    std::string out(raw, len);
    std::free(raw);
    return out;
}

}  // namespace dms::matugen
