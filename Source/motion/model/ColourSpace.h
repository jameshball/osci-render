#pragma once

#include <algorithm>
#include <array>
#include <cmath>

namespace motion {
// An object's colour as Properties shows it: hue in degrees (any number of
// turns), saturation and brightness in percent.
struct Hsb {
    double hue = 0, saturation = 0, brightness = 100;
    bool operator==(const Hsb&) const = default;
};

// The red, green and blue gains, each 0..1, of `colour`.
inline std::array<double, 3> hsbToRgb(const Hsb& colour) {
    const auto saturation = std::clamp(colour.saturation / 100.0, 0.0, 1.0);
    const auto brightness = std::clamp(colour.brightness / 100.0, 0.0, 1.0);
    auto turn = std::fmod(colour.hue / 360.0, 1.0);
    if (!std::isfinite(turn)) { turn = 0; }
    if (turn < 0) { turn += 1; }
    const auto sector = turn * 6.0;
    const auto index = std::min(5, static_cast<int>(sector));
    const auto fraction = sector - index;
    const auto p = brightness * (1 - saturation);
    const auto q = brightness * (1 - saturation * fraction);
    const auto t = brightness * (1 - saturation * (1 - fraction));
    switch (index) {
        case 0: return {brightness, t, p};
        case 1: return {q, brightness, p};
        case 2: return {p, brightness, t};
        case 3: return {p, q, brightness};
        case 4: return {t, p, brightness};
        default: return {brightness, p, q};
    }
}

// `rgb` (each 0..1) as hue, saturation and brightness. A grey has no hue of
// its own: it keeps `greyHue`.
inline Hsb rgbToHsb(std::array<double, 3> rgb, double greyHue = 0) {
    for (auto& channel : rgb) { channel = std::clamp(channel, 0.0, 1.0); }
    const auto high = std::max({rgb[0], rgb[1], rgb[2]});
    const auto low = std::min({rgb[0], rgb[1], rgb[2]});
    const auto range = high - low;
    Hsb colour {greyHue, high > 0 ? 100.0 * range / high : 0.0, 100.0 * high};
    if (range > 0) {
        double sector = 0;
        if (high == rgb[0]) {
            sector = std::fmod((rgb[1] - rgb[2]) / range + 6.0, 6.0);
        } else if (high == rgb[1]) {
            sector = (rgb[2] - rgb[0]) / range + 2.0;
        } else {
            sector = (rgb[0] - rgb[1]) / range + 4.0;
        }
        colour.hue = sector * 60.0;
    }
    return colour;
}

// `hue` turned by whole turns to the nearest it can be to `target`, so a
// colour moving across red goes the short way. (Not `near`: Windows headers
// define it as a macro.)
inline double nearestHue(double hue, double target) {
    if (!std::isfinite(hue) || !std::isfinite(target)) { return hue; }
    return hue + 360.0 * std::round((target - hue) / 360.0);
}
}
