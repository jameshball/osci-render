#pragma once

#include "LiveHits.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <utility>

namespace motion {
// Which moment of what's coming in live this thread is drawing: `time` is the
// project time that is now, and `count` goes up each time the picture is
// planned, which may be again and again at one project time while the timeline
// is stopped. 0 where nothing live is drawn: a bake, or an export. `wall`: that
// moment by the clock LiveLevels go by, so that all of a picture is of one
// moment, however long it takes to work out and whoever draws it. `still`: the
// timeline is stopped there, so what a song gives is only held.
struct LiveMoment {
    double time = 0;
    std::uint64_t count = 0;
    double wall = 0;
    bool still = false;
};
inline LiveMoment& liveMoment() {
    thread_local LiveMoment moment;
    return moment;
}

// How far something that is heard live has got, a step at a time: written by the
// thread that listens, and read by any other without waiting.
class LiveSteps {
public:
    explicit LiveSteps(double stepsPerSecond) : perSecond(stepsPerSecond) {}
    bool heard() const { return written.load(std::memory_order_acquire) > 0; }
    // When its newest was, in seconds by a steady clock (see LiveMoment).
    double latest() const { return began.load(std::memory_order_relaxed) + static_cast<double>(written.load(std::memory_order_acquire)) / perSecond; }
    // Once nothing adds to it: it gives nothing, until something does again.
    void clear() { written.store(0, std::memory_order_release); }
    // Which step of all that was heard its first is.
    void beginAt(std::uint64_t step) { first.store(step, std::memory_order_relaxed); }
    // The step after its newest, of all that was heard.
    std::uint64_t reached() const { return first.load(std::memory_order_relaxed) + written.load(std::memory_order_acquire); }

protected:
    // The listening thread, once a step's values are in place. `clock`: when it
    // was.
    void stepped(std::optional<double> clock) {
        const auto count = written.load(std::memory_order_relaxed) + 1;
        if (clock.has_value()) { began.store(*clock - static_cast<double>(count) / perSecond, std::memory_order_relaxed); }
        written.store(count, std::memory_order_release);
    }
    // How long before its newest a project time is, for whoever draws a live
    // moment.
    double since(double projectTime) const {
        const auto& moment = liveMoment();
        return latest() - moment.wall + moment.time - projectTime;
    }

    const double perSecond;
    std::atomic<std::uint64_t> written {0}, first {0};

private:
    std::atomic<double> began {0};
};

// What was heard in the last seconds of a sound that's coming in, before
// anything is made of it: whatever is wanted of it can then be worked out from
// before it was asked for, as if it always had been. Written by the thread that
// listens; read by any other, without waiting.
class LiveHistory {
public:
    static constexpr double rate = sound::rate;
    static constexpr std::size_t kept = 4096, bandsKept = 4, pitches = 48, rowsKept = 2048;
    // As far back as anything new starts from, clear of what's being written.
    static constexpr std::uint64_t window = kept / 2 + 256, rowWindow = 1024;

    std::uint64_t reached() const { return written.load(std::memory_order_acquire); }
    std::uint64_t rowsReached() const { return rowsWritten.load(std::memory_order_acquire); }
    // How much a band was hit at a step, and how loud it was.
    double hit(std::uint64_t step, std::size_t band) const { return hits[band][step % kept].load(std::memory_order_relaxed); }
    double loudness(std::uint64_t step, std::size_t band) const { return loud[band][step % kept].load(std::memory_order_relaxed); }
    // How loud a pitch was, every other step.
    float pitch(std::uint64_t row, std::size_t index) const { return rows[row % rowsKept][index].load(std::memory_order_relaxed); }
    // When the newest was, if they come by a clock.
    std::optional<double> clock() const {
        const auto time = newest.load(std::memory_order_relaxed);
        return std::isfinite(time) ? std::optional(time) : std::nullopt;
    }

