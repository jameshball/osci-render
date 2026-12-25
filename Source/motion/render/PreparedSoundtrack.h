#pragma once

#include "../model/PreparedAudio.h"
#include "../model/CompositionExpansion.h"
#include "../model/PropertySpecs.h"
#include "../model/Cancellation.h"
#include "../model/Modulation.h"
#include "../model/SoundHits.h"
#include "ClipBlends.h"
#include <atomic>
#include <bit>
#include <deque>

namespace motion {
// Built with each prepared composition, off the audio thread. Sampling owns no
// temporary shared pointers and performs no allocation or mutable playback work.
class PreparedSoundtrack {
public:
    static constexpr const PropertySpec& gainSpec = audioPropertySpecs[0];
    static constexpr const PropertySpec& panSpec = audioPropertySpecs[1];
    static_assert(gainSpec.id == "gain" && panSpec.id == "pan");
    // Gain is in dB, as a mixer's fader: its keys, curve and modulation add
    // in dB. Its floor is silence.
    static double decibelsToGain(double decibels) { return decibels <= gainSpec.minimum ? 0.0 : std::pow(10.0, decibels / 20.0); }

    // `only`: one audio track by itself, muted or not, rather than all that plays.
    template <typename ProjectType>
    explicit PreparedSoundtrack(const ProjectType& project, const std::atomic<bool>* cancel = nullptr, Id only = 0) {
        // A concrete stages type and a plain loop: clang 18 (Ubuntu 24.04's
        // default compiler) crashes instantiating this generic visitor when it
        // takes generic stages or nests a lambda.
        const auto expanded = expandComposition(project, [&](const auto&, const std::vector<CompositionStage>& stages) {
            const auto& leaf = stages.back();
            if (leaf.track->kind != TrackKind::audio || (only != 0 && leaf.track->id != only)) { return; }
            // Generic over the project type, so not findAsset.
            const typename decltype(project.assets)::value_type* found = nullptr;
            for (const auto& candidate : project.assets) {
                if (candidate != nullptr && candidate->id == leaf.clip->asset) {
                    found = &candidate;
                    break;
                }
            }
            if (found == nullptr || (*found)->audio == nullptr) { return; }
            const auto& asset = *found;
            ClipSource source {leaf.clipClock, asset->audio, {}, {}};
            // Overlapping clips crossfade, at every placement holding it.
            for (const auto& blend : stageBlends(stages)) { source.fades.push_back(blend.edge); }
            for (const auto& stage : stages) {
                const auto gain = stage.clip->properties.find(gainSpec.id);
                const auto pan = stage.clip->properties.find(panSpec.id);
                source.mix.push_back({stage.clipClock,
                    gain == stage.clip->properties.end() ? Curve(gainSpec.defaultValue) : gain->second,
                    pan == stage.clip->properties.end() ? Curve(panSpec.defaultValue) : pan->second});
            }
            clips.push_back(std::move(source));
        }, cancel, only);
        preparationError = expanded.error;
        if (!expanded) { clips.clear(); }
    }

    std::string preparationError;

    // The same for two that sound the same: which sounds, when, and how loud,
    // so what was heard in one needn't be heard again in the next.
    std::uint64_t fingerprint() const {
        std::uint64_t result = 14695981039346656037ull;
        const auto add = [&result](auto... values) {
            for (const auto value : {static_cast<double>(values)...}) {
                result = (result ^ std::bit_cast<std::uint64_t>(value == 0 ? 0.0 : value)) * 1099511628211ull;
                result ^= result >> 29;
            }
        };
        const auto addClock = [&add](const ClipTiming& clock) {
            add(clock.start, clock.end(), clock.offset, clock.rate);
            if (!clock.warp.has_value()) { return; }
            // In beats: as it falls all the way along, whatever the tempo does.
            add(clock.warp->inputOffset, clock.warp->inputScale, clock.warp->startBeat, clock.warp->secondsPerBeat);
            for (int step = 0; step <= 256; ++step) { add(clock.localTime(clock.start + clock.duration() * step / 256)); }
        };
        const auto addCurve = [&add](const Curve& curve) {
            add(curve.base, curve.keyframes().size());
            for (const auto& key : curve.keyframes()) { add(key.time, key.value, static_cast<int>(key.interpolation), key.incomingSlope, key.outgoingSlope, key.incomingInfluence, key.outgoingInfluence, key.wobble, key.settle, key.height); }
        };
        for (const auto& clip : clips) {
            addClock(clip.clock);
            add(clip.audio->serial(), clip.mix.size(), clip.fades.size());
            for (const auto& stage : clip.mix) {
                addClock(stage.clock);
                addCurve(stage.gain);
                addCurve(stage.pan);
            }
            for (const auto& fade : clip.fades) { add(fade.start, fade.end, fade.in ? 1 : 0); }
        }
        return result;
    }
    bool silent() const { return clips.empty(); }

