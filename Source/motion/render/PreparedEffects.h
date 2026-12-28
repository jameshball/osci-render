#pragma once

#include "../model/ClipTiming.h"
#include "../model/Effects.h"
#include "Jelly.h"
#include "TimeCache.h"
#include "../../../modules/osci_render_core/effects/osci_PointEffectKernels.h"
#include <array>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <numbers>

namespace motion {
namespace copies {
// Moves `input` up to a plane through the origin with outward `normal`.
inline osci::Point clipToPlane(osci::Point input, osci::Point normal) {
    const auto distance = input.innerProduct(normal);
    return input + (std::max<double>(0.0, distance) - distance) * normal;
}

// Where segment `copy` of `segments` sits, the same for every point at a
// time: its wedge's sides (outward), whether the wedge is under a half turn,
// and the turn to its place (and all turned by `turn` turns).
struct Segment {
    osci::Point upper, lower;
    bool narrow = true;
    float cosine = 1, sine = 0;
};
inline Segment segment(int copy, double segments, double turn) {
    const auto twoPi = 2 * std::numbers::pi;
    const auto size = twoPi / segments;
    Segment made;
    made.upper = osci::Point(std::sin(0.5 * size), -std::cos(0.5 * size), 0);
    made.lower = osci::Point(made.upper.x, -made.upper.y, 0);
    made.narrow = size < std::numbers::pi;
    const auto angle = static_cast<float>((copy / segments + turn) * twoPi);
    made.cosine = std::cos(angle);
    made.sine = std::sin(angle);
    return made;
}

// Segment `copy` (osci-render's Kaleidoscope, one segment a copy rather than
// one a pass; see segment): the shape stood on the +X radius, spread out
// along it, every other one mirrored, kept within its wedge, then turned to
// its place.
inline osci::Point kaleidoscope(osci::Point input, int copy, const Segment& placed, double mirror, double spread, double clip) {
    auto output = (1 - spread) * osci::Point(input.y, -input.x, input.z);
    output.x += spread;
    if (copy % 2 == 1) { output.y *= 1 - 2 * mirror; }
    const auto& upper = placed.upper;
    const auto& lower = placed.lower;
    osci::Point clipped;
    // What falls outside the wedge on its far side is folded to the middle,
    // where every segment meets: drawn dark there, or the beam would rest
    // on one bright spot.
    auto light = 1.0;
    if (placed.narrow) {
        clipped = clipToPlane(clipToPlane(output, upper), lower);
        if (clipped.x < 0) {
            clipped.x = 0;
            clipped.y = 0;
            light = 1 - clip;
        }
    } else {
        clipped = clipToPlane(output, output.y > 0 ? upper : lower);
    }
    output = (1 - clip) * output + clip * clipped;
    const auto x = output.x, y = output.y;
    output.x = placed.cosine * x - placed.sine * y;
    output.y = placed.sine * x + placed.cosine * y;
    return output.withColour(static_cast<float>(input.r * light), static_cast<float>(input.g * light), static_cast<float>(input.b * light));
}

// Where copy `copy` of `count` (osci-render's Duplicator) is pushed
// towards: its place on a circle, the same for every point at a time.
inline osci::Point duplicatePlace(int copy, double count, double turn) {
    const auto theta = (copy / count + turn) * 2 * std::numbers::pi;
    return osci::Point(std::cos(theta), std::sin(theta), 0.0);
}
// A copy (see duplicatePlace): smaller by `spread` and pushed out that far
// towards its place.
inline osci::Point duplicate(osci::Point input, const osci::Point& place, double spread) {
    return ((1 - spread) * input + spread * place).withColour(input.r, input.g, input.b);
}
}

namespace glitch {
// A number from 0 to 1 that a band keeps until the tear changes: the same
// each time a moment is drawn, forwards or back.
inline double chance(std::int64_t band, std::int64_t tear, std::uint64_t salt) {
    auto value = static_cast<std::uint64_t>(band) * 0x9e3779b97f4a7c15ULL ^ static_cast<std::uint64_t>(tear) * 0xc2b2ae3d27d4eb4fULL ^ salt * 0x165667b19e3779f9ULL;
    value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ULL;
    value = (value ^ (value >> 27)) * 0x94d049bb133111ebULL;
    return static_cast<double>((value ^ (value >> 31)) >> 11) * 0x1.0p-53;
}

// Which piece of the picture a height (0 to 1 across it, and on beyond) is in,
// in `parts` even parts, each cut into one of `cuts`: hairlines lie next to
// thick ones, and differently at each tear.
struct Piece { std::int64_t part, within; };
inline Piece pieceAt(double height, double parts, const std::array<int, 6>& cuts, std::int64_t tear, std::uint64_t salt) {
    // Shifted too, so the parts' own edges are never in the same places.
    const auto place = height * parts + chance(0, tear, salt);
    const auto part = static_cast<std::int64_t>(std::floor(place));
    const auto cut = cuts[static_cast<std::size_t>(chance(part, tear, salt + 1) * static_cast<double>(cuts.size()))];
    return {part, static_cast<std::int64_t>((place - static_cast<double>(part)) * cut)};
}

// `input` in its band of the picture (about `bands` of them), slid sideways if
// this `tear` takes the band, and in one of the three colours the picture is
// striped with, set apart by `split`. Every third line or so takes each
// colour, so the beam draws nothing more than it did.
inline osci::Point tear(osci::Point input, double strength, double slide, double torn, double split, double bands, std::int64_t tear) {
    const auto height = (static_cast<double>(input.y) + 1) * .5;
    const auto piece = pieceAt(height, bands / 3.5, {1, 1, 2, 3, 5, 9}, tear, 3);
    const auto band = piece.part * 16 + piece.within;
    // The colours are finer than any band, so lines side by side differ, and
    // stay as they are from one tear to the next.
    constexpr double stripes = 41;
    const auto stripe = static_cast<int>(((static_cast<std::int64_t>(std::floor(height * stripes)) % 3) + 3) % 3);
    const auto taken = chance(band, tear, 1) < torn;
    // Most slip a little and a few go far.
    const auto side = chance(band, tear, 2) * 2 - 1;
    const auto reach = side * (.25 + .75 * side * side);
    auto output = input;
    output.x += static_cast<float>(strength * ((taken ? reach * slide : 0.0) + (stripe - 1) * split * (taken ? .16 : .05)));
    // A point with no colour of its own takes its clip's later: left alone.
    const auto light = std::max({input.r, input.g, input.b});
    if (!(light > 0)) { return output; }
    constexpr std::array<std::array<float, 3>, 3> parts {{{1, .06f, .22f}, {.08f, 1, .4f}, {.2f, .32f, 1}}};
    const auto& part = parts[static_cast<std::size_t>(stripe)];
    // The colours part before the pieces do.
    const auto mix = static_cast<float>(split * std::min(1.0, 2.2 * strength));
    return output.withColour(input.r + mix * (light * part[0] - input.r), input.g + mix * (light * part[1] - input.g), input.b + mix * (light * part[2] - input.b));
}
}

struct PreparedEffect {
    using Kind = EffectKind;
    Kind kind = Kind::skew;
    bool enabled = false;
    // A glitch left for the beam to tear with (see PreparedComposition::torn).
    bool leftOut = false;
    std::optional<EffectRange> range;
    static constexpr std::size_t maximumParameters = 6;
    // Which copy of what it is on this is, for an effect that makes copies.
    int copy = 0;
    // For Jelly, how what it's on moves (null where nothing does), whether it
    // comes after that has been placed, and what takes the effect's own time
    // to the main one's (see PreparedJelly.h).
    std::shared_ptr<const jelly::Body> body;
    bool outside = false;
    std::optional<ClipTiming> clock;
    std::array<Curve, maximumParameters> curves;
    std::array<double, maximumParameters> minimum {}, maximum {};
    std::size_t count = 0;

