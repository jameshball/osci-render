#pragma once

#include "Id.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <numbers>
#include <vector>

namespace motion::sound {
struct Spectrum;
}

namespace motion {
enum class ModulationWaveform { sine, triangle, saw, square, noiseSmooth, noiseHold, soundtrack };
// Which part of the soundtrack a soundtrack modulator follows: all of it, or
// its lows (kick, bass), middle (vocals, snare) or highs (hi-hats, cymbals).
enum class ModulationBand { all, bass, mids, highs };
inline constexpr std::array<const char*, 4> modulationBandNames {"All", "Bass", "Mids", "Highs"};

// The composition's soundtrack loudness, 0..1, sampled on a fixed grid. Built
// once per prepared composition and read by soundtrack modulators, in project
// time.
struct SoundtrackEnvelope {
    std::vector<float> values;
    double rate = 240;
    // When each thing it jumps or steps on at hits, in order, for what is set
    // off by them.
    std::vector<double> hits;
    // How loud each moment is by itself, for loudness as projects from before
    // it was steadied have it (see Modulation::asBefore).
    std::vector<float> levels;
    // It jumps from each moment to the next, with nothing between them: a step
    // that takes no time is never caught part of the way.
    bool jumps = false;
    double at(double projectTime) const {
        if (values.empty() || !std::isfinite(projectTime) || projectTime < 0) { return 0; }
        const auto position = std::min(projectTime * rate, static_cast<double>(values.size() - 1));
        const auto index = static_cast<std::size_t>(position);
        if (index + 1 >= values.size()) { return values.back(); }
        if (jumps) { return values[index]; }
        const auto fraction = position - static_cast<double>(index);
        return values[index] * (1 - fraction) + values[index + 1] * fraction;
    }
};
// The soundtrack's envelope for each band, by ModulationBand (null where none
// was built).
struct SoundtrackEnvelopes {
    std::array<std::shared_ptr<const SoundtrackEnvelope>, modulationBandNames.size()> bands;
    // What its hits are found in, once a modulator needs it.
    std::shared_ptr<const sound::Spectrum> spectrum;
    std::shared_ptr<const SoundtrackEnvelope>& operator[](std::size_t band) { return bands[band]; }
    const std::shared_ptr<const SoundtrackEnvelope>& operator[](std::size_t band) const { return bands[band]; }
    bool operator==(const SoundtrackEnvelopes&) const = default;
};
enum class ModulationMode { add, multiply };
// What of the soundtrack a modulator follows: how loud it is, a jump at each
// thing that hits in it, or a step on at each, which stays.
enum class MusicFollows { loudness, hits, steps };

// A modulator's wave and clock: how it moves from -1 to 1 over time (the
// soundtrack's loudness is read by the prepared modulator instead).
struct Modulation {
    ModulationWaveform waveform = ModulationWaveform::sine;
    double rateHz = 1;
    double phase = 0;
    bool tempoSync = false;
    double beatsPerCycle = 1;
    std::uint32_t seed = 0;
    ModulationBand band = ModulationBand::all;
    MusicFollows follows = MusicFollows::loudness;
    // `sensitivity`, in percent: at 0 only the strongest hits count, at 100
    // nearly everything. `fall`: the seconds loudness or a hit takes to go.
    double sensitivity = 50, fall = .28;
    // The rest of a hit's shape: the seconds it takes to get to its top, all
    // before it hits, and stays there. `even`: every hit goes as high as the
    // hardest. `settle`: the seconds each step takes.
    double rise = 0, hold = 0, settle = .15;
    bool even = false;
    // The one audio track it listens to, heard by itself and even when muted; 0
    // is everything that plays.
    Id track = 0;
    // Loudness that falls straight from every peak, dipping between the waves of
    // a low note, however long `fall` is: what it was before it was steadied, so
    // that projects from then are as they were.
    bool asBefore = false;

    bool operator==(const Modulation&) const = default;
    bool valid() const {
        return static_cast<int>(waveform) >= 0 && static_cast<int>(waveform) <= 6
            && static_cast<int>(band) >= 0 && static_cast<int>(band) <= static_cast<int>(ModulationBand::highs)
            && static_cast<int>(follows) >= 0 && static_cast<int>(follows) <= static_cast<int>(MusicFollows::steps)
            && std::isfinite(rateHz) && rateHz >= 0.001 && rateHz <= 1000
            && std::isfinite(phase) && phase >= 0 && phase <= 1
            && std::isfinite(sensitivity) && sensitivity >= 0 && sensitivity <= 100 && std::isfinite(fall) && fall >= .02 && fall <= 10
            && std::isfinite(rise) && rise >= 0 && rise <= 5 && std::isfinite(hold) && hold >= 0 && hold <= 5 && std::isfinite(settle) && settle >= 0 && settle <= 5
            && std::isfinite(beatsPerCycle) && beatsPerCycle >= 0.0625 && beatsPerCycle <= 64;
    }

    // Pure owner-time evaluation: no oscillator state, random generator,
    // sample-rate dependency or history, including when scrubbing backwards.
    double value(double time, double bpm = 120) const {
        if (waveform == ModulationWaveform::soundtrack || !valid() || !std::isfinite(time) || (tempoSync && (!std::isfinite(bpm) || bpm <= 0))) {
            return 0;
        }
        const auto frequency = tempoSync ? bpm / (60 * beatsPerCycle) : rateHz;
        return atCycles(time * frequency + phase);
    }
    // Tempo-synced value at a musical position, for clocks that follow a map.
    double valueAtBeats(double beats) const {
        if (!valid() || !tempoSync || waveform == ModulationWaveform::soundtrack) { return 0; }
        return atCycles(beats / beatsPerCycle + phase);
    }
    double atCycles(double cycles) const {
        if (!std::isfinite(cycles)) {
            return 0;
        }
        const auto cycle = std::floor(cycles);
        const auto fraction = cycles - cycle;
        switch (waveform) {
            case ModulationWaveform::sine: return std::sin(fraction * 2 * std::numbers::pi);
            case ModulationWaveform::triangle: return 1 - 4 * std::abs(fraction - 0.5);
            case ModulationWaveform::saw: return 2 * fraction - 1;
            case ModulationWaveform::square: return fraction < 0.5 ? 1 : -1;
            case ModulationWaveform::noiseHold: return noise(cycle);
            case ModulationWaveform::noiseSmooth: {
                const auto t = fraction * fraction * (3 - 2 * fraction);
                return noise(cycle) * (1 - t) + noise(cycle + 1) * t;
            }
            // The soundtrack's loudness is read from the soundtrack, not a cycle.
            case ModulationWaveform::soundtrack: return 0;
        }
        return 0;
    }

private:
    double noise(double cycle) const {
        // Wrapping before conversion makes negative and extreme finite times
        // defined on every platform. Unsigned hash overflow is intentional.
        auto wrapped = std::fmod(cycle, 4294967296.0);
        if (wrapped < 0) {
            wrapped += 4294967296.0;
        }
        auto bits = static_cast<std::uint32_t>(wrapped) ^ seed;
        bits += 0x9e3779b9u;
        bits = (bits ^ (bits >> 16)) * 0x21f0aaadu;
        bits = (bits ^ (bits >> 15)) * 0x735a2d97u;
        bits ^= bits >> 15;
        return static_cast<double>(bits) / 4294967295.0 * 2 - 1;
    }
};
}
