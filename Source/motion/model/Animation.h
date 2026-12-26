#pragma once

#include "ClipTiming.h"
#include "Id.h"
#include "Modulators.h"
#include "Tempo.h"
#include <array>
#include <map>
#include <memory>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <limits>
#include <numbers>
#include <optional>
#include <string>
#include <vector>

namespace motion {

// Decimal persistence and project-to-source subtraction can differ by a few
// ULPs, so times this close are one instant: the authored time is kept, not
// snapped to a frame. `scale` widens the tolerance for a difference left by
// adding or subtracting a value that large.
inline double timeTolerance(double a, double b, double scale = 0) {
    return 32 * std::numeric_limits<double>::epsilon() * std::max({1.0, std::abs(a), std::abs(b), std::abs(scale)});
}
inline bool sameTime(double a, double b) { return std::abs(a - b) <= timeTolerance(a, b); }

// The left key's interpolation shapes each segment. smooth: automatic clamped
// tangents at both ends (continuous velocity, never overshooting an extreme).
// cubic: the left key's outgoing and right key's incoming authored Bezier
// handles, each a slope plus a time influence (fraction of the segment); an
// influence of 1/3 on both is a plain Hermite segment.
// spring: the value before the key waits until its time, then goes to the
// key's at once, a bit past it, and settles. hop: up and over to the next key,
// as a thing thrown under gravity goes.
enum class Interpolation { hold, linear, smooth, cubic, spring, hop };
inline constexpr std::size_t interpolationCount = 6;
// As they are shown.
inline constexpr std::array<const char*, interpolationCount> interpolationLabels {"Hold", "Linear", "Auto", "Bezier", "Spring", "Hop"};
// Whether the value stays where it is until the next key.
inline bool waits(Interpolation interpolation) { return interpolation == Interpolation::hold || interpolation == Interpolation::spring; }

struct Keyframe {
    static constexpr double defaultInfluence = 1.0 / 3.0;
    double time = 0.0;
    double value = 0.0;
    Interpolation interpolation = Interpolation::smooth;
    double incomingSlope = 0.0;
    double outgoingSlope = 0.0;
    double incomingInfluence = defaultInfluence;
    double outgoingInfluence = defaultInfluence;
    // A spring: how far past the key it goes the first time, of the way it
    // came (0 to .9), and the seconds until it's still.
    static constexpr double mostWobble = .9, shortestSettle = .05, longestSettle = 5;
    double wobble = .25, settle = .5;
    // A hop: how high, 1 being what gravity makes of the time it has.
    static constexpr double mostHeight = 4;
    double height = 1;

