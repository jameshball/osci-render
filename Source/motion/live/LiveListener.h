#pragma once

#include "../model/LiveHits.h"
#include "../model/LiveLevels.h"
#include "../model/Modulation.h"
#include "../render/PreparedSoundtrack.h"
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <vector>

namespace motion {
// Works out what each modulator that listens to one sound gives, as it comes in.
// All on the listening thread.
class LiveListener {
public:
    // Only what makes a difference to it while it's live: not a hit's rise, as
    // it would have to start before the hit.
    static Modulation heardAs(const Modulation& shape) {
        Modulation heard;
        heard.waveform = ModulationWaveform::soundtrack;
        heard.band = shape.band;
        heard.follows = shape.follows;
        if (shape.follows != MusicFollows::steps) { heard.fall = shape.fall; }
        if (shape.follows != MusicFollows::loudness) { heard.sensitivity = shape.sensitivity; }
        if (shape.follows == MusicFollows::steps) { heard.settle = shape.settle; }
        if (shape.follows == MusicFollows::hits) {
            heard.hold = shape.hold;
            heard.even = shape.even;
        }
        return heard;
    }

    class Follower {
    public:
        explicit Follower(const Modulation& wanted) : shape(heardAs(wanted)), hits(shape.sensitivity) {}
        const Modulation shape;
        const std::shared_ptr<LiveLevels> levels = std::make_shared<LiveLevels>();
        // When someone last had its levels, for whoever keeps it.
        double heldAt = 0;

        // The listening thread, or whoever makes it before anyone else has it:
        // on to the newest of what was heard, from `earliest` at most. One just
        // made has all that was heard before it, so that a change to its shape
        // only changes the shape.
        void follow(const std::shared_ptr<const LiveHistory>& from, std::uint64_t earliest = 0) {
            const auto reached = from->reached();
            if (std::exchange(history, from) != from) {
                levels->clear();
                struck.clear();
                done = std::max(earliest, reached > LiveHistory::window ? reached - LiveHistory::window : 0);
            }
            if (!levels->heard()) { levels->beginAt(done); }
            for (; done < reached; ++done) { levels->add(valueAt(done), done + 1 == reached ? from->clock() : std::nullopt); }
        }
        // Before anyone else has it: goes on counting from where another had
        // got to, however many it found itself.
        void countFrom(const Follower& other) {
            const auto more = std::round(other.levels->ago(0) - levels->ago(0));
            steps += more;
            levels->raise(more);
        }

    private:
        struct Struck {
            double since, strength;
        };
        double valueAt(std::uint64_t moment) {
            const auto band = static_cast<std::size_t>(shape.band);
            if (shape.follows == MusicFollows::loudness) {
                const auto keeps = std::exp(-4.6 / (std::max(.02, shape.fall) * sound::rate));
                level = std::max(history->loudness(moment, band), level * keeps);
                return level;
            }
            for (auto& each : struck) { each.since += step; }
            const auto hit = hits.take(history->hit(moment, band));
            if (hit.has_value() && !hit->more) { levels->strike(); }
            if (shape.follows == MusicFollows::steps) {
                // Those that have arrived are counted, and let go of.
                const auto arrived = std::partition(struck.begin(), struck.end(), [&](const auto& each) { return each.since < shape.settle; });
                steps += static_cast<double>(struck.end() - arrived);
                struck.erase(arrived, struck.end());
                if (hit.has_value() && !hit->more) {
                    if (shape.settle > 0) { struck.push_back({0, 1}); } else { steps += 1; }
                }
                auto value = steps;
                for (const auto& each : struck) { value += sound::stepAt(each.since, shape.settle); }
                return value;
            }
            if (hit.has_value() && !shape.even) {
                if (!hit->more) { struck.push_back({0, hit->strength}); } else if (!struck.empty()) { struck.back().strength = hit->strength; }
            } else if (hit.has_value() && !hit->more) {
                struck.push_back({0, 1});
            }
            const sound::HitShape drawn {0, shape.hold, shape.fall, shape.even};
            std::erase_if(struck, [&](const auto& each) { return each.since > shape.hold + shape.fall; });
            double value = 0;
            for (const auto& each : struck) { value = std::max(value, drawn.at(each.since, each.strength)); }
            return value;
        }

        std::shared_ptr<const LiveHistory> history;
        std::uint64_t done = 0;
        sound::LiveHits hits;
        std::vector<Struck> struck;
        double level = 0, steps = 0;
    };