    // The listening thread.
    void add(const std::array<double, bandsKept>& hitsNow, const std::array<double, bandsKept>& loudNow, const std::array<float, pitches>& pitchesNow, std::optional<double> now) {
        const auto step = written.load(std::memory_order_relaxed);
        for (std::size_t band = 0; band < bandsKept; ++band) {
            hits[band][step % kept].store(static_cast<float>(hitsNow[band]), std::memory_order_relaxed);
            loud[band][step % kept].store(static_cast<float>(loudNow[band]), std::memory_order_relaxed);
        }
        for (std::size_t pitch = 0; pitch < pitches; ++pitch) { most[pitch] = std::max(most[pitch], pitchesNow[pitch]); }
        if (step % 2 == 1) {
            const auto row = rowsWritten.load(std::memory_order_relaxed);
            for (std::size_t pitch = 0; pitch < pitches; ++pitch) { rows[row % rowsKept][pitch].store(most[pitch], std::memory_order_relaxed); }
            most.fill(0);
            rowsWritten.store(row + 1, std::memory_order_release);
        }
        if (now.has_value()) { newest.store(*now, std::memory_order_relaxed); }
        written.store(step + 1, std::memory_order_release);
    }

private:
    std::array<std::array<std::atomic<float>, kept>, bandsKept> hits {}, loud {};
    std::array<std::array<std::atomic<float>, pitches>, rowsKept> rows {};
    std::array<float, pitches> most {};
    std::atomic<std::uint64_t> written {0}, rowsWritten {0};
    std::atomic<double> newest {std::numeric_limits<double>::quiet_NaN()};
};

// What one Music modulator gives from sound that's coming in, 240 times a
// second, with the last few seconds of it: an echo or a jelly asks what it was
// a moment ago. Written by the thread that listens; read by any other, the
// audio thread too, without waiting.
class LiveLevels final : public LiveSteps {
public:
    LiveLevels() : LiveSteps(rate) {}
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
        return liveMoment().count != 0 ? ago(since(projectTime)) : 0;
    }
    // The most it gave from one step to before another, of all that was heard.
    double most(std::uint64_t from, std::uint64_t to) const {
        const auto start = first.load(std::memory_order_relaxed), newest = written.load(std::memory_order_acquire);
        auto value = 0.0;
        for (auto step = std::max(from, start); step < std::min(to, start + newest); ++step) {
            if (step - start + kept - 16 > newest) { value = std::max(value, read(step - start)); }
        }
        return value;
    }
    // Before anyone else has it: all it has given, that much more.
    void raise(double by) {
        for (auto& value : values) { value.store(static_cast<float>(value.load(std::memory_order_relaxed) + by), std::memory_order_relaxed); }
    }

    // The listening thread. `clock`: when it was, in seconds, steadily.
    void add(double value, std::optional<double> clock = std::nullopt) {
        values[written.load(std::memory_order_relaxed) % kept].store(static_cast<float>(value), std::memory_order_relaxed);
        stepped(clock);
    }
    // The listening thread, before it adds the step a hit came in.
    void strike() {
        const auto number = struck.load(std::memory_order_relaxed);
        strikes[number % strikesKept].store(written.load(std::memory_order_relaxed), std::memory_order_relaxed);
        struck.store(number + 1, std::memory_order_release);
    }
    void clear() {
        struck.store(0, std::memory_order_release);
        LiveSteps::clear();
    }
    // Each hit that came between two moments by the clock, in order: the step it
    // came in, of all that was heard, and when.
    template <typename Visit>
    void eachHit(double from, double to, Visit&& visit) const {
        const auto count = struck.load(std::memory_order_acquire);
        const auto newest = written.load(std::memory_order_acquire);
        if (newest == 0) { return; }
        const auto now = latest();
        // The oldest may be being written over.
        for (auto number = count > strikesKept - 2 ? count - (strikesKept - 2) : 0; number < count; ++number) {
            const auto step = strikes[number % strikesKept].load(std::memory_order_relaxed);
            const auto clock = now - (static_cast<double>(newest) - 1 - static_cast<double>(step)) / rate;
            if (clock >= from && clock <= to) { visit(first.load(std::memory_order_relaxed) + step, clock); }
        }
    }

private:
    static constexpr std::size_t strikesKept = 512;
    double read(std::uint64_t index) const { return values[index % kept].load(std::memory_order_relaxed); }
    std::array<std::atomic<float>, kept> values {};
    std::array<std::atomic<std::uint64_t>, strikesKept> strikes {};
    std::atomic<std::uint64_t> struck {0};
};

// How high each pitch stands, for shapes made of the music, as music::Heights
// has a song's: up at once and falling away.
class LiveHeights final : public LiveSteps {
public:
    static constexpr double rate = 120, lowest = 40, highest = 9600;
    static constexpr std::size_t pitches = 48, kept = 1024;

