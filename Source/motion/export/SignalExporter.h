#pragma once

#include "../render/BeamRenderer.h"
#include "../render/HiddenLineBaker.h"
#include "../BeamOutput.h"
#include "Stretches.h"
#include "ExportProgress.h"
#include "WavExporter.h"
#include <optional>

namespace motion {
// Synchronous worker export of the beam, as an output mode plays it (XY,
// XYZ or XYRGB), separate from stereo soundtrack audio.
// `baked`: a bake to take frames over from (the editor's), so what is
// already baked isn't baked again. `stretches`: only those, one after
// another (see Stretches), rather than the whole composition.
class SignalExporter {
public:
    static juce::Result write(Project snapshot, const juce::File& destination, double sampleRate, const std::atomic<bool>& cancel, ExportProgress* progress = nullptr, hidden::Reach reach = squareScope(), const hidden::Bake* baked = nullptr, OutputMode mode = OutputMode::xyrgb, const Stretches* stretches = nullptr) try {
        if (progress != nullptr) {
            progress->begin(0);
        }
        if (cancel.load(std::memory_order_relaxed)) {
            return juce::Result::fail("Signal export cancelled.");
        }
        return write(PreparedComposition(snapshot, sampleRate, &cancel, CompositionPurpose::signal, reach), destination, sampleRate, cancel, progress, baked, stretches, mode);
    } catch (...) {
        return juce::Result::fail("Couldn't prepare the beam for export.");
    }

    static juce::Result write(const PreparedComposition& composition, const juce::File& destination, double sampleRate, const std::atomic<bool>& cancel, ExportProgress* progress = nullptr, const hidden::Bake* baked = nullptr, const Stretches* stretches = nullptr, OutputMode mode = OutputMode::xyrgb) {
        if (beamOutputChannels(mode) == 0) { return juce::Result::fail("Choose XY, XYZ or XYRGB to export the beam."); }
        for (const auto& clip : composition.clips) {
            if (clip.liveIdentity != nullptr) { return juce::Result::fail("Record live sources before exporting the signal."); }
        }
        if (composition.preparationError.isNotEmpty()) { return juce::Result::fail(composition.preparationError); }
        // Every frame's hidden lines are removed before it is drawn.
        std::optional<hidden::Baker::Ahead> ahead;
        if (composition.hiddenLines != nullptr) {
            if (baked != nullptr) { composition.hiddenLines->inherit(*baked); }
            auto* worked = progress != nullptr ? &progress->worked : nullptr;
            if (stretches != nullptr) {
                const auto times = stretches->frameTimes(composition.hiddenLines->frameRate());
                if (progress != nullptr) { progress->begin(hidden::Baker::framesAt(*composition.hiddenLines, times).size()); }
                hidden::Baker::bakeFrames(*composition.hiddenLines, sampleRate, times, cancel, worked);
            } else {
                // Less the one at the very end, which nothing is drawn from.
                if (progress != nullptr) { progress->begin(std::max<std::size_t>(composition.hiddenLines->frameCount(), 2) - 1); }
                ahead.emplace(*composition.hiddenLines, sampleRate, cancel, worked);
                ahead->reach(0);
            }
            if (cancel.load()) { return juce::Result::fail("Export cancelled."); }
        }
        const PreparedPointFrames::Waiting waiting;
        BeamRenderer beam;
        const auto sample = [&](double index, double time) {
            // From one stretch to the next, the beam seeks as it would playing.
            if (stretches != nullptr) {
                time = stretches->timeAt(time);
                index = std::round(time * sampleRate);
            } else if (ahead.has_value()) {
                ahead->reach(time);
            }
            const auto point = beam.sample(composition, time, static_cast<std::int64_t>(index), sampleRate, true, 1);
            return beamSample(mode, point.x, point.y, point.r, point.g, point.b);
        };
        const auto duration = stretches != nullptr ? stretches->duration() : composition.duration;
        // A video whose frames can't be had would be left out without a word.
        // Only for those it asks for: one that's damaged or gone past what is
        // drawn, or whose file has moved, may have all of them.
        std::vector<std::pair<const PreparedPointFrames*, std::uint32_t>> videos;
        for (const auto& clip : composition.clips) {
            const auto* frames = clip.source != nullptr ? clip.source->pointFrames() : nullptr;
            if (frames != nullptr && frames->isStreamed()) { videos.push_back({frames, frames->refused()}); }
        }
        const auto problem = [&videos] {
            for (const auto& [frames, before] : videos) {
                if (frames->refused() != before) { return juce::String(frames->failure()); }
            }
            return juce::String();
        };
        auto* written = progress != nullptr ? &progress->written : nullptr;
        const juce::String nonFinite = "The composition produced a non-finite signal sample. Check its transforms and camera animation.";
        switch (beamOutputChannels(mode)) {
            case 2: return WavExporter::write<2>(duration, destination, sampleRate, cancel, written, [&](double index, double time) { const auto all = sample(index, time); return std::array<float, 2> {all[0], all[1]}; }, "Signal", nonFinite, problem);
            case 3: return WavExporter::write<3>(duration, destination, sampleRate, cancel, written, [&](double index, double time) { const auto all = sample(index, time); return std::array<float, 3> {all[0], all[1], all[2]}; }, "Signal", nonFinite, problem);
            default: return WavExporter::write<5>(duration, destination, sampleRate, cancel, written, sample, "Signal", nonFinite, problem);
        }
    }
};
}
