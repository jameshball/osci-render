#pragma once

#include "../model/BakeSettings.h"
#include "../model/Cancellation.h"
#include <osci_scripting/osci_scripting.h>
#include <atomic>
#include <numbers>
#include <functional>

namespace motion {

// Worker-only: one fresh VM advances serially through every source sample.
// Each visual frame is one oscillator cycle. The immutable result can then be
// sought in any order without executing Lua on the audio or message thread.
class LuaBaker {
public:
    // sliders(frameSeconds, values[26]) supplies slider_a..slider_z per frame
    // (content seconds from the start of the bake); absent, sliders stay 0.
    using Sliders = std::function<void(double, double*)>;
    static PreparedPointFrames::Result bake(const juce::String& name, const juce::String& script, const BakeSettings& settings,
            const std::atomic<bool>* cancel = nullptr, std::atomic<double>* progress = nullptr, const Sliders& sliders = {}) {
        if (progress != nullptr) { progress->store(0); }
        const auto error = settings.validate();
        if (!error.empty()) { return {nullptr, error}; }
        if (cancelled(cancel)) { return {nullptr, "Bake cancelled."}; }
        try {
            juce::String scriptError;
            // The first error, with its line so the editor can mark it.
            LuaParser parser(name, script, [&](int line, juce::String, juce::String message) {
                if (scriptError.isEmpty() && message.isNotEmpty()) { scriptError = line > 0 ? "Line " + juce::String(line) + ": " + message : message; }
            });
            LuaParser::OfflinePolicy policy;
            policy.randomSeed = settings.seed;
            policy.cancelled = cancel;
            const auto configured = parser.setOfflinePolicy(policy);
            if (configured.failed()) { return {nullptr, configured.getErrorMessage().toStdString()}; }
            LuaState state;
            LuaVariables vars;
            vars.sampleRate = settings.frameRate * static_cast<double>(settings.pointsPerFrame);
            vars.frequency = settings.frameRate;
            vars.bpm = settings.bpm;
            vars.isPlaying = true;
            vars.noteOn = true;
            vars.envelopeStage = 4;
            const auto frames = settings.frameCount();
            const auto total = static_cast<std::size_t>(frames) * settings.pointsPerFrame;
            std::vector<PointSample> samples(total);
            for (std::size_t index = 0; index < total; ++index) {
                if ((index & 255) == 0) {
                    if (cancelled(cancel)) { return {nullptr, "Bake cancelled."}; }
                    if (progress != nullptr) { progress->store(PreparedPointFrames::madeShare * static_cast<double>(index) / static_cast<double>(total)); }
                }
                vars.step = static_cast<double>(index) + 1;
                vars.phase = 2 * std::numbers::pi * static_cast<double>(index % settings.pointsPerFrame) / static_cast<double>(settings.pointsPerFrame);
                vars.cycle = static_cast<double>(index / settings.pointsPerFrame) + 1;
                if (sliders && index % settings.pointsPerFrame == 0) { sliders(static_cast<double>(index / settings.pointsPerFrame) / settings.frameRate, vars.sliders); }
                vars.playTime = static_cast<double>(index) / vars.sampleRate;
                vars.playTimeBeats = vars.playTime * settings.bpm / 60;
                const auto result = parser.run(state, vars);
                if (scriptError.isNotEmpty()) { return {nullptr, explained(scriptError, index, settings, policy.instructionBudget).toStdString()}; }
                if (result.count != 2 && result.count != 3 && result.count != 6) {
                    return {nullptr, "Lua must return two (XY), three (XYZ), or six (XYZRGB) numbers."};
                }
                auto& point = samples[index];
                point = {result.values[0], result.values[1], result.count >= 3 ? result.values[2] : 0,
                    result.count == 6 ? result.values[3] : -1, result.count == 6 ? result.values[4] : -1, result.count == 6 ? result.values[5] : -1};
                if (!point.hasFinitePosition() || !PreparedPointFrames::validColour(point)) {
                    return {nullptr, "Lua returned invalid coordinates or RGB outside [0,1] (or all -1 for inherited color) at sample " + std::to_string(index + 1) + "."};
                }
            }
            if (cancelled(cancel)) { return {nullptr, "Bake cancelled."}; }
            auto result = PreparedPointFrames::create(settings.frameRate, frames, settings.pointsPerFrame, std::move(samples));
            if (result && progress != nullptr) { progress->store(PreparedPointFrames::madeShare); }
            return result;
        } catch (const std::bad_alloc&) {
            return {nullptr, "Not enough memory to bake this source."};
        } catch (const std::exception& error) {
            return {nullptr, error.what()};
        }
    }

private:
    // A script's error, with what isn't clear from it: that a name it uses is
    // one the app sets, or how far it got before it took too long.
    static juce::String explained(const juce::String& error, std::size_t point, const BakeSettings& settings, std::uint64_t allowed) {
        for (const auto* name : {"step", "phase", "frequency", "sample_rate", "cycle_count", "bpm", "play_time", "play_time_beats", "is_playing", "time_sig_num", "time_sig_den",
                 "midi_note", "velocity", "voice_index", "note_on", "envelope", "envelope_stage", "ext_x", "ext_y"}) {
            const auto used = "global '" + juce::String(name) + "'";
            if (error.contains(used + " (a number value)") || error.contains(used + " (a boolean value)")) {
                return error + ". osci-motion sets \"" + name + "\" itself, before every point: give yours another name, or make it local.";
            }
        }
        if (error.contains("The script took too long")) {
            const auto where = "point " + juce::String(static_cast<juce::int64>(point % settings.pointsPerFrame + 1)) + " of frame " + juce::String(static_cast<juce::int64>(point / settings.pointsPerFrame + 1));
            return error.upToFirstOccurrenceOf("The script took too long", false, false) + "The script took too long at " + where + ". It runs once for each point, and may take " + juce::String(static_cast<juce::int64>(allowed / 1000))
                + ",000 steps each time. Check for a loop that never ends, or spread what it works out over more points.";
        }
        return error;
    }
};
}