    // `fall`: how long one takes to go most of the way down.
    explicit LiveHeights(double fallSeconds) : LiveSteps(rate), fall(fallSeconds), keeps(static_cast<float>(std::exp(-1 / rate / std::max(.01, fallSeconds)))) {}
    const double fall;

    // At a project time, `pitch` of the way from the lowest to the highest.
    double at(double projectTime, double pitch) const { return liveMoment().count != 0 ? ago(since(projectTime), pitch) : 0; }
    // At a moment by the clock.
    double atClock(double clock, double pitch) const { return ago(latest() - clock, pitch); }

    // How loud each pitch is now.
    static std::array<float, pitches> loudIn(const sound::LiveSpectrum& spectrum) {
        std::array<float, pitches> loud;
        for (std::size_t pitch = 0; pitch < pitches; ++pitch) {
            const auto place = std::clamp(sound::bandOf(lowest * std::pow(highest / lowest, static_cast<double>(pitch) / (pitches - 1))), 0.0, static_cast<double>(sound::bandCount - 1) - 1.0e-6);
            const auto band = static_cast<std::size_t>(place);
            const auto share = place - static_cast<double>(band);
            loud[pitch] = static_cast<float>(spectrum.level(0, band) * (1 - share) + spectrum.level(0, band + 1) * share);
        }
        return loud;
    }
    // The listening thread, or whoever makes it before anyone else has it: on
    // to the newest of what was heard, from `earliest` at most.
    void follow(const std::shared_ptr<const LiveHistory>& from, std::uint64_t earliest = 0) {
        const auto reached = from->rowsReached();
        if (std::exchange(history, from) != from) {
            clear();
            done = std::max(earliest, reached > LiveHistory::rowWindow ? reached - LiveHistory::rowWindow : 0);
        }
        for (; done < reached; ++done) {
            auto& row = rows[written.load(std::memory_order_relaxed) % kept];
            for (std::size_t pitch = 0; pitch < pitches; ++pitch) {
                // From 30 dB under its own loudest up to it, as heightsFrom has it.
                const auto loud = from->pitch(done, pitch);
                const auto now = loud > 25 ? std::pow(std::min(1.0f, 1 + (loud - 55) / 30), 1.6f) : 0.0f;
                standing[pitch] = std::max(now, standing[pitch] * keeps);
                row[pitch].store(standing[pitch], std::memory_order_relaxed);
            }
            stepped(done + 1 == reached ? from->clock() : std::nullopt);
        }
    }

private:
    double ago(double seconds, double pitch) const {
        const auto newest = written.load(std::memory_order_acquire);
        const auto back = std::max(0.0, seconds * rate);
        const auto whole = std::isfinite(back) ? static_cast<std::uint64_t>(std::min(back, 1.0e9)) : newest;
        // Before it was heard, or so long ago it may be being written over.
        if (whole + 1 >= newest || whole + 1 >= kept - 16) { return 0; }
        const auto up = std::clamp(pitch, 0.0, 1.0) * (pitches - 1);
        const auto low = std::min(static_cast<std::size_t>(up), pitches - 2);
        const auto higher = up - static_cast<double>(low), earlier = back - static_cast<double>(whole);
        const auto level = [&](std::uint64_t index) {
            const auto& row = rows[index % kept];
            return row[low].load(std::memory_order_relaxed) * (1 - higher) + row[low + 1].load(std::memory_order_relaxed) * higher;
        };
        return level(newest - 1 - whole) * (1 - earlier) + level(newest - 2 - whole) * earlier;
    }

    const float keeps;
    std::shared_ptr<const LiveHistory> history;
    std::uint64_t done = 0;
    std::array<float, pitches> standing {};
    std::array<std::array<std::atomic<float>, pitches>, kept> rows {};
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
    // How many steps there have been.
    std::uint64_t reached() const { return written.load(std::memory_order_acquire); }

private:
    // Quieter than this, a room's own hiss isn't drawn as if it were loud.
    static constexpr float quietest = -50;
    std::array<std::array<std::atomic<float>, sound::bandCount>, kept> rows {};
    std::atomic<std::uint64_t> written {0};
    std::atomic<float> top {quietest};
};
}
