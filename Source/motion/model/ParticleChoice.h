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
enum class Look { dot, glitter, snowflake, circle, ripple };
inline constexpr std::array<const char*, 5> lookNames {"dot", "glitter", "snowflake", "circle", "ripple"};
}

// What a clip of particles has beside its numbers.
struct ParticleChoice {
    particles::Way way = particles::Way::burst;
    particles::Look look = particles::Look::dot;
    // The clip of particles in the same composition that these come out of:
    // a burst where each of those lands or goes out, a jet all along its way.
    // 0 for none.
    Id from = 0;
    // Which roll of the dice: another is thrown differently.
    int seed = 1;
    bool operator==(const ParticleChoice&) const = default;
};
}
