#pragma once

#include <JuceHeader.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace motion {

// What the audio interface plays: the project's audio, or the beam itself to
// drive a real oscilloscope. X and Y alone; X, Y and the beam's brightness
// for a scope's Z input (inverted for one that blanks on a positive
// voltage); or X, Y and its red, green and blue.
enum class OutputMode { soundtrack, xy, xyrgb, xyz, xyzInverted };

// How many output channels the mode plays the beam on; none for audio.
inline int beamOutputChannels(OutputMode mode) {
    switch (mode) {
        case OutputMode::xy: return 2;
        case OutputMode::xyz:
        case OutputMode::xyzInverted: return 3;
        case OutputMode::xyrgb: return 5;
        case OutputMode::soundtrack: break;
    }
    return 0;
}

// The beam's brightness at a Z input: its brightest colour, from 0 (dark)
// to 1 (fully lit), or the other way round when inverted.
inline float zBrightness(float r, float g, float b, bool inverted) {
    const auto brightest = std::max({r, g, b});
    const auto bright = std::isfinite(brightest) ? std::clamp(brightest, 0.0f, 1.0f) : 0.0f;
    return inverted ? 1.0f - bright : bright;
}

// One sample of the beam (x, y and its colour) on the mode's channels: the
// first beamOutputChannels(mode) of these.
inline std::array<float, 5> beamSample(OutputMode mode, float x, float y, float r, float g, float b) {
    if (mode == OutputMode::xyz || mode == OutputMode::xyzInverted) {
        return {x, y, zBrightness(r, g, b, mode == OutputMode::xyzInverted), 0, 0};
    }
    return {x, y, r, g, b};
}

// What a scope or laser is driven by, each on an output of its own: the
// beam's position, its brightness, or its colours.
enum class BeamSignal { x, y, z, r, g, b };
inline constexpr std::size_t beamSignalCount = 6;
inline constexpr std::size_t indexOf(BeamSignal signal) { return static_cast<std::size_t>(signal); }
inline bool isBrightness(BeamSignal signal) { return signal != BeamSignal::x && signal != BeamSignal::y; }

// The signals a form plays, in order; none for audio.
inline std::span<const BeamSignal> beamSignals(OutputMode mode) {
    static constexpr std::array<BeamSignal, 3> withBrightness {BeamSignal::x, BeamSignal::y, BeamSignal::z};
    static constexpr std::array<BeamSignal, 5> withColour {BeamSignal::x, BeamSignal::y, BeamSignal::r, BeamSignal::g, BeamSignal::b};
    switch (mode) {
        case OutputMode::xy: return std::span<const BeamSignal>(withBrightness).first(2);
        case OutputMode::xyz:
        case OutputMode::xyzInverted: return withBrightness;
        case OutputMode::xyrgb: return withColour;
        case OutputMode::soundtrack: break;
    }
    return {};
}

// Where the project plays on the audio interface: its audio tracks on a pair
// of outputs, each of the scope's signals on any output, both, either or
// neither. Outputs count from 0 (the interface's output 1).
struct OutputRouting {
    static constexpr int off = -1;
    // The furthest brightness can be moved from X and Y, in microseconds.
    static constexpr int longestDelay = 500;
    // As many outputs as the packed word has room for.
    static constexpr int mostOutputs = 31;

    // The first of the audio's two outputs, or off.
    int sound = 0;
    // The scope signal's form (soundtrack: none). An inverted Z is Z, flipped.
    OutputMode beam = OutputMode::soundtrack;
    // Each signal's output, by BeamSignal. One the form leaves out keeps the
    // output it had, for when it is wanted again.
    std::array<int, beamSignalCount> outputs {off, off, off, off, off, off};
    // Turned over at the output: X or Y mirrored, or brightness inverted for
    // a display that goes dark on a positive voltage. The picture itself, the
    // Preview and exports stay as made.
    std::array<bool, beamSignalCount> flipped {};
    // How much later than X and Y the brightness plays, in microseconds;
    // below 0, earlier (X and Y are held back). Lines up a display whose
    // brightness input is out of step with its position.
    int brightnessDelay = 0;
    // Whether the scope rests dark while the timeline is paused, rather than
    // going on drawing the picture at the playhead.
    bool silentWhenPaused = false;