    // `hop` more samples, mono at analysisRate, for each of `followers`.
    // `now`: the clock as they came, in seconds.
    void take(const float* samples, const std::vector<std::shared_ptr<Follower>>& followers, std::optional<double> now = std::nullopt, const std::vector<std::shared_ptr<LiveHeights>>& standing = {}) {
        const auto clock = steady(now);
        spectrum.take(samples);
        for (std::size_t index = 0; index < sound::hop; ++index) { bands.take(samples[index]); }
        bands.settle();
        std::array<double, LiveHistory::bandsKept> hits, loud;
        for (std::size_t band = 0; band < hits.size(); ++band) {
            hits[band] = rises[band].listen(spectrum);
            loud[band] = bands.level(static_cast<ModulationBand>(band));
        }
        history->add(hits, loud, LiveHeights::loudIn(spectrum), clock);
        for (const auto& follower : followers) { follower->follow(history); }
        for (const auto& each : standing) { each->follow(history); }
    }

    // What it has just heard.
    const sound::LiveSpectrum& heard() const { return spectrum; }
    // All it has heard lately, for whatever starts to follow it now.
    const std::shared_ptr<LiveHistory>& all() const { return history; }

private:
    static constexpr double step = 1 / sound::rate;

    // When this was, by a clock that goes on evenly: samples come several steps
    // at a time, so when each comes is not when it was. As the soonest of the
    // last second came, which keeps two inputs' clocks from drifting apart.
    double steady(std::optional<double> now) {
        const auto heardFor = static_cast<double>(++steps) / sound::rate;
        if (!now.has_value()) { return heardFor; }
        soonest = std::min(soonest, *now - heardFor);
        if (steps == 1 || soonest < offset || steps % static_cast<std::uint64_t>(sound::rate) == 0) {
            offset = soonest;
            if (steps > 1) { soonest = *now - heardFor; }
        }
        return offset + heardFor;
    }

    // How loud it is and each of its bands are, beside their loudest lately:
    // what a song's loudness is beside its loudest of all.
    class Bands {
    public:
        void take(float sample) {
            const auto value = static_cast<double>(sample);
            std::array<double, 4> parts {value, value, value, value};
            for (std::size_t band = 1; band < parts.size(); ++band) {
                for (auto& filter : filters[band - 1]) { parts[band] = filter.process(parts[band]); }
            }
            for (std::size_t band = 0; band < parts.size(); ++band) { peak[band] = std::max(peak[band], std::abs(parts[band])); }
        }
        // At the end of each step.
        void settle() {
            static const auto fades = std::exp(-1 / (sound::rate * 20));
            for (std::size_t band = 0; band < peak.size(); ++band) {
                smooth[band] = peak[band] > smooth[band] ? smooth[band] + (peak[band] - smooth[band]) * .6 : peak[band];
                // Never so quiet that the room itself is the loudest thing.
                loudest[band] = std::max({smooth[band], loudest[band] * fades, quietest});
                peak[band] = 0;
            }
        }
        double level(ModulationBand band) const {
            const auto index = static_cast<std::size_t>(band);
            return smooth[index] / loudest[index];
        }

    private:
        static constexpr double quietest = .01;
        struct Filter {
            double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
            Filter(double frequency, bool high) {
                const auto turn = 2 * std::numbers::pi * frequency / sound::analysisRate;
                const auto cosine = std::cos(turn), alpha = std::sin(turn) / std::numbers::sqrt2, a0 = 1 + alpha;
                b0 = (high ? 1 + cosine : 1 - cosine) / 2 / a0;
                b1 = (high ? -(1 + cosine) : 1 - cosine) / a0;
                b2 = b0;
                a1 = -2 * cosine / a0;
                a2 = (1 - alpha) / a0;
            }
            double process(double input) {
                const auto output = b0 * input + z1;
                z1 = b1 * input - a1 * output + z2;
                z2 = b2 * input - a2 * output;
                return output;
            }
        };
        // The same edges as a song's bands (soundtrackBandEnvelopes).
        std::array<std::array<Filter, 2>, 3> filters {{{Filter(150, false), Filter(150, false)}, {Filter(300, true), Filter(2500, false)}, {Filter(5000, true), Filter(5000, true)}}};
        std::array<double, 4> peak {}, smooth {}, loudest {quietest, quietest, quietest, quietest};
    };

    sound::LiveSpectrum spectrum;
    std::array<sound::LiveRises, LiveHistory::bandsKept> rises {sound::LiveRises(soundRange(ModulationBand::all)), sound::LiveRises(soundRange(ModulationBand::bass)), sound::LiveRises(soundRange(ModulationBand::mids)), sound::LiveRises(soundRange(ModulationBand::highs))};
    Bands bands;
    const std::shared_ptr<LiveHistory> history = std::make_shared<LiveHistory>();
    std::uint64_t steps = 0;
    double offset = 0, soonest = std::numeric_limits<double>::infinity();
};
}
