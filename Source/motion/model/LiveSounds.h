#pragma once

#include "LiveLevels.h"
#include "LiveSourceIdentity.h"
#include "Modulation.h"
#include <memory>

namespace motion {
// The sounds coming in, for what is prepared to be drawn live. Any thread.
class LiveSounds {
public:
    virtual ~LiveSounds() = default;
    // What a modulator of this shape gives from one, for as long as it's
    // held: the same again for another that would give the same.
    virtual std::shared_ptr<const LiveLevels> levels(const std::shared_ptr<const LiveSourceIdentity>& sound, const Modulation& shape) = 0;
    // How high its pitches stand, for shapes made of it, likewise.
    virtual std::shared_ptr<const LiveHeights> heights(const std::shared_ptr<const LiveSourceIdentity>&, double) { return nullptr; }
};
}