    // The beam on neighbouring outputs, X first.
    static OutputRouting inOrder(int sound, OutputMode beam, int first) {
        OutputRouting routing;
        routing.sound = sound;
        routing.beam = beam;
        for (const auto signal : beamSignals(beam)) { routing.outputs[indexOf(signal)] = first++; }
        return routing;
    }

    bool soundOn() const { return sound >= 0; }
    bool beamOn() const { return beamChannels() > 0; }
    // Whether the beam's outputs carry it now, rather than rest dark.
    bool beamHeard(bool muted, bool playing) const { return beamOn() && !muted && (playing || !silentWhenPaused); }
    int beamChannels() const { return beamOutputChannels(beam); }
    int outputOf(BeamSignal signal) const { return outputs[indexOf(signal)]; }
    bool soundUses(int output) const { return soundOn() && (output == sound || output == sound + 1); }
    // The outputs it needs open: up to the last it uses.
    int channels() const {
        auto needed = soundOn() ? sound + 2 : 0;
        for (const auto signal : beamSignals(beam)) { needed = std::max(needed, outputOf(signal) + 1); }
        return needed;
    }
    bool overlaps() const {
        const auto signals = beamSignals(beam);
        return std::any_of(signals.begin(), signals.end(), [this](BeamSignal signal) { return soundUses(outputOf(signal)); });
    }
    // Whether every signal has an output of its own among this many.
    bool beamFits(int available) const {
        std::uint32_t taken = 0;
        for (const auto signal : beamSignals(beam)) {
            const auto output = outputOf(signal);
            if (output < 0 || output >= std::min(available, mostOutputs) || (taken & (1u << output)) != 0) { return false; }
            taken |= 1u << output;
        }
        return true;
    }
    bool fits(int available) const { return !overlaps() && (!soundOn() || sound + 2 <= available) && beamFits(available); }
    bool operator==(const OutputRouting&) const = default;

    // One word, for the audio thread and to save.
    std::uint64_t pack() const {
        std::uint64_t word = 0;
        int at = 0;
        const auto put = [&](int value, int bits) {
            word |= static_cast<std::uint64_t>(value) << at;
            at += bits;
        };
        put(sound + 1, 5);
        put(static_cast<int>(beam), 3);
        for (const auto output : outputs) { put(output + 1, 5); }
        for (const auto turned : flipped) { put(turned ? 1 : 0, 1); }
        put(std::clamp(brightnessDelay, -longestDelay, longestDelay) + longestDelay, 10);
        put(silentWhenPaused ? 1 : 0, 1);
        return word;
    }
    static OutputRouting unpack(std::uint64_t word) {
        const auto take = [&](int bits) {
            const auto value = static_cast<int>(word & ((1u << bits) - 1u));
            word >>= bits;
            return value;
        };
        OutputRouting routing;
        routing.sound = take(5) - 1;
        const auto form = take(3);
        routing.beam = form < static_cast<int>(OutputMode::xyzInverted) ? static_cast<OutputMode>(form) : OutputMode::soundtrack;
        for (auto& output : routing.outputs) { output = take(5) - 1; }
        for (auto& turned : routing.flipped) { turned = take(1) != 0; }
        routing.brightnessDelay = std::min(take(10) - longestDelay, longestDelay);
        routing.silentWhenPaused = take(1) != 0;
        return routing;
    }
    // A routing saved when the beam only played on neighbouring outputs: its sound, form and first output a byte each, then flips of
    // the outputs (after X and Y were swapped). None when it holds none.
    static std::optional<OutputRouting> fromOldWord(std::uint32_t word) {
        const auto form = (word >> 8) & 0xffu;
        if (word == 0 || form > static_cast<std::uint32_t>(OutputMode::xyzInverted)) { return std::nullopt; }
        const auto mode = static_cast<OutputMode>(form);
        const auto inverted = mode == OutputMode::xyzInverted;
        auto routing = inOrder(static_cast<int>(word & 0xffu) - 1, inverted ? OutputMode::xyz : mode, static_cast<int>((word >> 16) & 0xffu) - 1);
        const auto flags = word >> 24;
        routing.flipped[0] = (flags & 1u) != 0;
        routing.flipped[1] = (flags & 2u) != 0;
        routing.flipped[2] = inverted;
        if ((flags & 4u) != 0) {
            std::swap(routing.outputs[0], routing.outputs[1]);
            std::swap(routing.flipped[0], routing.flipped[1]);
        }
        return routing;
    }
    // The same routing by the interface's own numbers, from one that counted
    // only the outputs turned on (`active`, a bit each).
    OutputRouting onActive(const juce::BigInteger& active) const {
        const auto actual = [&](int position) {
            auto bit = active.findNextSetBit(0);
            for (int skipped = 0; skipped < position && bit >= 0; ++skipped) { bit = active.findNextSetBit(bit + 1); }
            return position < 0 || bit >= mostOutputs ? off : bit;
        };
        auto routing = *this;
        if (soundOn()) {
            const auto left = actual(sound);
            routing.sound = left < 0 ? off : left - left % 2;
        }
        for (auto& output : routing.outputs) { output = actual(output); }
        return routing;
    }
};

