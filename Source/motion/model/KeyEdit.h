#pragma once

#include "PropertyTarget.h"
#include <algorithm>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace motion {

// A key on one of several curves edited together, at its content-local time.
struct CurveKey {
    std::string property;
    double time = 0.0;
    bool operator==(const CurveKey&) const = default;
};

struct KeyEditResult {
    PropertyMap curves;
    std::vector<CurveKey> selection; // The input selection's keys at their new times, in input order.
};

namespace keyedit {

// A typed or dragged value: keyed at `time` on an animated curve, otherwise
// the curve's constant value.
inline void setValue(Curve& curve, double time, double value) {
    if (curve.animated()) {
        curve.setKeyValue(time, value);
    } else {
        curve.base = value;
    }
}

// Keys the curve's own value at `time`, or removes the key there; a curve
// left without keys keeps the value it had at `time`. False when nothing
// changed.
inline bool setKeyed(Curve& curve, double time, bool keyed) {
    const auto value = curve.evaluateBase(time);
    if (keyed) {
        if (curve.hasKeyAt(time)) { return false; }
        curve.setKeyValue(time, value);
        return true;
    }
    if (!curve.removeKey(time)) { return false; }
    if (!curve.animated()) { curve.base = value; }
    return true;
}

// Curves edited as one property (Position's X, Y and Z), after a change at
// `time`: when any is animated, each gets a key there at the value it has,
// as After Effects keys a property's dimensions together. True when a key
// was added.
inline bool keyTogether(const std::vector<Curve*>& curves, double time) {
    const auto animated = std::any_of(curves.begin(), curves.end(), [](const Curve* curve) { return curve != nullptr && curve->animated(); });
    auto added = false;
    for (auto* curve : curves) {
        if (animated && curve != nullptr && setKeyed(*curve, time, true)) { added = true; }
    }
    return added;
}

// The slope the segment leaving key `from` has at key `at` (`from` or the
// next one): a straight segment's own slope, a Bezier's handle, a hop's
// throw and landing, otherwise
// the curve's automatic tangent. A Bezier with these slopes keeps the
// segment's shape.
inline double segmentSlope(const Curve& curve, std::size_t from, std::size_t at) {
    const auto& keys = curve.keyframes();
    const auto& start = keys[from];
    const auto& end = keys[from + 1];
    const auto span = end.time - start.time, straight = (end.value - start.value) / span;
    if (start.interpolation == Interpolation::linear) { return straight; }
    if (start.interpolation == Interpolation::hop) { return straight + (at == from ? 1 : -1) * start.hopSlope(span); }
    if (start.interpolation == Interpolation::cubic) { return at == from ? start.outgoingSlope : end.incomingSlope; }
    return curve.automaticSlope(at);
}

// Whether a property hops: only what goes up and down does.
inline bool hops(std::string_view property) { return property == "position.y"; }
// The interpolation a choice gives a key of a property: along with a hop,
// sideways goes straight. Nothing where the choice isn't for that property.
inline std::optional<Interpolation> interpolationFor(std::string_view property, Interpolation choice) {
    if (choice != Interpolation::hop || hops(property)) { return choice; }
    return property == "position.x" || property == "position.z" ? std::optional(Interpolation::linear) : std::nullopt;
}

// Sets the interpolation leaving the key at `time`; false when there is no
// such key or it already has it. Switching to Bezier keeps the segment's
// shape (see segmentSlope). `whole`: a property that counts things, which
// would step back and forth, so it springs without a wobble.
inline bool setInterpolation(Curve& curve, double time, Interpolation next, bool whole = false) {
    const auto* found = curve.findKey(time);
    if (found == nullptr || found->interpolation == next) { return false; }
    auto updated = *found;
    const auto& keys = curve.keyframes();
    const auto index = static_cast<std::size_t>(found - keys.data());
    if (next == Interpolation::cubic && updated.interpolation != Interpolation::cubic && index + 1 < keys.size()) {
        auto following = keys[index + 1];
        updated.outgoingSlope = segmentSlope(curve, index, index);
        updated.outgoingInfluence = Keyframe::defaultInfluence;
        following.incomingSlope = segmentSlope(curve, index, index + 1);
        following.incomingInfluence = Keyframe::defaultInfluence;
        curve.setKey(following);
    }
    updated.interpolation = next;
    if (next == Interpolation::spring && whole) { updated.wobble = 0; }
    // As gravity has it, a hop of a few seconds goes far out of the picture: it
    // starts no higher than half of that, unless it has had its height set.
    if (next == Interpolation::hop && updated.height == Keyframe().height && index + 1 < keys.size()) {
        constexpr double highest = 1;
        const auto rise = updated.hopRise(keys[index + 1].time - updated.time, .5);
        if (rise > highest) { updated.height *= highest / rise; }
    }
    curve.setKey(updated);
    return true;
}

// Retimes the selected keys of every curve with mapTime and offsets their values
// by valueDelta (then constrain(property, value) when given). The selection moves
// as a unit, so key counts never change: the edit is rejected when a new time is
// not finite, leaves [minimum, maximum], or lands on an unselected key or on
// another moved key of the same curve.
inline std::optional<KeyEditResult> transformKeys(const PropertyMap& curves, const std::vector<CurveKey>& selection, const std::function<double(double)>& mapTime, double valueDelta, double minimum, double maximum, const std::function<double(const std::string&, double)>& constrain = {}) {
    KeyEditResult result { curves, {} };
    const auto tolerance = 1.0e-9 * std::max({ 1.0, std::abs(minimum), std::abs(maximum) });
    std::vector<std::pair<std::string, Keyframe>> moved;
    for (const auto& ref : selection) {
        const auto found = curves.find(ref.property);
        const auto* original = found != curves.end() ? found->second.findKey(ref.time) : nullptr;
        if (original == nullptr) {
            return std::nullopt;
        }
        auto key = *original;
        key.time = mapTime(original->time);
        key.value = original->value + valueDelta;
        if (constrain) {
            key.value = constrain(ref.property, key.value);
        }
        if (!std::isfinite(key.time) || !std::isfinite(key.value) || key.time < minimum - tolerance || key.time > maximum + tolerance) {
            return std::nullopt;
        }
        result.curves[ref.property].removeKey(original->time);
        moved.emplace_back(ref.property, key);
        result.selection.push_back({ ref.property, key.time });
    }
    for (const auto& [property, key] : moved) {
        auto& curve = result.curves[property];
        if (curve.findKey(key.time) != nullptr) {
            return std::nullopt;
        }
        curve.setKey(key);
    }
    return result;
}

inline std::optional<KeyEditResult> moveKeys(const PropertyMap& curves, const std::vector<CurveKey>& selection, double timeDelta, double valueDelta, double minimum, double maximum, const std::function<double(const std::string&, double)>& constrain = {}) {
    return transformKeys(curves, selection, [timeDelta](double time) { return time + timeDelta; }, valueDelta, minimum, maximum, constrain);
}

// Scales key times about pivot so keys at `from` land exactly on `to`. The pivot
// edge stays put and order is kept; `to` crossing or reaching the pivot is rejected.
inline std::optional<KeyEditResult> scaleKeyTimes(const PropertyMap& curves, const std::vector<CurveKey>& selection, double pivot, double from, double to, double minimum, double maximum) {
    const auto factor = (to - pivot) / (from - pivot);
    if (!std::isfinite(factor) || factor <= 0.0) {
        return std::nullopt;
    }
    return transformKeys(curves, selection, [pivot, from, to, factor](double time) {
        if (sameTime(time, from)) {
            return to;
        }
        return sameTime(time, pivot) ? time : pivot + (time - pivot) * factor;
    }, 0.0, minimum, maximum);
}

} // namespace keyedit
} // namespace motion
