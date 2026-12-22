#pragma once

#include "Scene3D.h"
#include "../model/SpatialMotion.h"
#include "../model/Vec3.h"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>
#include <vector>

// Motion given frame by frame, as the few keys that say it: what someone
// animating it by hand would have set, so it can be changed by hand.
namespace motion::scene3d {
// Where something is, apart: how it is turned, and how large along its own
// axes.
struct Pose {
    Vec3 position;
    Quaternion rotation;
    Vec3 scale {1, 1, 1};
};

inline Quaternion quaternionOf(const std::array<Vec3, 3>& axes) {
    // Columns: where x, y and z go.
    const auto &x = axes[0], &y = axes[1], &z = axes[2];
    const auto trace = x.x + y.y + z.z;
    Quaternion q;
    if (trace > 0) {
        const auto s = std::sqrt(trace + 1) * 2;
        q = {s / 4, (y.z - z.y) / s, (z.x - x.z) / s, (x.y - y.x) / s};
    } else if (x.x > y.y && x.x > z.z) {
        const auto s = std::sqrt(1 + x.x - y.y - z.z) * 2;
        q = {(y.z - z.y) / s, s / 4, (y.x + x.y) / s, (z.x + x.z) / s};
    } else if (y.y > z.z) {
        const auto s = std::sqrt(1 + y.y - x.x - z.z) * 2;
        q = {(z.x - x.z) / s, (y.x + x.y) / s, s / 4, (z.y + y.z) / s};
    } else {
        const auto s = std::sqrt(1 + z.z - x.x - y.y) * 2;
        q = {(x.y - y.x) / s, (z.x + x.z) / s, (z.y + y.z) / s, s / 4};
    }
    return q.normalised();
}

inline Vec3 column(const Place& place, std::size_t index) { return {place.m[index], place.m[index + 4], place.m[index + 8]}; }
inline Vec3 moved(const Place& place, Vec3 point) { return column(place, 0) * point.x + column(place, 1) * point.y + column(place, 2) * point.z + column(place, 3); }

// A place as a pose; none when it is skewed or flat, which no turn and scale
// says. A mirrored one is mirrored along its x.
inline std::optional<Pose> poseOf(const Place& place) {
    std::array<Vec3, 3> axes {column(place, 0), column(place, 1), column(place, 2)};
    Pose pose {column(place, 3), {}, {axes[0].length(), axes[1].length(), axes[2].length()}};
    const auto largest = std::max({pose.scale.x, pose.scale.y, pose.scale.z});
    if (!(std::min({pose.scale.x, pose.scale.y, pose.scale.z}) > largest * 1.0e-6)) { return std::nullopt; }
    axes[0] = axes[0] / pose.scale.x;
    axes[1] = axes[1] / pose.scale.y;
    axes[2] = axes[2] / pose.scale.z;
    constexpr double square = 2.0e-4;
    if (std::abs(axes[0].dot(axes[1])) > square || std::abs(axes[1].dot(axes[2])) > square || std::abs(axes[2].dot(axes[0])) > square) { return std::nullopt; }
    if (axes[0].cross(axes[1]).dot(axes[2]) < 0) {
        axes[0] = axes[0] * -1;
        pose.scale.x = -pose.scale.x;
    }
    // Exactly square, however rounded it came.
    axes[2] = axes[0].cross(axes[1]).normalized(1.0e-300).value_or(axes[2]);
    axes[1] = axes[2].cross(axes[0]);
    pose.rotation = quaternionOf(axes);
    return pose;
}

// X, Y and Z turns in degrees (X first, as clips and cameras turn), each as
// near as a whole number of turns brings it to `before`.
inline Vec3 eulerOf(const Quaternion& q, Vec3 before = {}) {
    const auto x = q.rotate(1, 0, 0), y = q.rotate(0, 1, 0), z = q.rotate(0, 0, 1);
    constexpr auto degrees = 180 / std::numbers::pi;
    const auto near = [](double angle, double last) { return angle + 360 * std::round((last - angle) / 360); };
    const auto flat = std::hypot(x.x, x.y);
    Vec3 one;
    if (flat > 1.0e-6) {
        one = {std::atan2(y.z, z.z) * degrees, std::atan2(-x.z, flat) * degrees, std::atan2(x.y, x.x) * degrees};
    } else {
        // Straight up or down, a turn about x and one about z are the same.
        one = {std::atan2(-z.y, y.y) * degrees, std::atan2(-x.z, flat) * degrees, 0};
    }
    // The same turn said the other way about.
    const Vec3 other {one.x + 180, 180 - one.y, one.z + 180};
    const Vec3 a {near(one.x, before.x), near(one.y, before.y), near(one.z, before.z)}, b {near(other.x, before.x), near(other.y, before.y), near(other.z, before.z)};
    const auto away = [&](Vec3 angles) { return std::abs(angles.x - before.x) + std::abs(angles.y - before.y) + std::abs(angles.z - before.z); };
    return away(a) <= away(b) + 1.0e-9 ? a : b;
}

// Which frames need a key so that everything between two keys, blended, is no
// further off than allowed: `stray(low, high, frame)` is how far off `frame`
// is, with 1 the most allowed. Just the first when nothing moves.
template <typename Stray>
std::vector<int> keyFrames(int frames, Stray&& stray) {
    std::vector<int> keys {0};
    if (frames < 2) { return keys; }
    const auto still = [&] {
        for (int frame = 1; frame < frames; ++frame) {
            if (stray(0, 0, frame) > 1) { return false; }
        }
        return true;
    }();
    if (still) { return keys; }
    std::vector<std::pair<int, int>> pending {{0, frames - 1}};
    std::vector<char> kept(static_cast<std::size_t>(frames), 0);
    kept.front() = kept.back() = 1;
    while (!pending.empty()) {
        const auto [low, high] = pending.back();
        pending.pop_back();
        double worst = 1;
        int split = -1;
        for (int frame = low + 1; frame < high; ++frame) {
            const auto off = stray(low, high, frame);
            if (off > worst) {
                worst = off;
                split = frame;
            }
        }
        if (split < 0) { continue; }
        kept[static_cast<std::size_t>(split)] = 1;
        pending.emplace_back(low, split);
        pending.emplace_back(split, high);
    }
    keys.clear();
    for (int frame = 0; frame < frames; ++frame) {
        if (kept[static_cast<std::size_t>(frame)] != 0) { keys.push_back(frame); }
    }
    return keys;
}
}