    bool operator==(const Keyframe&) const = default;
    // A spring's distance still to go `since` its key, of the way it came: 1
    // at first, past 0 to -wobble, and within 1% once settled.
    double springLeft(double since) const {
        if (since > 3 * settle) { return 0; }
        const auto fade = 4.6 / settle;
        const auto turn = wobble > 0 ? fade * std::numbers::pi / std::log(1 / wobble) : 0.0;
        return std::exp(-fade * since) * std::cos(turn * since);
    }
    // When a spring is furthest past its key, after it.
    double springPeak() const { return settle * std::log(1 / std::max(wobble, leastPeak)) / 4.6; }
    // A wobble under this has no peak to speak of.
    static constexpr double leastPeak = .05;
    // How far a hop over `span` seconds goes above the straight line, at `t`
    // of the way (9 units a second squared, about a scene's gravity).
    double hopRise(double span, double t) const { return hopSlope(span) * span * t * (1 - t); }
    // How fast it goes up from the key, beside the straight line; it comes down as fast.
    double hopSlope(double span) const { return height * 4.5 * span; }
    static bool validInfluence(double value) { return std::isfinite(value) && value > 0.0 && value <= 1.0; }
    bool valid() const {
        return std::isfinite(time) && std::isfinite(value) && std::isfinite(incomingSlope) && std::isfinite(outgoingSlope)
            && validInfluence(incomingInfluence) && validInfluence(outgoingInfluence)
            && std::isfinite(wobble) && wobble >= 0 && wobble <= mostWobble && std::isfinite(settle) && settle >= shortestSettle && settle <= longestSettle
            && std::isfinite(height) && std::abs(height) <= mostHeight
            && static_cast<int>(interpolation) >= 0 && static_cast<std::size_t>(interpolation) < interpolationCount;
    }
};

// Calls `take(key, left)` for the spring key at `index` and each one straight
// before it, latest first, with the distance it still has to go at `time`: a
// key that comes before the last has settled carries what's left of it.
template <typename Take>
void eachSpring(const std::vector<Keyframe>& keys, std::size_t index, double time, Take&& take) {
    for (int count = 0; index > 0 && count < 64 && keys[index].interpolation == Interpolation::spring; ++count, --index) {
        const auto since = time - keys[index].time;
        if (since > 3 * Keyframe::longestSettle) { return; }
        take(index, keys[index].springLeft(since));
    }
}

// Drives a property from another property in the same composition:
// value = source(time - delay) * scale + offset, replacing this property's
// keys. Routed modulators still apply afterwards.
struct PropertyLink {
    Id source = 0;
    std::string property;
    double scale = 1, offset = 0, delay = 0;
    bool operator==(const PropertyLink&) const = default;
    bool valid() const {
        return source != 0 && !property.empty() && std::isfinite(scale) && std::isfinite(offset) && std::isfinite(delay)
            && std::abs(scale) <= 1000000 && std::abs(offset) <= 1000000 && std::abs(delay) <= 3600;
    }
};

class Curve;
// Runtime-only inputs attached to prepared curve copies: routed modulators
// and a resolved link. Never saved or compared. Clocks map the curve's own
// time to its composition's time and to project time.
struct CurveDrivers {
    struct Route {
        std::shared_ptr<const PreparedModulator> modulator;
        double amount = 1;
        ModulationMode mode = ModulationMode::add;
    };
    // clock: composition <-> curve local; projectClock: project <-> composition.
    ClipTiming clock, projectClock;
    std::vector<Route> routes;
    // What the property can be, for driving to keep to: past the end of what
    // goes round (`turn`) it comes in at the other, and steps on at the end of
    // what doesn't turn back.
    double least = -std::numeric_limits<double>::infinity(), most = std::numeric_limits<double>::infinity(), turn = 0;
    bool stepped = false;
    double kept(double value) const {
        if (value >= least && value <= most) { return value; }
        if (turn > 0) { return value > most ? value - std::ceil((value - most) / turn) * turn : value + std::ceil((least - value) / turn) * turn; }
        const auto range = most - least;
        if (!stepped || !(range > 0) || !std::isfinite(range)) { return value; }
        const auto along = std::fmod(std::abs(value - least), 2 * range);
        return least + (along > range ? 2 * range - along : along);
    }
    std::shared_ptr<const Curve> linkSource;
    ClipTiming linkClock; // composition -> source local
    PropertyLink link;
    double compositionTime(double local) const { return clock.projectTime(local); }
    double projectTime(double composition) const { return projectClock.projectTime(composition); }
};

// Curve time is content-local. Clip placement never rewrites its keys.
class Curve {
public:
    Curve() = default;
    explicit Curve(double initialValue) : base(initialValue) {}

    double evaluate(double time) const {
        return evaluateWith(linked() ? linkedValue(time) : evaluateBase(time), time);
    }
    bool linked() const { return drivers != nullptr && drivers->linkSource != nullptr; }

    // Applies this property's routed modulators to a given
    // authored value (keys, a link, or a spatial path's coordinate).
    double evaluateWith(double authored, double time) const {
        const auto baseValue = std::isfinite(authored) ? authored : (std::isfinite(base) ? base : 0.0);
        auto value = baseValue;
        if (drivers != nullptr && !drivers->routes.empty()) {
            const auto composition = drivers->compositionTime(time);
            const auto project = drivers->projectTime(composition);
            for (const auto& route : drivers->routes) {
                const auto movement = route.amount * route.modulator->value(composition, project);
                value = route.mode == ModulationMode::add ? value + movement : value * (1 + movement);
            }
            if (std::isfinite(value)) { value = drivers->kept(value); }
        }
        return std::isfinite(value) ? value : baseValue;
    }