    PreparedAudio::Stereo sample(double projectTime) const {
        if (!std::isfinite(projectTime)) {
            return {};
        }
        double left = 0, right = 0;
        for (const auto& clip : clips) {
            if (projectTime < clip.clock.start || projectTime >= clip.clock.end()) {
                continue;
            }
            const auto local = clip.clock.localTime(projectTime);
            if (!std::isfinite(local)) {
                continue;
            }
            double leftGain = 1, rightGain = 1;
            for (const auto& stage : clip.mix) {
                const auto stageTime = stage.clock.localTime(projectTime);
                const auto gainValue = stage.gain.evaluate(stageTime);
                const auto panValue = stage.pan.evaluate(stageTime);
                if (!std::isfinite(gainValue) || !std::isfinite(panValue)) { leftGain = rightGain = 0; break; }
                const auto gain = decibelsToGain(gainSpec.clamp(gainValue));
                const auto pan = panSpec.clamp(panValue);
                leftGain *= gain * (pan > 0 ? 1.0 - pan : 1.0);
                rightGain *= gain * (pan < 0 ? 1.0 + pan : 1.0);
            }
            for (const auto& fade : clip.fades) {
                const auto gain = fade.loudness(projectTime);
                leftGain *= gain;
                rightGain *= gain;
            }
            const auto value = clip.audio->sample(local);
            left += value.left * leftGain;
            right += value.right * rightGain;
        }
        return { finiteFloat(left), finiteFloat(right) };
    }

private:
    static float finiteFloat(double value) {
        constexpr auto limit = static_cast<double>(std::numeric_limits<float>::max());
        return std::isfinite(value) ? static_cast<float>(std::clamp(value, -limit, limit)) : 0.0f;
    }
    struct MixStage {
        ClipTiming clock;
        Curve gain, pan;
    };
    struct ClipSource {
        ClipTiming clock;
        std::shared_ptr<const PreparedAudio> audio;
        std::vector<MixStage> mix;
        std::vector<BlendEdge> fades;
    };
    std::vector<ClipSource> clips;
};

// The soundtrack's loudness in the bass, mids and highs, on the 240 Hz grid
// and with the follower of its overall loudness. The mix is read at 24 kHz
// and split by second-order filters (bass below 150 Hz, mids 300 Hz to
// 2.5 kHz, highs above 5 kHz); a band's level is its RMS over the last 25 ms,
// which steadies a bass note's cycles, normalised to the band's own loudest
// moment so a quiet band still moves. One pass makes all three; `sample`
// gives the mix at a project time. All null if cancelled.
template <typename Sampler>
SoundtrackEnvelopes soundtrackBandEnvelopes(double duration, const Sampler& sample, const std::atomic<bool>* cancel = nullptr) {
    struct Biquad {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        static Biquad make(double frequency, double rate, bool high) {
            const auto omega = 2 * std::numbers::pi * frequency / rate;
            // Butterworth: Q is 1/sqrt(2), so alpha = sin / (2Q) = sin / sqrt(2).
            const auto cosine = std::cos(omega), alpha = std::sin(omega) / std::numbers::sqrt2;
            const auto a0 = 1 + alpha;
            Biquad filter;
            filter.b0 = (high ? 1 + cosine : 1 - cosine) / 2 / a0;
            filter.b1 = (high ? -(1 + cosine) : 1 - cosine) / a0;
            filter.b2 = filter.b0;
            filter.a1 = -2 * cosine / a0;
            filter.a2 = (1 - alpha) / a0;
            return filter;
        }
        double process(double input) {
            const auto output = b0 * input + z1;
            z1 = b1 * input - a1 * output + z2;
            z2 = b2 * input - a2 * output;
            return output;
        }
    };
    constexpr double rate = 240, analysisRate = 24000;
    constexpr int perBin = static_cast<int>(analysisRate / rate), windowBins = 6;
    constexpr std::size_t bandCount = 3;
    std::array<std::array<Biquad, 2>, bandCount> filters {{
        {Biquad::make(150, analysisRate, false), Biquad::make(150, analysisRate, false)},
        {Biquad::make(300, analysisRate, true), Biquad::make(2500, analysisRate, false)},
        {Biquad::make(5000, analysisRate, true), Biquad::make(5000, analysisRate, true)}}};
    std::array<std::shared_ptr<SoundtrackEnvelope>, bandCount> envelopes;
    const auto bins = static_cast<std::size_t>(std::ceil(std::max(0.0, duration) * rate)) + 2;
    for (auto& envelope : envelopes) {
        envelope = std::make_shared<SoundtrackEnvelope>();
        envelope->rate = rate;
        envelope->values.assign(bins, 0.0f);
    }
    std::array<std::array<double, windowBins>, bandCount> recent {};
    std::array<float, bandCount> follower {}, loudest {};
    for (std::size_t bin = 0; bin < bins; ++bin) {
        if ((bin & 1023) == 0 && cancel != nullptr && cancel->load(std::memory_order_relaxed)) { return {}; }
        std::array<double, bandCount> energy {};
        for (int step = 0; step < perBin; ++step) {
            const auto mix = sample((static_cast<double>(bin) * perBin + step) / analysisRate);
            const auto mono = (static_cast<double>(mix.left) + static_cast<double>(mix.right)) / 2;
            for (std::size_t band = 0; band < bandCount; ++band) {
                const auto filtered = filters[band][1].process(filters[band][0].process(mono));
                energy[band] += filtered * filtered;
            }
        }
        for (std::size_t band = 0; band < bandCount; ++band) {
            recent[band][bin % windowBins] = energy[band];
            double total = 0;
            for (const auto value : recent[band]) { total += value; }
            const auto level = static_cast<float>(std::sqrt(total / (perBin * windowBins)));
            follower[band] = level > follower[band] ? follower[band] + (level - follower[band]) * .6f : level;
            envelopes[band]->values[bin] = follower[band];
            loudest[band] = std::max(loudest[band], follower[band]);
        }
    }
    SoundtrackEnvelopes result;
    for (std::size_t band = 0; band < bandCount; ++band) {
        if (loudest[band] > 0) {
            for (auto& value : envelopes[band]->values) { value /= loudest[band]; }
        }
        result[band + 1] = std::move(envelopes[band]);
    }
    return result;
}

// The soundtrack's overall loudness on the 240 Hz grid: its peaks, beside its
// own loudest moment. Null if cancelled.
template <typename Sampler>
std::shared_ptr<const SoundtrackEnvelope> soundtrackLoudness(double duration, const Sampler& sample, const std::atomic<bool>* cancel = nullptr) {
    auto envelope = std::make_shared<SoundtrackEnvelope>();
    const auto bins = static_cast<std::size_t>(std::ceil(std::max(0.0, duration) * envelope->rate)) + 2;
    envelope->values.assign(bins, 0.0f);
    constexpr int probes = 24;
    float follower = 0, loudest = 0;
    for (std::size_t bin = 0; bin < bins; ++bin) {
        if ((bin & 1023) == 0 && cancelled(cancel)) { return nullptr; }
        float peak = 0;
        for (int probe = 0; probe < probes; ++probe) {
            const auto at = sample((static_cast<double>(bin) + probe / static_cast<double>(probes)) / envelope->rate);
            peak = std::max({peak, std::abs(static_cast<float>(at.left)), std::abs(static_cast<float>(at.right))});
        }
        follower = peak > follower ? follower + (peak - follower) * .6f : peak;
        envelope->values[bin] = follower;
        loudest = std::max(loudest, follower);
    }
    if (loudest > 0) {
        for (auto& value : envelope->values) { value /= loudest; }
    }
    return envelope;
}

// The part of the sound each band is, for hits: as loudness hears them.
inline sound::Range soundRange(ModulationBand band) {
    switch (band) {
        case ModulationBand::bass: return {30, 150};
        case ModulationBand::mids: return {300, 2500};
        case ModulationBand::highs: return {5000, 9700};
        case ModulationBand::all: break;
    }
    return {30, 9700};
}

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

// What a modulator that follows the soundtrack gives, from what was heard of
// it; null where that wasn't. The last few are kept: working them out for a
// long song is too slow to do again at every edit.
inline std::shared_ptr<const SoundtrackEnvelope> musicEnvelope(const SoundtrackEnvelopes& heard, const Modulation& shape) {
    const auto loud = shape.follows == MusicFollows::loudness;
    const auto& loudness = heard[static_cast<std::size_t>(shape.band)];
    const auto from = loud ? std::shared_ptr<const void>(loudness) : std::shared_ptr<const void>(heard.spectrum);
    if (from == nullptr) { return nullptr; }
    struct Made {
        std::weak_ptr<const void> from;
        ModulationBand band;
        MusicFollows follows;
        double sensitivity, fall;
        std::shared_ptr<const SoundtrackEnvelope> envelope;
    };
    static juce::SpinLock guard;
    static std::vector<Made> kept;
    {
        const juce::SpinLock::ScopedLockType lock(guard);
        for (const auto& made : kept) {
            if (made.band == shape.band && made.follows == shape.follows && made.sensitivity == shape.sensitivity && made.fall == shape.fall && made.from.lock() == from) { return made.envelope; }
        }
    }
    auto envelope = std::make_shared<SoundtrackEnvelope>();
    if (loud) {
        envelope->rate = loudness->rate;
        envelope->values = fallingFrom(*loudness, shape.fall);
    } else {
        const auto hits = sound::findHits(*heard.spectrum, soundRange(shape.band), shape.sensitivity);
        const auto duration = static_cast<double>(heard.spectrum->frames) / sound::rate;
        envelope->rate = sound::rate;
        envelope->hits.reserve(hits.size());
        for (const auto& hit : hits) { envelope->hits.push_back(hit.time); }
        envelope->values = shape.follows == MusicFollows::steps ? sound::stepsFrom(hits, duration) : sound::jumpsFrom(hits, duration, shape.fall);
    }
    Made released;
    const juce::SpinLock::ScopedLockType lock(guard);
    if (kept.size() >= 16) {
        released = std::move(kept.front());
        kept.erase(kept.begin());
    }
    kept.push_back({from, shape.band, shape.follows, shape.sensitivity, shape.fall, envelope});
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
