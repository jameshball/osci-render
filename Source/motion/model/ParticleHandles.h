#pragma once

#include "GeneratorHandles.h"
#include "Generators.h"
#include "Particles.h"

namespace motion::particles {
// Handles on a clip of particles, and the lines they are on: how far and how
// wide they are thrown, the way a typical one goes with its weight at the end
// of it, and the area others fall through or drift about in. In the clip's
// own space, which they are thrown up in; `down` is the scene's down there.
struct Handles {
    std::vector<generator::Handle> points;
    std::vector<std::vector<Vec3>> lines;
    std::vector<Vec3> path;
};

namespace handle_detail {
enum Dial : std::size_t { many, width, height, depth, reaches, wide, weight, lasts, tail };
inline Vec3 thrown(double angle, double length) { return {length * std::sin(angle), length * std::cos(angle), 0}; }
inline double half(double wide) { return wide / 2 * std::numbers::pi / 180; }
// Off to one side, so it can be told from the middle one.
inline double typical(double wide) { return std::clamp(half(wide), .2, .62); }
// Where a typical one is after `share` of its life.
inline Vec3 along(std::span<const double> values, double weightNow, Vec3 down, double share) {
    const auto life = std::max(.02, values[lasts]);
    return Flight::fly({}, thrown(typical(values[wide]), speedFor(values[reaches], weightNow, life)), down, pullOf(weightNow), std::max(1.0e-3, airOf(weightNow)), life * share);
}
// How far one falls in its first second, in its area.
inline double fallen(std::span<const double> values, double weightNow) {
    const auto air = airOf(weightNow);
    return std::clamp(pullOf(weightNow) * (1 - detail::gone(air, 1)) / air, .05, std::max(.05, values[height] * .8));
}
}

inline Handles handlesFor(const ParticleChoice& choice, std::span<const double> values, Vec3 down) {
    using namespace handle_detail;
    Handles made;
    // What comes out of others is where they are, not where its clip is.
    if (choice.from != 0 || choice.look == Look::ripple) { return made; }
    const auto point = [&](Vec3 at, std::size_t parameter) { made.points.push_back({generator::Handle::Kind::point, at, std::nullopt, {parameter}, std::nullopt, std::string(generator_specs::particles[parameter].label)}); };
    if (choice.way == Way::fall || choice.way == Way::drift) {
        const auto x = values[width] / 2, y = values[height] / 2;
        made.lines.push_back({{-x, y, 0}, {x, y, 0}, {x, -y, 0}, {-x, -y, 0}, {-x, y, 0}});
        point({x, 0, 0}, width);
        point({0, -y, 0}, height);
        if (choice.way == Way::fall && values[weight] > 0) {
            const Vec3 top {-x / 2, y, 0};
            made.path = {top, top + Vec3 {0, -1, 0} * fallen(values, values[weight])};
            point(made.path.back(), weight);
        }
        return made;
    }
    const auto reach = values[reaches], angle = half(values[wide]);
    std::vector<Vec3> fan;
    const auto round = angle >= std::numbers::pi - 1.0e-6;
    if (!round) { fan.push_back({}); }
    for (int step = 0; step <= 72; ++step) { fan.push_back(thrown(-angle + 2 * angle * step / 72, reach)); }
    if (!round) { fan.push_back({}); }
    made.lines.push_back(std::move(fan));
    for (int step = 0; step <= 40; ++step) { made.path.push_back(along(values, values[weight], down, step / 40.0)); }
    point(made.path.back(), weight);
    point(thrown(angle, reach), wide);
    point(thrown(0, reach), reaches);
    return made;
}

// The numbers once one of them is dragged to `to`.
inline std::vector<double> dragTo(const ParticleChoice& choice, std::size_t parameter, std::span<const double> raw, Vec3 to, Vec3 down) {
    using namespace handle_detail;
    std::vector<double> values(raw.begin(), raw.end());
    switch (parameter) {
        case width: values[width] = 2 * std::abs(to.x); break;
        case height: values[height] = 2 * std::abs(to.y); break;
        case reaches: values[reaches] = values[wide] >= 300 ? std::hypot(to.x, to.y) : std::max(0.0, to.y); break;
        case wide: values[wide] = std::round(std::abs(std::atan2(to.x, to.y)) * 360 / std::numbers::pi); break;
        case weight: {
            // Whichever puts its end nearest: there is no way back from a path.
            auto least = std::numeric_limits<double>::infinity();
            for (int tried = choice.way == Way::fall ? 1 : -100; tried <= 100; ++tried) {
                const auto away = choice.way == Way::fall ? std::abs(raw[height] / 2 - fallen(raw, tried) - to.y) : (along(raw, tried, down, 1) - to).length();
                if (away < least) {
                    least = away;
                    values[weight] = tried;
                }
            }
            break;
        }
        default: break;
    }
    for (std::size_t index = 0; index < values.size(); ++index) { values[index] = generator_specs::particles[index].clamp(values[index]); }
    return values;
}
}