    double evaluateBase(double time) const {
        if (!std::isfinite(time)) {
            return base;
        }
        if (keys.empty()) {
            return base;
        }
        const auto right = std::upper_bound(keys.begin(), keys.end(), time,
            [](double value, const Keyframe& key) { return value < key.time; });
        if (right == keys.begin()) {
            return right->value;
        }
        const auto index = static_cast<std::size_t>(right - keys.begin()) - 1;
        const auto& left = keys[index];
        if (left.interpolation == Interpolation::spring) {
            auto value = left.value;
            eachSpring(keys, index, time, [&](std::size_t key, double remaining) { value += (keys[key - 1].value - keys[key].value) * remaining; });
            return value;
        }
        // A spring's own movement starts at its key: until then this waits.
        if (right == keys.end() || right->interpolation == Interpolation::spring) { return left.value; }
        const auto span = right->time - left.time;
        const auto t = (time - left.time) / span;
        switch (left.interpolation) {
            case Interpolation::hold:
            case Interpolation::spring: return left.value;
            case Interpolation::linear: return left.value + (right->value - left.value) * t;
            case Interpolation::hop: return left.value + (right->value - left.value) * t + left.hopRise(span, t);
            case Interpolation::smooth:
                return hermite(left.value, right->value, span, t, autoSlopes[index], autoSlopes[index + 1]);
            case Interpolation::cubic: {
                // A flat segment is exactly constant, free of rounding wobble.
                if (left.value == right->value && left.outgoingSlope == 0 && right->incomingSlope == 0) { return left.value; }
                if (left.outgoingInfluence == Keyframe::defaultInfluence && right->incomingInfluence == Keyframe::defaultInfluence) {
                    return hermite(left.value, right->value, span, t, left.outgoingSlope, right->incomingSlope);
                }
                return bezier(left.value, right->value, span, t, left.outgoingSlope, right->incomingSlope, left.outgoingInfluence, right->incomingInfluence);
            }
        }
        return left.value;
    }

    // The automatic tangent at a key, used when converting smooth to authored.
    double automaticSlope(std::size_t index) const { return index < autoSlopes.size() ? autoSlopes[index] : 0.0; }

    void setKey(Keyframe key) {
        if (!key.valid()) {
            throw std::invalid_argument("Keyframe values must be finite with influences in (0, 1]");
        }
        const auto existing = matchingKey(key.time);
        if (existing != keys.end()) {
            key.time = existing->time;
            *existing = key;
        } else {
            const auto position = std::lower_bound(keys.begin(), keys.end(), key.time,
                [](const Keyframe& value, double time) { return value.time < time; });
            keys.insert(position, key);
        }
        refreshTangents();
    }

    bool removeKey(double time) {
        const auto position = matchingKey(time);
        if (position == keys.end()) {
            return false;
        }
        keys.erase(position);
        refreshTangents();
        return true;
    }

    // Editing a keyed value must not erase its interpolation or tangents.
    void setKeyValue(double time, double value) {
        const auto found = matchingKey(time);
        auto key = found != keys.end() ? *found : Keyframe { time, value };
        key.value = value;
        setKey(key);
    }

    bool valid() const {
        if (!std::isfinite(base) || (link.has_value() && !link->valid())) {
            return false;
        }
        return std::all_of(keys.begin(), keys.end(), [](const Keyframe& key) { return key.valid(); });
    }
    // The highest its keys take it: a curve can pass them on the way.
    double most() const {
        if (keys.empty()) { return base; }
        auto found = keys.front().value;
        for (std::size_t index = 0; index < keys.size(); ++index) {
            const auto& key = keys[index];
            found = std::max(found, key.value);
            const auto last = index + 1 == keys.size();
            if (key.interpolation == Interpolation::spring) {
                const auto peak = key.time + key.springPeak();
                if (last || peak < keys[index + 1].time) { found = std::max(found, evaluateBase(peak)); }
            }
            const auto span = last ? key.settle : keys[index + 1].time - key.time;
            for (int step = 1; step < 16; ++step) { found = std::max(found, evaluateBase(key.time + span * step / 16)); }
        }
        return found;
    }
    bool animated() const { return !keys.empty(); }
    // Whether it holds one value throughout: no keys, and no link or
    // modulators to move it.
    bool steady() const { return keys.empty() && !linked() && (drivers == nullptr || drivers->routes.empty()); }
    // Every key gone, the value held as it was at `time`.
    void clearKeys(double time) {
        if (keys.empty()) { return; }
        base = evaluateBase(time);
        keys.clear();
        refreshTangents();
    }
    // The key at this time, matched as removeKey and setKeyValue match it.
    const Keyframe* findKey(double time) const {
        const auto index = matchingIndex(time);
        return index < 0 ? nullptr : &keys[static_cast<std::size_t>(index)];
    }
    bool hasKeyAt(double time) const { return findKey(time) != nullptr; }
    const std::vector<Keyframe>& keyframes() const { return keys; }
    double base = 0.0;
    std::optional<PropertyLink> link;
    std::shared_ptr<const CurveDrivers> drivers; // runtime only

