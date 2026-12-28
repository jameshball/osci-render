#pragma once

#include "Id.h"
#include <array>
#include <cstdint>

namespace motion {
namespace particles {
// How they come out: all at once from a point, steadily from one, steadily
// down through an area, or hanging about in one.
enum class Way { burst, jet, fall, drift };
inline constexpr std::array<const char*, 4> wayNames {"burst", "jet", "fall", "drift"};
// What each is drawn as.
enum class Look { dot, glitter, snowflake, circle, ripple, clip };
inline constexpr std::array<const char*, 6> lookNames {"dot", "glitter", "snowflake", "circle", "ripple", "clip"};
// As they're listed; the clips they can be drawn as follow by their own names.
inline constexpr std::array<const char*, 5> lookLabels {"Dot", "Glitter", "Snowflake", "Circle", "Ripple"};
}

// The most clips of particles one can come out of, each out of the next.
namespace particles { inline constexpr int deepest = 16; }

// What a clip of particles has beside its numbers.
struct ParticleChoice {
    particles::Way way = particles::Way::burst;
    particles::Look look = particles::Look::dot;
    // The clip in the same composition that these come out of. Other particles:
    // a burst where each of those lands or goes out, a jet all along its way.
    // A drawing: from its lines. 0 for none.
    Id from = 0;
    // The clip each is drawn as, small, when its look is a clip.
    Id drawnAs = 0;
    // Which roll of the dice: another is thrown differently.
    int seed = 1;
    bool operator==(const ParticleChoice&) const = default;
};
}
