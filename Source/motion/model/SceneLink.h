#pragma once

#include "Animation.h"
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace motion {
// How a 3D scene was placed when it was brought in: its middle, and how much
// smaller it was made. A changed file is placed the same way, so what stayed
// put in it stays put here.
struct SceneFrame {
    double x = 0, y = 0, z = 0, unit = 1;
    bool operator==(const SceneFrame&) const = default;
    bool valid() const { return std::isfinite(x) && std::isfinite(y) && std::isfinite(z) && std::isfinite(unit) && unit > 0; }
};
// What a group of a 3D scene's objects came from, to bring it in again when
// the file changes. None (no file) for any other group.
struct SceneLink {
    std::string file;
    SceneFrame frame;
    double start = 0;
    // When the file read was last saved (milliseconds), to tell a newer one.
    std::int64_t modified = 0;
    // The objects and cameras it has brought so far, so ones deleted since
    // don't come back; and its cuts as they were made (see cutsOf), to tell
    // whether they have been changed.
    std::vector<std::string> brought;
    std::string cuts;
    bool operator==(const SceneLink&) const = default;
    explicit operator bool() const { return !file.empty(); }
};
// What an object or camera is called in the file it came from, how it moved
// there, and when it showed (seconds from the scene's start), to tell whether
// it has been moved or trimmed by hand since.
struct SceneObjectLink {
    std::string name, motion;
    double start = 0, duration = 0;
    bool operator==(const SceneObjectLink&) const = default;
};

inline constexpr std::array<std::string_view, 9> objectMotion {"position.x", "position.y", "position.z", "rotation.x", "rotation.y", "rotation.z", "scale.x", "scale.y", "scale.z"};
inline constexpr std::array<std::string_view, 7> cameraMotion {"position.x", "position.y", "position.z", "rotation.x", "rotation.y", "rotation.z", "fov"};
// Numbers and names as a short text, the same only for the same ones: numbers
// to a ten-millionth, as saved and opened again they may be a hair off.
class ShortHash {
public:
    void add(double value) {
        const auto rounded = std::round(value * 1.0e7);
        const auto bits = std::bit_cast<std::uint64_t>(rounded == 0 ? 0.0 : rounded);
        for (int shift = 0; shift < 64; shift += 8) { byte((bits >> shift) & 255); }
    }
    void add(std::string_view text) {
        for (const auto letter : text) { byte(static_cast<unsigned char>(letter)); }
        byte(256);
    }
    std::string text() const {
        std::string hex;
        for (int shift = 60; shift >= 0; shift -= 4) { hex.push_back("0123456789abcdef"[(hash >> shift) & 15]); }
        return hex;
    }

private:
    void byte(std::uint64_t value) { hash = (hash ^ value) * 0x100000001b3ull; }
    std::uint64_t hash = 0xcbf29ce484222325ull;
};
// The values, keys (and how they ease) and links of the properties named.
template <std::size_t size>
std::string motionOf(const PropertyMap& properties, const std::array<std::string_view, size>& names) {
    ShortHash hash;
    for (const auto name : names) {
        const auto found = properties.find(std::string(name));
        if (found == properties.end()) { continue; }
        hash.add(found->second.base);
        hash.add(static_cast<double>(found->second.keyframes().size()));
        for (const auto& key : found->second.keyframes()) {
            for (const auto value : {key.time, key.value, static_cast<double>(key.interpolation), key.incomingSlope, key.outgoingSlope, key.incomingInfluence, key.outgoingInfluence}) { hash.add(value); }
            // Only where they matter, so scenes brought in before still match.
            if (key.interpolation == Interpolation::spring || key.interpolation == Interpolation::hop) {
                for (const auto value : {key.wobble, key.settle, key.height}) { hash.add(value); }
            }
        }
        if (const auto& link = found->second.link) {
            hash.add(static_cast<double>(link->source));
            hash.add(std::string_view(link->property));
            for (const auto value : {link->scale, link->offset, link->delay}) { hash.add(value); }
        }
    }
    return hash.text();
}
}
