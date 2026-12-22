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
    const auto beside = [](double angle, double last) { return angle + 360 * std::round((last - angle) / 360); };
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
    const Vec3 a {beside(one.x, before.x), beside(one.y, before.y), beside(one.z, before.z)}, b {beside(other.x, before.x), beside(other.y, before.y), beside(other.z, before.z)};
    const auto away = [&](Vec3 angles) { return std::abs(angles.x - before.x) + std::abs(angles.y - before.y) + std::abs(angles.z - before.z); };
    return away(a) <= away(b) + 1.0e-9 ? a : b;
}

// How values given frame by frame go between two of them, as an eased curve
// (each axis its own cubic, leaving one key and arriving at the other as
// steeply as follows them best).
struct Eased {
    int low = 0, high = 0;
    // A frame's change at each end, along each axis.
    Vec3 leaves, arrives;

    static Eased of(const std::vector<Vec3>& values, int low, int high) {
        Eased fit {low, high, {}, {}};
        const auto span = high - low;
        const auto at = [&values](int frame) { return values[static_cast<std::size_t>(frame)]; };
        const auto from = at(low), to = at(high);
        const auto straight = (to - from) / std::max(1, span);
        fit.leaves = fit.arrives = straight;
        if (span < 3) { return fit; }
        // Least squares for the two slopes.
        double aa = 0, ab = 0, bb = 0;
        Vec3 ay, by;
        for (int frame = low + 1; frame < high; ++frame) {
            const auto t = static_cast<double>(frame - low) / span, u = 1 - t;
            const auto a = t * u * u * span, b = -t * t * u * span;
            const auto rest = at(frame) - (from * (u * u * (1 + 2 * t)) + to * (t * t * (3 - 2 * t)));
            aa += a * a;
            ab += a * b;
            bb += b * b;
            ay = ay + rest * a;
            by = by + rest * b;
        }
        const auto determinant = aa * bb - ab * ab;
        if (!(std::abs(determinant) > 1.0e-12 * aa * bb)) { return fit; }
        fit.leaves = (ay * bb - by * ab) / determinant;
        fit.arrives = (by * aa - ay * ab) / determinant;
        return fit;
    }
    Vec3 between(const std::vector<Vec3>& values, int frame) const {
        if (high <= low) { return values[static_cast<std::size_t>(low)]; }
        const auto span = high - low;
        const auto t = static_cast<double>(frame - low) / span, u = 1 - t;
        return values[static_cast<std::size_t>(low)] * (u * u * (1 + 2 * t)) + values[static_cast<std::size_t>(high)] * (t * t * (3 - 2 * t))
            + leaves * (t * u * u * span) - arrives * (t * t * u * span);
    }
};

// The keys values given frame by frame need so that everything between them
// is no further off than allowed: `stray(value, frame)` is how far off a
// frame is, with 1 the most allowed. Just the first when nothing moves.
struct Keys {
    std::vector<int> frames {0};
    // How each stretch between two of them goes.
    std::vector<Eased> between;
};
template <typename Stray>
Keys keysOf(const std::vector<Vec3>& values, int first, int last, Stray&& stray) {
    Keys keys;
    keys.frames = {first};
    bool still = true;
    for (int frame = first; frame <= last && still; ++frame) { still = stray(values[static_cast<std::size_t>(first)], frame) <= 1; }
    if (still || last <= first) { return keys; }
    std::vector<Eased> pending {Eased::of(values, first, last)};
    while (!pending.empty()) {
        const auto fit = pending.back();
        pending.pop_back();
        double worst = 1;
        int split = -1;
        for (int frame = fit.low + 1; frame < fit.high; ++frame) {
            const auto off = stray(fit.between(values, frame), frame);
            if (off > worst) {
                worst = off;
                split = frame;
            }
        }
        if (split < 0) {
            keys.between.push_back(fit);
            continue;
        }
        pending.push_back(Eased::of(values, split, fit.high));
        pending.push_back(Eased::of(values, fit.low, split));
    }
    // Two stretches one curve would do for are one: splitting where a long
    // stretch was worst can leave more than are needed.
    for (std::size_t index = 0; index + 1 < keys.between.size();) {
        const auto joined = Eased::of(values, keys.between[index].low, keys.between[index + 1].high);
        bool fits = true;
        for (int frame = joined.low + 1; frame < joined.high && fits; ++frame) { fits = stray(joined.between(values, frame), frame) <= 1; }
        if (!fits) {
            ++index;
            continue;
        }
        keys.between[index] = joined;
        keys.between.erase(keys.between.begin() + static_cast<std::ptrdiff_t>(index) + 1);
        index = index > 0 ? index - 1 : 0;
    }
    for (const auto& fit : keys.between) { keys.frames.push_back(fit.high); }
    return keys;
}
}
