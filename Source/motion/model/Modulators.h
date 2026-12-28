#pragma once

#include "Id.h"
#include "LiveLevels.h"
#include "Modulation.h"
#include "Tempo.h"
#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace motion {
// What separates the parts of a name or a line of facts: "Lamp · Fire".
inline constexpr std::string_view separator = " \xc2\xb7 ";

// Reusable modulation sources owned by a composition. One modulator can drive
// any number of properties through routes, so several objects share a single
// clock (an LFO, a random walk or the soundtrack).
struct Modulator {
    Id id = 0;
    std::string name = "Modulator";
    // The waveform, clock and seed (each route carries its own depth).
    Modulation shape;

    bool operator==(const Modulator&) const = default;
    // Its name's longest, in UTF-8 bytes.
    static constexpr std::size_t longestName = 120;
    bool valid() const { return id != 0 && !name.empty() && name.size() <= longestName && shape.valid(); }
    // Oscillators are bipolar (-1..1); soundtrack loudness is unipolar (0..1).
    bool unipolar() const { return shape.waveform == ModulationWaveform::soundtrack; }
};

// A modulator driving one property: value += amount * m (add) or
// value *= 1 + amount * m (multiply), after keys and any link.
struct ModulationRoute {
    Id id = 0;
    Id modulator = 0;
    Id target = 0;
    std::string property;
    double amount = 1;
    ModulationMode mode = ModulationMode::add;
    // Driven past the end of what goes round (an angle, a hue), it stays there
    // rather than coming in at the other end: how projects from before they went
    // round were made, so they are as they were.
    bool stops = false;

    bool operator==(const ModulationRoute&) const = default;
    bool valid() const {
        return id != 0 && modulator != 0 && target != 0 && !property.empty() && std::isfinite(amount) && amount >= -1000000 && amount <= 1000000
            && (mode == ModulationMode::add || mode == ModulationMode::multiply);
    }
};

// Prepared, immutable evaluation of one modulator in its composition's time.
// All state is precomputed; value() is allocation-free and pure.
struct PreparedModulator {
    Modulation shape;
    double bpm = 120;
    std::optional<Tempo> tempo; // set when the composition has tempo changes
    std::shared_ptr<const SoundtrackEnvelope> soundtrack; // project time
    // What it gives from sound that's coming in, and when that is on the
    // timeline.
    struct Live {
        std::shared_ptr<const LiveLevels> levels;
        std::vector<std::pair<double, double>> spans;
        bool on(double projectTime) const {
            return std::any_of(spans.begin(), spans.end(), [projectTime](const auto& span) { return projectTime >= span.first && projectTime < span.second; });
        }
        double at(double projectTime) const { return levels != nullptr && on(projectTime) ? levels->at(projectTime) : 0; }
    };
    std::vector<Live> live;

    // `time` is the owning composition's time; `projectTime` reaches the
    // soundtrack, which always runs on the main timeline.
    double value(double time, double projectTime) const {
        if (!std::isfinite(time)) { return 0; }
        if (shape.waveform == ModulationWaveform::soundtrack) {
            // Whichever is higher just then; steps count the hits of both.
            // Stopped on a loud moment of a song, that moment isn't playing: it
            // would only hold up what the live sound is to move.
            const auto waits = liveMoment().still && shape.follows != MusicFollows::steps
                && std::any_of(live.begin(), live.end(), [projectTime](const auto& each) { return each.on(projectTime) && each.levels != nullptr && each.levels->heard(); });
            auto heard = soundtrack != nullptr && !waits ? soundtrack->at(projectTime) : 0.0;
            for (const auto& each : live) {
                const auto now = each.at(projectTime);
                heard = shape.follows == MusicFollows::steps ? heard + now : std::max(heard, now);
            }
            return heard;
        }
        return shape.tempoSync && tempo.has_value() ? shape.valueAtBeats(tempo->beats(time)) : shape.value(time, bpm);
    }
};
}