    // Authored content equality: keys, base and link; runtime
    // drivers are ignored.
    bool sameAuthoring(const Curve& other) const { return base == other.base && link == other.link && keys == other.keys; }

private:
    double linkedValue(double time) const {
        const auto& d = *drivers;
        const auto composition = d.compositionTime(time) - d.link.delay;
        const auto sourceLocal = d.linkClock.localTime(composition);
        return d.linkSource->evaluate(sourceLocal) * d.link.scale + d.link.offset;
    }
    static double hermite(double a, double b, double span, double t, double outSlope, double inSlope) {
        const auto t2 = t * t, t3 = t2 * t;
        return (2.0 * t3 - 3.0 * t2 + 1.0) * a + (t3 - 2.0 * t2 + t) * span * outSlope
            + (-2.0 * t3 + 3.0 * t2) * b + (t3 - t2) * span * inSlope;
    }
    // Time-parametric Bezier: solve x(u) = t on the normalized segment, where
    // handle influences keep x monotone, then evaluate the value polynomial.
    static double bezier(double a, double b, double span, double t, double outSlope, double inSlope, double outInfluence, double inInfluence) {
        const auto x1 = outInfluence, x2 = 1.0 - inInfluence;
        const auto y1 = a + outSlope * outInfluence * span, y2 = b - inSlope * inInfluence * span;
        const auto curve = [](double p0, double p1, double p2, double p3, double u) {
            const auto v = 1.0 - u;
            return v * v * v * p0 + 3.0 * v * v * u * p1 + 3.0 * v * u * u * p2 + u * u * u * p3;
        };
        double low = 0, high = 1, u = t;
        for (int iteration = 0; iteration < 24; ++iteration) {
            const auto x = curve(0, x1, x2, 1, u);
            if (std::abs(x - t) < 1.0e-12) { break; }
            if (x < t) { low = u; } else { high = u; }
            const auto v = 1.0 - u;
            const auto derivative = 3.0 * v * v * x1 + 6.0 * v * u * (x2 - x1) + 3.0 * u * u * (1.0 - x2);
            const auto next = derivative > 1.0e-9 ? u - (x - t) / derivative : 0.5 * (low + high);
            u = next > low && next < high ? next : 0.5 * (low + high);
        }
        return curve(a, y1, y2, b, u);
    }
    // Auto-clamped tangents: Catmull-Rom limited per Fritsch-Carlson so each
    // smooth segment is monotone between monotone keys; extremes stay flat.
    void refreshTangents() {
        autoSlopes.assign(keys.size(), 0.0);
        for (std::size_t k = 1; k + 1 < keys.size(); ++k) {
            const auto& previous = keys[k - 1];
            const auto& current = keys[k];
            const auto& next = keys[k + 1];
            const auto before = (current.value - previous.value) / (current.time - previous.time);
            const auto after = (next.value - current.value) / (next.time - current.time);
            if (!std::isfinite(before) || !std::isfinite(after) || before * after <= 0) { continue; }
            const auto central = (next.value - previous.value) / (next.time - previous.time);
            const auto limit = 3.0 * std::min(std::abs(before), std::abs(after));
            autoSlopes[k] = std::copysign(std::min(std::abs(central), limit), central);
        }
    }
    std::vector<Keyframe>::iterator matchingKey(double time) {
        const auto index = matchingIndex(time);
        return index < 0 ? keys.end() : keys.begin() + index;
    }
    std::ptrdiff_t matchingIndex(double time) const {
        if (!std::isfinite(time)) { return -1; }
        const auto next = std::lower_bound(keys.begin(), keys.end(), time,
            [](const Keyframe& key, double value) { return key.time < value; });
        if (next != keys.end() && sameTime(next->time, time)) { return next - keys.begin(); }
        if (next != keys.begin() && sameTime((next - 1)->time, time)) { return next - 1 - keys.begin(); }
        return -1;
    }
    std::vector<Keyframe> keys;
    std::vector<double> autoSlopes;
};

// A target's curves by property name. Lookups also take string views.
using PropertyMap = std::map<std::string, Curve, std::less<>>;

}
