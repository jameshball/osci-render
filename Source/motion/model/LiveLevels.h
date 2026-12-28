#pragma once

#include "LiveHits.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace motion {
// Which moment of what's coming in live this thread is drawing: `time` is the
// project time that is now, and `count` goes up each time the picture is
// planned, which may be again and again at one project time while the timeline
// is stopped. 0 where nothing live is drawn: a bake, or an export.
struct LiveMoment {
    double time = 0;
    std::uint64_t count = 0;
};
inline LiveMoment& liveMoment() {
    thread_local LiveMoment moment;
    return moment;
}

// What one Music modulator gives from sound that's coming in, 240 times a
// second, with the last few seconds of it: an echo or a jelly asks what it was
// a moment ago. Written by the thread that listens; read by any other, the
// audio thread too, without waiting.
class LiveLevels {
public:
    static constexpr double rate = sound::rate;
    // As far back as is kept, a power of two of steps: about 17 seconds.
    static constexpr std::size_t kept = 4096;

    // `seconds` before the newest.
    double ago(double seconds) const {
        const auto newest = written.load(std::memory_order_acquire);
        if (newest == 0) { return 0; }
        const auto back = std::isfinite(seconds) ? std::clamp(seconds * rate, 0.0, static_cast<double>(std::min<std::uint64_t>(newest, kept / 2) - 1)) : 0.0;
        const auto whole = static_cast<std::uint64_t>(back);
        const auto fraction = back - static_cast<double>(whole);
        const auto later = read(newest - 1 - whole);
        return fraction > 0 && whole + 1 < newest ? later + (read(newest - 2 - whole) - later) * fraction : later;
    }
    // At a project time, for whoever draws a live moment: before it is that
    // long ago. Nothing to anyone else.
    double at(double projectTime) const {
        const auto& moment = liveMoment();
        return moment.count != 0 ? ago(moment.time - projectTime) : 0;
    }

    // The listening thread.
    void add(double value) {
        const auto index = written.load(std::memory_order_relaxed);
        values[index % kept].store(static_cast<float>(value), std::memory_order_relaxed);
        written.store(index + 1, std::memory_order_release);
    }
    // Once nothing adds to it: it gives nothing, until something does again.
    void clear() { written.store(0, std::memory_order_release); }

private:
    double read(std::uint64_t index) const { return values[index % kept].load(std::memory_order_relaxed); }
    std::array<std::atomic<float>, kept> values {};
    std::atomic<std::uint64_t> written {0};
};

// The last few seconds of a sound that's coming in, band by band, for a picture
// of it. Written by the thread that listens; read by any other.
class LiveBands {
public:
    static constexpr std::size_t kept = 1024;

    void add(const sound::LiveSpectrum& spectrum) {
        const auto index = written.load(std::memory_order_relaxed);
        auto& row = rows[index % kept];
        auto most = quietest;
        for (std::size_t band = 0; band < sound::bandCount; ++band) {
            const auto level = static_cast<float>(20 * std::log10(spectrum.size(band) + 1.0e-6));
            row[band].store(level, std::memory_order_relaxed);
            most = std::max(most, level);
        }
        // As loud as it has been, forgotten at a decibel a second.
        top.store(std::max(most, top.load(std::memory_order_relaxed) - static_cast<float>(1 / sound::rate)), std::memory_order_relaxed);
        written.store(index + 1, std::memory_order_release);
    }
    // In dB, `steps` before the newest; nothing from before it was listened to.
    std::optional<float> at(std::size_t steps, std::size_t band) const {
        const auto newest = written.load(std::memory_order_acquire);
        // The oldest few may be being written over.
        if (steps >= newest || steps >= kept - 16) { return std::nullopt; }
        return rows[(newest - 1 - steps) % kept][band].load(std::memory_order_relaxed);
    }
    float loudest() const { return top.load(std::memory_order_relaxed); }

private:
    // Quieter than this, a room's own hiss isn't drawn as if it were loud.
    static constexpr float quietest = -50;
    std::array<std::array<std::atomic<float>, sound::bandCount>, kept> rows {};
    std::atomic<std::uint64_t> written {0};
    std::atomic<float> top {quietest};
};
}