// Gives each of the form's signals an output: the one it has, where that is
// free, else the first that is. `clear`: free of the audio tracks too. False,
// changing nothing, when there aren't enough.
inline bool placeBeam(OutputRouting& routing, int available, bool clear) {
    auto placed = routing;
    std::uint32_t taken = 0;
    const auto isFree = [&](int output) { return output >= 0 && output < std::min(available, OutputRouting::mostOutputs) && (taken & (1u << output)) == 0 && !(clear && routing.soundUses(output)); };
    const auto signals = beamSignals(routing.beam);
    for (const auto signal : signals) {
        auto& output = placed.outputs[indexOf(signal)];
        if (isFree(output)) {
            taken |= 1u << output;
        } else {
            output = OutputRouting::off;
        }
    }
    for (const auto signal : signals) {
        auto& output = placed.outputs[indexOf(signal)];
        for (int candidate = 0; output < 0 && candidate < available; ++candidate) { if (isFree(candidate)) { output = candidate; } }
        if (output < 0) { return false; }
        taken |= 1u << output;
    }
    routing = placed;
    return true;
}

// The audio tracks on the first pair of outputs clear of the scope's, or off.
inline void placeSound(OutputRouting& routing, int available) {
    for (routing.sound = 0; routing.sound + 2 <= available; routing.sound += 2) { if (!routing.overlaps()) { return; } }
    routing.sound = OutputRouting::off;
}

// The scope signal in another form. Its signals keep their outputs, new ones
// take free ones, and the audio tracks make room if they must.
inline OutputRouting withForm(OutputRouting routing, OutputMode form, int available) {
    if (beamOutputChannels(form) > available) { return routing; }
    routing.beam = form;
    if (!placeBeam(routing, available, true)) { placeBeam(routing, available, false); }
    if (routing.overlaps()) { placeSound(routing, available); }
    return routing;
}

// A signal on another output: one there already takes its place, and audio
// tracks there make room.
inline OutputRouting withOutput(OutputRouting routing, BeamSignal signal, int output, int available) {
    for (const auto other : beamSignals(routing.beam)) {
        if (other != signal && routing.outputOf(other) == output) { routing.outputs[indexOf(other)] = routing.outputOf(signal); }
    }
    routing.outputs[indexOf(signal)] = output;
    if (routing.overlaps()) { placeSound(routing, available); }
    return routing;
}

// The audio tracks on another pair, or off. Signals there move to free
// outputs; short of those the scope plays X and Y alone, or stops.
inline OutputRouting withSound(OutputRouting routing, int first, int available) {
    routing.sound = first;
    if (!routing.overlaps()) { return routing; }
    if (placeBeam(routing, available, true)) { return routing; }
    routing.beam = OutputMode::xy;
    if (!placeBeam(routing, available, true)) { routing.beam = OutputMode::soundtrack; }
    return routing;
}

// The nearest routing a device with this many outputs can play: what fits
// stays as it was; signals without an output move to free ones, the audio
// tracks giving way if they must; a form too wide plays X and Y alone.
inline OutputRouting fitRouting(OutputRouting routing, int available) {
    if (routing.fits(available)) { return routing; }
    const auto homeless = routing.soundOn() && routing.sound + 2 > available;
    if (homeless) { routing.sound = OutputRouting::off; }
    if (routing.beamChannels() > available) { routing.beam = available >= 2 ? OutputMode::xy : OutputMode::soundtrack; }
    if (!placeBeam(routing, available, true)) { placeBeam(routing, available, false); }
    if (homeless || routing.overlaps()) { placeSound(routing, available); }
    return routing;
}

