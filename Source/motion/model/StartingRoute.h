#pragma once

#include "Modulation.h"
#include "PropertySpecs.h"
#include <algorithm>
#include <cmath>

namespace motion {
// How a modulator moves what it drives: there and back about its value,
// round and round, up from it and down again, or on a step at a time.
enum class Movement { swing, round, push, step };
inline Movement movementOf(const Modulation& shape) {
    if (shape.waveform == ModulationWaveform::saw) { return Movement::round; }
    if (shape.waveform != ModulationWaveform::soundtrack) { return Movement::swing; }
    return shape.follows == MusicFollows::steps ? Movement::step : Movement::push;
}

// How far a modulator moves a property to begin with, wherever the two are
// joined. What the property says of itself (its spec) and how the modulator
// moves decide it, never which property or modulator it is. `now` is the
// property's value (keyed, the most it reaches).
inline double startingAmount(const PropertySpec& spec, const Modulation& shape, double now) {
    const auto movement = movementOf(shape);
    // What goes round is taken all the way round (a saw goes from -1 to 1),
    // and otherwise an eighth of the way.
    if (spec.turn > 0) { return movement == Movement::round ? spec.turn / 2 : spec.turn / 8; }
    if (spec.counts() && movement == Movement::step) { return 1; }
    if (!spec.bounded()) {
        // 25 of its steps, by how it is beside its usual size: an object half
        // as big grows half as much, and none turns inside out.
        const auto usual = 25 * spec.step;
        return spec.defaultValue != 0 && now != 0 ? usual * std::abs(now / spec.defaultValue) : usual;
    }
    // A quarter of its range; a size, at most half of what there is of it.
    const auto above = now - spec.minimum;
    auto amount = (spec.maximum - spec.minimum) / 4;
    if (!spec.share() && above > 0) { amount = std::min(amount, above / 2); }
    if (spec.counts()) { amount = std::max(1.0, std::round(amount)); }
    // One way only, a small one still moves enough to see; and up from where
    // there is no room above goes down instead.
    const auto upwards = movement == Movement::push || movement == Movement::step;
    if (upwards) { amount = std::max(amount, 10 * spec.step); }
    return upwards && spec.maximum - now < amount && above > spec.maximum - now ? -amount : amount;
}
}
