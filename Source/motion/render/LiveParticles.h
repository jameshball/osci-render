#pragma once

#include "../model/LiveLevels.h"
#include "../model/Modulators.h"
#include "../model/Particles.h"
#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace motion {
// Another moment for as long as this lasts, for whoever draws a live one: what
// everything was when a hit came, say.
class LiveMomentAt {
public:
    explicit LiveMomentAt(const LiveMoment& moment) : before(std::exchange(liveMoment(), moment)) {}
    ~LiveMomentAt() { liveMoment() = before; }
    LiveMomentAt(const LiveMomentAt&) = delete;
    LiveMomentAt& operator=(const LiveMomentAt&) = delete;

private:
    const LiveMoment before;
};

// The particles a sound that is coming in sets off: a burst for each of its
// hits, as big and as placed as its clip was at that moment, which then goes on
// by the clock, so it does with the timeline stopped too. Each hit's burst is
// made once and kept until it has burnt out. One thread's at a time, and not
// the audio thread's.
class LiveParticles {
public:
    // How a clip's particles are thrown at a moment of the project's time, with
    // everything about it as it is then (see LiveMoment).
    using Thrown = std::function<particles::Emitter(double projectTime)>;
    struct Burst {
        std::size_t sound = 0;
        std::uint64_t number = 0;
        // When its hit came, by the clock.
        double clock = 0;
        std::shared_ptr<const particles::Swarm> swarm;
    };

    // `hits`: what sets it off, if it is set off by something itself. `parent`:
    // the live particles it comes out of, if any; and `source`, those of them
    // that aren't live, with their own time at one of the project's.
    LiveParticles(Thrown thrown, std::vector<PreparedModulator::Live> hits, std::shared_ptr<LiveParticles> parent, std::shared_ptr<const particles::Swarm> source, std::function<double(double)> sourceTime)
        : thrown(std::move(thrown)), hits(std::move(hits)), parent(std::move(parent)), source(std::move(source)), sourceTime(std::move(sourceTime)) {}

    // What there is of them at this thread's live moment.
    std::vector<particles::Stroke> strokes() {
        std::vector<particles::Stroke> all;
        const auto now = liveMoment().wall;
        for (const auto& burst : bursts()) {
            auto some = particles::strokesAt(*burst.swarm, now);
            all.insert(all.end(), std::make_move_iterator(some.begin()), std::make_move_iterator(some.end()));
        }
        return all;
    }

private:
    // As long ago as one can have been set off and still be seen, and no more
    // of them than anyone could follow.
    static constexpr double longest = 20;
    static constexpr std::size_t most = 64;
    // What a hit moves is as it is a moment after it.
    static constexpr double settled = 1.0 / 120;

    std::vector<Burst> bursts() {
        const auto moment = liveMoment();
        std::vector<Burst> found;
        if (moment.count == 0) { return found; }
        if (!hits.empty()) {
            for (std::size_t sound = 0; sound < hits.size(); ++sound) {
                if (hits[sound].levels == nullptr) { continue; }
                hits[sound].levels->eachHit(moment.wall - longest, moment.wall, [&](std::uint64_t number, double clock) { found.push_back({sound, number, clock, nullptr}); });
            }
            std::sort(found.begin(), found.end(), [](const Burst& a, const Burst& b) { return a.clock < b.clock; });
            if (found.size() > most) { found.erase(found.begin(), found.end() - static_cast<std::ptrdiff_t>(most)); }
        } else if (parent != nullptr) {
            found = parent->bursts();
        }
        std::erase_if(kept, [&](const auto& each) { return each.second.clock < moment.wall - longest; });
        std::erase_if(found, [&](Burst& burst) {
            burst.swarm = swarmOf(burst, moment);
            return burst.swarm == nullptr || burst.swarm->flights.empty();
        });
        return found;
    }

    std::shared_ptr<const particles::Swarm> swarmOf(const Burst& burst, const LiveMoment& moment) {
        const auto key = std::pair(burst.sound, burst.number);
        const auto known = kept.find(key);
        // Numbered from nothing again when a sound is turned off and on.
        if (known != kept.end() && std::abs(known->second.clock - burst.clock) < .02) { return known->second.swarm; }
        // Where the timeline was then: where it still is, if it's stopped.
        const auto time = moment.still ? moment.time : moment.time - (moment.wall - burst.clock);
        if (!hits.empty() && !hits[burst.sound].on(time)) { return nullptr; }
        const auto then = std::min(burst.clock + settled, moment.wall);
        std::shared_ptr<particles::Swarm> made;
        {
            // Counted apart from every other moment, for what is worked out
            // once for each.
            const LiveMomentAt at({time, moment.count + ((burst.number + 1) << 40) + (static_cast<std::uint64_t>(burst.sound) << 32), then, moment.still});
            auto emitter = thrown(time);
            emitter.steady = true;
            emitter.until = std::numeric_limits<double>::max();
            particles::Swarm flying;
            if (!hits.empty()) {
                emitter.bursts = std::vector<double> {burst.clock};
                emitter.firstBurst = static_cast<double>(burst.number % 100000);
                if (parent != nullptr) {
                    // Out of whichever of them are in the air.
                    for (const auto& other : parent->bursts()) { flying.add(*other.swarm); }
                    emitter.source = &flying;
                } else if (source != nullptr) {
                    emitter.source = source.get();
                    emitter.toSource = [this, time](double) { return sourceTime(time); };
                }
            } else {
                emitter.bursts.reset();
                emitter.source = burst.swarm.get();
            }
            made = std::make_shared<particles::Swarm>(particles::Swarm::made(emitter));
        }
        // Until what it moves has settled it may yet be bigger.
        if (moment.wall >= burst.clock + settled) { kept[key] = {burst.clock, made}; }
        return made;
    }

    struct Kept {
        double clock = 0;
        std::shared_ptr<const particles::Swarm> swarm;
    };
    const Thrown thrown;
    const std::vector<PreparedModulator::Live> hits;
    const std::shared_ptr<LiveParticles> parent;
    const std::shared_ptr<const particles::Swarm> source;
    const std::function<double(double)> sourceTime;
    std::map<std::pair<std::size_t, std::uint64_t>, Kept> kept;
};
}