// Holds the scope's signals back by up to longestDelay, each by its own
// amount, finer than a sample. Works at the project's rate, before the
// device's, where a sample can be longer than the delay. Allocates only in
// prepare.
class BeamDelay {
public:
    void prepare(double sampleRate) {
        perMicrosecond = std::isfinite(sampleRate) && sampleRate > 0 ? sampleRate * 1.0e-6 : 0.0;
        size = juce::nextPowerOfTwo(static_cast<int>(std::ceil(perMicrosecond * OutputRouting::longestDelay)) + 2);
        held.assign(beamSignalCount * static_cast<std::size_t>(size), 0.0f);
        written = 0;
    }
    // Forgets what it holds: still and dark.
    void clear() { std::fill(held.begin(), held.end(), 0.0f); }
    double samples(int microseconds) const { return std::max(0, microseconds) * perMicrosecond; }
    // The signal's value `lag` samples ago, given its next: the block's `index`th.
    float next(BeamSignal signal, int index, float value, double lag) {
        if (held.empty()) { return value; }
        auto* line = held.data() + indexOf(signal) * static_cast<std::size_t>(size);
        const auto at = written + index;
        line[at & (size - 1)] = value;
        if (lag <= 0) { return value; }
        const auto whole = std::min(static_cast<int>(lag), size - 2);
        const auto newer = line[(at - whole) & (size - 1)], older = line[(at - whole - 1) & (size - 1)];
        return newer + (older - newer) * static_cast<float>(lag - whole);
    }
    void advance(int count) { written = (written + count) & (size - 1); }

private:
    std::vector<float> held;
    int size = 0, written = 0;
    double perMicrosecond = 0;
};

// Plays the beam's signal (x, y, z, r, g, b channels) on the routing's
// outputs, turned over and held back as it says. False, leaving the outputs
// as they were, with no scope signal or too few outputs for it.
inline bool routeBeam(const OutputRouting& routing, const juce::AudioBuffer<float>& signal, juce::AudioBuffer<float>& output, int count, BeamDelay* delay = nullptr) {
    if (!routing.beamOn() || !routing.beamFits(output.getNumChannels()) || signal.getNumChannels() < 6) { return false; }
    const auto* r = signal.getReadPointer(3);
    const auto* g = signal.getReadPointer(4);
    const auto* b = signal.getReadPointer(5);
    for (const auto part : beamSignals(routing.beam)) {
        // Z is the beam's brightness; the signal's own z is its depth.
        const auto* source = signal.getReadPointer(static_cast<int>(indexOf(part)));
        auto* out = output.getWritePointer(routing.outputOf(part));
        const auto brightness = isBrightness(part), turned = routing.flipped[indexOf(part)];
        const auto lag = delay != nullptr ? delay->samples(brightness ? routing.brightnessDelay : -routing.brightnessDelay) : 0.0;
        for (int i = 0; i < count; ++i) {
            auto value = part == BeamSignal::z ? zBrightness(r[i], g[i], b[i], false) : source[i];
            if (delay != nullptr) { value = delay->next(part, i, value, lag); }
            out[i] = !turned ? value : brightness ? zBrightness(value, value, value, true) : -value;
        }
    }
    if (delay != nullptr) { delay->advance(count); }
    return true;
}

// Keeps the brightness on its outputs (Z, or red, green and blue) from dark
// to full. Brought down to a slower device, a step in it rings past both:
// light that can't be, flashing at a scope's Z input or a laser.
inline void clampBrightness(const OutputRouting& routing, juce::AudioBuffer<float>& output, int count) {
    for (const auto signal : beamSignals(routing.beam)) {
        const auto channel = routing.outputOf(signal);
        if (!isBrightness(signal) || channel < 0 || channel >= output.getNumChannels()) { continue; }
        juce::FloatVectorOperations::clip(output.getWritePointer(channel), output.getReadPointer(channel), 0.0f, 1.0f, count);
    }
}

// Rests the beam on its outputs: still and dark. Silence alone isn't dark
// where brightness is inverted: there no voltage lights the beam.
inline void blankBeam(const OutputRouting& routing, juce::AudioBuffer<float>& output, int count) {
    for (const auto signal : beamSignals(routing.beam)) {
        const auto channel = routing.outputOf(signal);
        if (channel < 0 || channel >= output.getNumChannels()) { continue; }
        juce::FloatVectorOperations::fill(output.getWritePointer(channel), isBrightness(signal) && routing.flipped[indexOf(signal)] ? 1.0f : 0.0f, count);
    }
}

}
