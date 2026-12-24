#pragma once

#include "../model/PreparedAudio.h"
#include "../model/CompositionExpansion.h"
#include "../model/PropertySpecs.h"
#include "../model/Modulation.h"
#include "ClipBlends.h"
#include <atomic>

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

    template <typename ProjectType>
    explicit PreparedSoundtrack(const ProjectType& project, const std::atomic<bool>* cancel = nullptr) {
        // A concrete stages type and a plain loop: clang 18 (Ubuntu 24.04's
        // default compiler) crashes instantiating this generic visitor when it
        // takes generic stages or nests a lambda.
        const auto expanded = expandComposition(project, [&](const auto&, const std::vector<CompositionStage>& stages) {
            const auto& leaf = stages.back();
            if (leaf.track->kind != TrackKind::audio) { return; }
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
        }, cancel);
        preparationError = expanded.error;
        if (!expanded) { clips.clear(); }
    }

    std::string preparationError;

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
            follower[band] = level > follower[band] ? follower[band] + (level - follower[band]) * .6f : follower[band] * .93f;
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
}
