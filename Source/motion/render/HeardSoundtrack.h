#pragma once

#include "PreparedSoundtrack.h"
#include <JuceHeader.h>
#include <algorithm>
#include <deque>

namespace motion {
// What has been heard in the last few soundtracks. Every edit prepares the
// composition again, and few change its sound: a song is only listened to once.
class Heard {
public:
    static Heard& all() {
        static Heard heard;
        return heard;
    }
    // Its loudness, or one of its bands'. Null if cancelled.
    std::shared_ptr<const SoundtrackEnvelope> loudness(const PreparedSoundtrack& soundtrack, double duration, ModulationBand band, const std::atomic<bool>* cancel = nullptr) {
        const auto key = keyOf(soundtrack, duration);
        const auto index = static_cast<std::size_t>(band);
        auto known = find(key);
        if (known[index] != nullptr) { return known[index]; }
        const auto sample = [&soundtrack](double time) { return soundtrack.sample(time); };
        SoundtrackEnvelopes made;
        if (band == ModulationBand::all) { made[0] = soundtrackLoudness(duration, sample, cancel); } else { made = soundtrackBandEnvelopes(duration, sample, cancel); }
        return keep(key, std::move(made))[index];
    }
    // Its spectrum, for its hits and for shapes made from it. Null if cancelled,
    // or with `wait` false, when it has yet to be listened to.
    std::shared_ptr<const sound::Spectrum> spectrum(const PreparedSoundtrack& soundtrack, double duration, const std::atomic<bool>* cancel = nullptr, bool wait = true) {
        if (soundtrack.silent()) { return nullptr; }
        const auto key = keyOf(soundtrack, duration);
        auto known = find(key);
        if (known.spectrum != nullptr || !wait) { return known.spectrum; }
        const auto count = static_cast<std::size_t>(std::max(0.0, duration) * sound::analysisRate);
        auto found = std::make_shared<const sound::Spectrum>(sound::spectrumOf(count, [&soundtrack](std::size_t index) {
            const auto at = soundtrack.sample(static_cast<double>(index) / sound::analysisRate);
            return (at.left + at.right) / 2;
        }, cancel, std::max(1, juce::SystemStats::getNumCpus() - 2)));
        if (found->empty()) { return nullptr; }
        SoundtrackEnvelopes made;
        made.spectrum = std::move(found);
        return keep(key, std::move(made)).spectrum;
    }

private:
    static std::uint64_t keyOf(const PreparedSoundtrack& soundtrack, double duration) { return soundtrack.fingerprint() ^ (std::bit_cast<std::uint64_t>(duration) * 0x9e3779b97f4a7c15ull); }
    SoundtrackEnvelopes find(std::uint64_t key) {
        const juce::SpinLock::ScopedLockType lock(guard);
        const auto found = std::find_if(kept.begin(), kept.end(), [key](const auto& entry) { return entry.first == key; });
        return found != kept.end() ? found->second : SoundtrackEnvelopes {};
    }
    // Adds what was made to what is known of it: what is known already stays, so
    // everything made from it is found again.
    SoundtrackEnvelopes keep(std::uint64_t key, SoundtrackEnvelopes made) {
        SoundtrackEnvelopes released;
        const juce::SpinLock::ScopedLockType lock(guard);
        auto found = std::find_if(kept.begin(), kept.end(), [key](const auto& entry) { return entry.first == key; });
        if (found == kept.end()) {
            if (kept.size() >= mostKept) {
                released = std::move(kept.front().second);
                kept.erase(kept.begin());
            }
            found = kept.insert(kept.end(), {key, {}});
        }
        for (std::size_t band = 0; band < made.bands.size(); ++band) {
            if (found->second[band] == nullptr) { found->second[band] = made[band]; }
        }
        if (found->second.spectrum == nullptr) { found->second.spectrum = made.spectrum; }
        return found->second;
    }
    // Enough for a song and the tracks it's made of, each heard by itself.
    static constexpr std::size_t mostKept = 8;
    juce::SpinLock guard;
    std::vector<std::pair<std::uint64_t, SoundtrackEnvelopes>> kept;
};

// Loudness that takes `fall` seconds to go, and holds between the waves of a
// low note rather than dipping with each.
inline std::vector<float> fallingFrom(const SoundtrackEnvelope& loudness, double fall) {
    const auto& values = loudness.values;
    const auto hold = static_cast<std::size_t>(std::lround(loudness.rate / 30));
    const auto keeps = static_cast<float>(std::exp(-4.6 / (std::max(.02, fall) * loudness.rate)));
    std::vector<float> made(values.size());
    std::deque<std::size_t> highest; // The most of the last few, and each less one after it.
    float level = 0;
    for (std::size_t index = 0; index < values.size(); ++index) {
        while (!highest.empty() && values[highest.back()] <= values[index]) { highest.pop_back(); }
        highest.push_back(index);
        if (highest.front() + hold < index) { highest.pop_front(); }
        level = std::max(values[highest.front()], level * keeps);
        made[index] = level;
    }
    return made;
}

// Loudness as it was before it was steadied (see Modulation::asBefore).
inline std::vector<float> followedAsBefore(const SoundtrackEnvelope& loudness) {
    auto made = loudness.levels;
    float follower = 0, loudest = 0;
    for (auto& level : made) {
        follower = level > follower ? follower + (level - follower) * .6f : follower * .93f;
        level = follower;
        loudest = std::max(loudest, follower);
    }
    if (loudest > 0) {
        for (auto& level : made) { level /= loudest; }
    }
    return made;
}

// The hits in one part of a sound. The last few are kept: finding them in a
// long song is too slow to do again as their shape is pulled about.
inline std::shared_ptr<const std::vector<sound::Hit>> hitsIn(const std::shared_ptr<const sound::Spectrum>& spectrum, ModulationBand band, double sensitivity) {
    struct Found {
        std::weak_ptr<const sound::Spectrum> from;
        ModulationBand band;
        double sensitivity;
        std::shared_ptr<const std::vector<sound::Hit>> hits;
    };
    static juce::SpinLock guard;
    static std::vector<Found> kept;
    {
        const juce::SpinLock::ScopedLockType lock(guard);
        for (const auto& found : kept) {
            if (found.band == band && found.sensitivity == sensitivity && found.from.lock() == spectrum) { return found.hits; }
        }
    }
    auto hits = std::make_shared<const std::vector<sound::Hit>>(sound::findHits(*spectrum, soundRange(band), sensitivity));
    Found released;
    const juce::SpinLock::ScopedLockType lock(guard);
    if (kept.size() >= 16) {
        released = std::move(kept.front());
        kept.erase(kept.begin());
    }
    kept.push_back({spectrum, band, sensitivity, hits});
    return hits;
}

// What a modulator that follows the soundtrack gives, from what was heard of
// it; null where that wasn't. The last few are kept: working them out for a
// long song is too slow to do again at every edit.
inline std::shared_ptr<const SoundtrackEnvelope> musicEnvelope(const SoundtrackEnvelopes& heard, const Modulation& shape) {
    const auto loud = shape.follows == MusicFollows::loudness;
    const auto& loudness = heard[static_cast<std::size_t>(shape.band)];
    const auto from = loud ? std::shared_ptr<const void>(loudness) : std::shared_ptr<const void>(heard.spectrum);
    if (from == nullptr) { return nullptr; }
    // Only what it depends on.
    Modulation follows;
    follows.band = shape.band;
    follows.follows = shape.follows;
    if (loud) {
        follows.fall = shape.fall;
        follows.asBefore = shape.asBefore;
    } else {
        follows.sensitivity = shape.sensitivity;
        if (shape.follows == MusicFollows::steps) {
            follows.settle = shape.settle;
        } else {
            follows.rise = shape.rise;
            follows.hold = shape.hold;
            follows.fall = shape.fall;
            follows.even = shape.even;
        }
    }
    struct Made {
        std::weak_ptr<const void> from;
        Modulation shape;
        std::shared_ptr<const SoundtrackEnvelope> envelope;
    };
    static juce::SpinLock guard;
    static std::vector<Made> kept;
    {
        const juce::SpinLock::ScopedLockType lock(guard);
        for (const auto& made : kept) {
            if (made.shape == follows && made.from.lock() == from) { return made.envelope; }
        }
    }
    auto envelope = std::make_shared<SoundtrackEnvelope>();
    if (loud) {
        envelope->rate = loudness->rate;
        envelope->values = shape.asBefore ? followedAsBefore(*loudness) : fallingFrom(*loudness, shape.fall);
    } else {
        const auto hits = hitsIn(heard.spectrum, shape.band, shape.sensitivity);
        const auto duration = static_cast<double>(heard.spectrum->frames) / sound::rate;
        envelope->rate = sound::rate;
        envelope->hits.reserve(hits->size());
        for (const auto& hit : *hits) { envelope->hits.push_back(hit.time); }
        envelope->jumps = shape.follows == MusicFollows::steps && shape.settle <= 0;
        envelope->values = shape.follows == MusicFollows::steps ? sound::stepsFrom(*hits, duration, shape.settle) : sound::jumpsFrom(*hits, duration, {shape.rise, shape.hold, shape.fall, shape.even});
    }
    Made released;
    const juce::SpinLock::ScopedLockType lock(guard);
    if (kept.size() >= 16) {
        released = std::move(kept.front());
        kept.erase(kept.begin());
    }
    kept.push_back({from, follows, envelope});
    return envelope;
}

// Everything there is to hear in a soundtrack, for showing it.
inline SoundtrackEnvelopes everythingHeard(const PreparedSoundtrack& soundtrack, double duration, const std::atomic<bool>* cancel = nullptr) {
    SoundtrackEnvelopes heard;
    for (std::size_t band = 0; band < heard.bands.size(); ++band) { heard[band] = Heard::all().loudness(soundtrack, duration, static_cast<ModulationBand>(band), cancel); }
    heard.spectrum = Heard::all().spectrum(soundtrack, duration, cancel);
    return heard;
}
}