    explicit PreparedEffect(const EffectInstance& effect) {
        const auto* definition = effectDefinition(effect.type);
        if (!effect.valid() || definition == nullptr) {
            return;
        }
        kind = definition->kind;
        enabled = effect.enabled;
        range = effect.range;
        count = std::min(definition->parameters.size(), maximumParameters);
        for (std::size_t index = 0; index < count; ++index) {
            const auto& parameter = definition->parameters[index];
            curves[index] = effect.properties.at(parameter.id);
            minimum[index] = parameter.min;
            maximum[index] = parameter.max;
        }
    }

    // The parameters at a time, or nothing when the effect does not act then
    // (bypassed, outside its range, at zero strength or not finite); and for
    // an effect that makes copies, where this one goes then.
    struct Parameters {
        bool active = false;
        std::array<double, maximumParameters> values {};
        copies::Segment segment;
        osci::Point place;
        // Which tear a glitch is on.
        std::int64_t tear = 0;
    };
    Parameters parametersAt(double time) const {
        Parameters result;
        if (!enabled || !std::isfinite(time) || (range.has_value() && (time < range->start || time >= range->end()))) {
            return result;
        }
        for (std::size_t index = 0; index < count; ++index) {
            const auto value = curves[index].evaluate(time);
            if (!std::isfinite(value)) {
                return result;
            }
            result.values[index] = std::clamp(value, minimum[index], maximum[index]);
        }
        result.active = result.values[0] > 0;
        if (kind == Kind::kaleidoscope) { result.segment = copies::segment(copy, std::round(result.values[1]), result.values[5]); }
        if (kind == Kind::duplicator) { result.place = copies::duplicatePlace(copy, std::round(result.values[1]), result.values[3]); }
        // A little past each change, so a frame on one never shows the last.
        if (kind == Kind::glitch) { result.tear = static_cast<std::int64_t>(std::floor(time * result.values[5] + 1.0e-6)); }
        return result;
    }

