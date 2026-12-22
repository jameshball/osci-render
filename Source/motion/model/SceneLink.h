#pragma once

#include "Animation.h"
#include <array>
#include <bit>
#include <string_view>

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
    juce::String file;
    SceneFrame frame;
    double start = 0;
    // When the file read was last saved (milliseconds), to tell a newer one.
    juce::int64 modified = 0;
    bool operator==(const SceneLink&) const = default;
    explicit operator bool() const { return file.isNotEmpty(); }
};
// What an object or camera is called in the file it came from, and how it
// moved there, to tell whether it has been moved by hand since.
struct SceneObjectLink {
    juce::String name, motion;
    bool operator==(const SceneObjectLink&) const = default;
};

inline constexpr std::array<std::string_view, 9> objectMotion {"position.x", "position.y", "position.z", "rotation.x", "rotation.y", "rotation.z", "scale.x", "scale.y", "scale.z"};
inline constexpr std::array<std::string_view, 7> cameraMotion {"position.x", "position.y", "position.z", "rotation.x", "rotation.y", "rotation.z", "fov"};
// The values and keys of the properties named, as a short text the same only
// for the same motion.
template <std::size_t size>
juce::String motionOf(const PropertyMap& properties, const std::array<std::string_view, size>& names) {
    std::uint64_t hash = 0xcbf29ce484222325ull;
    const auto add = [&hash](double value) {
        const auto bits = std::bit_cast<std::uint64_t>(value == 0 ? 0.0 : value);
        for (int shift = 0; shift < 64; shift += 8) { hash = (hash ^ ((bits >> shift) & 255)) * 0x100000001b3ull; }
    };
    for (const auto name : names) {
        const auto found = properties.find(std::string(name));
        if (found == properties.end()) { continue; }
        add(found->second.base);
        add(static_cast<double>(found->second.keyframes().size()));
        for (const auto& key : found->second.keyframes()) {
            add(key.time);
            add(key.value);
            add(static_cast<double>(key.interpolation));
        }
    }
    return juce::String::toHexString(static_cast<juce::int64>(hash));
}
}