    osci::Point apply(osci::Point input, double time) const {
        const auto& parameters = cached.at(time, [&] { return parametersAt(time); });
        if (!parameters.active) {
            return input;
        }
        const auto& values = parameters.values;
        const auto strength = values[0];
        auto output = input;
        using namespace osci::point_effects;
        switch (kind) {
            case Kind::skew: output = skew(input, values[1], values[2], values[3]); break;
            case Kind::swirl: output = swirl(input, values[1]); break;
            case Kind::bulge: output = bulge(input, values[1]); break;
            case Kind::ripple: output = ripple(input, values[1], values[2], values[3]); break;
            case Kind::colour: output = colour(input, values[1], values[2], values[3]); break;
            // Strength mixes every effect below, so the kernel runs at full strength.
            case Kind::vortex: output = vortex(input, 1, values[1], values[2]); break;
            case Kind::bitCrush: output = bitCrush(input, values[1]); break;
            case Kind::twist: output = twist(input, values[1]); break;
            case Kind::polygon: output = polygon(input, values[1], values[2], values[3], values[4]); break;
            case Kind::spiralCrush: output = spiralCrush(input, values[1], values[2], values[3], values[4]); break;
            case Kind::kaleidoscope: output = copies::kaleidoscope(input, copy, parameters.segment, values[2], values[3], values[4]); break;
            case Kind::duplicator: output = copies::duplicate(input, parameters.place, values[2]); break;
            case Kind::glitch: return glitch::tear(input, strength, values[1], values[2], values[3], std::round(values[4]), parameters.tear);
            case Kind::jelly: return shapes.at(time, [&] { return jellyAt(time); }).apply(input);
            // Its copies differ in time, not place (see lagAt).
            case Kind::delay: break;
        }
        output = ((1 - strength) * input + strength * output).withColour(
            input.r + strength * (output.r - input.r), input.g + strength * (output.g - input.g), input.b + strength * (output.b - input.b));
        if (!output.isFinite()) {
            return { 0, 0, 0, 0, 0, 0 };
        }
        return output;
    }

    // Whether it does anything at a time.
    bool acts(double time) const {
        return cached.at(time, [&] { return parametersAt(time); }).active;
    }
    // What Jelly makes of what it's on at a time.
    jelly::Shape jellyAt(double time) const {
        const auto parameters = parametersAt(time);
        if (kind != Kind::jelly || body == nullptr || !parameters.active) { return {}; }
        const auto& values = parameters.values;
        return body->shapeAt(clock.has_value() ? clock->projectTime(time) : time, values[0], values[1] / 100, values[2], outside);
    }

    bool makesCopies() const { return motion::makesCopies(kind); }
    // How many copies it makes at a time: one while it doesn't act.
    int copiesAt(double time) const {
        if (!makesCopies()) { return 1; }
        const auto& parameters = cached.at(time, [&] { return parametersAt(time); });
        return parameters.active ? std::clamp(static_cast<int>(std::round(parameters.values[1])), 1, maximumCopies) : 1;
    }
    // For Delay, how far back in time its copy is drawn at a time (Strength
    // draws the copies closer together), and how bright it is then: each copy
    // fainter than the one before by Fade.
    double lagAt(double time) const {
        if (kind != Kind::delay || copy == 0) { return 0; }
        const auto& parameters = cached.at(time, [&] { return parametersAt(time); });
        return parameters.active ? copy * parameters.values[2] * parameters.values[0] : 0.0;
    }
    double fadeAt(double time) const {
        if (kind != Kind::delay || copy == 0) { return 1; }
        const auto& parameters = cached.at(time, [&] { return parametersAt(time); });
        return parameters.active ? std::pow(1 - parameters.values[3], copy) : 1.0;
    }
    // Whether its copy draws at a time: those past the count it makes then don't.
    bool shows(double time) const { return !makesCopies() || copy < copiesAt(time); }
    // The most copies it can make: its count, or (keyed, modulated or linked)
    // the most the parameter allows.
    int mostCopies() const {
        if (!makesCopies() || count < 2) { return 1; }
        const auto& counted = curves[1];
        // Keyed alone, the most its keys take it to; linked or modulated, the most it may.
        auto top = maximum[1];
        if (!counted.linked() && (counted.drivers == nullptr || counted.drivers->routes.empty())) {
            top = std::ceil(std::min(top, counted.most()) - 1.0e-9);
        }
        return std::clamp(static_cast<int>(top), 1, maximumCopies);
    }

private:
    TimeCache<Parameters> cached;
    TimeCache<jelly::Shape> shapes;
};

inline std::vector<PreparedEffect> prepareEffects(const std::vector<EffectInstance>& effects) {
    std::vector<PreparedEffect> prepared;
    prepared.reserve(effects.size());
    for (const auto& effect : effects) {
        prepared.emplace_back(effect);
    }
    return prepared;
}

inline osci::Point applyEffects(const std::vector<PreparedEffect>& effects, osci::Point point, double time) {
    for (const auto& effect : effects) {
        point = effect.apply(point, time);
    }
    return point;
}
}
