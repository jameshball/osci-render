#pragma once

#include "SoundHits.h"
#include <deque>
#include <memory>
#include <optional>

// Hits found as they happen, in sound that's still coming in: what SoundHits
// finds in a song, without looking ahead or knowing how loud it will get.
namespace motion::sound {
// How loud each band is now, beside the loudest it has been lately, for every
// range listened to at once. Fed `hop` samples at a time at analysisRate; keeps
// a fraction of a second, however long it runs.
class LiveSpectrum {
public:
    // As far back as a rise is measured over.
    static constexpr std::size_t kept = 8;

    LiveSpectrum() {
        for (std::size_t index = 0; index < detail::looks.size(); ++index) {
            const auto& look = detail::looks[index];
            transforms[index] = std::make_unique<detail::Transform>(look.size);
            weights[index] = detail::weightsFor(look.size, look.from, look.to);
        }
        heard.assign(detail::looks[0].size, 0.0f);
    }

    void take(const float* samples) {
        std::copy(heard.begin() + hop, heard.end(), heard.begin());
        std::copy(samples, samples + hop, heard.end() - hop);
        newest = (newest + 1) % kept;
        auto& now = levels[newest];
        for (std::size_t index = 0; index < transforms.size(); ++index) {
            const auto from = heard.size() - detail::looks[index].size;
            transforms[index]->run([&](std::size_t at) { return static_cast<double>(heard[from + at]); }, [](std::size_t) { return 0.0; }, squares, unused);
            for (const auto& band : weights[index]) {
                double sum = 0;
                for (const auto& [bin, weight] : band.parts) { sum += squares[bin] * weight; }
                now[band.band] = std::sqrt(sum);
            }
        }
        // As loud as each has been, forgotten over ten seconds or so.
        static const auto fades = std::exp(-1 / (rate * 10));
        top = 1.0e-9;
        for (std::size_t band = 0; band < bandCount; ++band) {
            loudest[band] = std::max(now[band], loudest[band] * fades);
            top = std::max(top, loudest[band]);
        }
        if (filled < kept) { ++filled; }
    }

    // In dB above a floor 55 below its own loudest, `back` steps ago.
    double level(std::size_t back, std::size_t band) const {
        if (back >= filled) { return 0; }
        const auto floor = std::max(loudest[band], top * .02) * std::pow(10.0, -55.0 / 20);
        return 20 * std::log10(levels[(newest + kept - back) % kept][band] / floor + 1);
    }
    // The size of its wave now, of a full one.
    double size(std::size_t band) const { return levels[newest][band]; }

private:
    std::array<std::unique_ptr<detail::Transform>, detail::looks.size()> transforms;
    std::array<std::vector<detail::Weights>, detail::looks.size()> weights;
    std::vector<float> heard;
    std::vector<double> squares, unused;
    std::array<std::array<double, bandCount>, kept> levels {};
    std::array<double, bandCount> loudest {};
    std::size_t newest = 0, filled = 0;
    double top = 1.0e-9;
};

// How much one range of it seems to be hit at each step, beside a strong hit
// lately. Whatever is wanted of it, so that it's never lost when that changes.
class LiveRises {
public:
    explicit LiveRises(const Range& range) {
        // A wide one is heard in three parts, as a song's is.
        const auto count = range.octaves() >= 5 ? 3 : 1;
        for (int index = 0; index < count; ++index) {
            Part part;
            const auto own = count == 1 ? range : Range {range.low * std::pow(2.0, range.octaves() * index / count), range.low * std::pow(2.0, range.octaves() * (index + 1) / count) / 1.07};
            part.least = detail::least(own.low);
            for (std::size_t band = 0; band < bandCount; ++band) {
                if (own.holds(band)) { part.bands.push_back(band); }
            }
            if (!part.bands.empty()) { parts.push_back(std::move(part)); }
        }
    }

    // After each step of `spectrum`.
    double listen(const LiveSpectrum& spectrum) {
        ++frame;
        double most = 0;
        for (const auto& part : parts) { most = std::max(most, part.strong); }
        double score = 0;
        for (auto& part : parts) {
            const auto rise = riseOf(part, spectrum);
            follow(part, rise);
            const auto big = std::max(part.strong, part.least);
            // Too small beside another part to count, or no louder than a room.
            if (big < .35 * most || loudness(part, spectrum) < quietest) { continue; }
            // Where hardly anything hits, only what's far bigger than the ripples.
            if (part.strong < part.least && rise < std::max(part.least, 3 * part.strong)) { continue; }
            if (rise > 1.5 * part.sum / around) { score = std::max(score, rise / big); }
        }
        return score;
    }

private:
    // -54 dB: under it is a room, not music.
    static constexpr double quietest = .002;
    static constexpr std::size_t around = 72;
    static constexpr std::uint64_t lately = static_cast<std::uint64_t>(20 * rate);
    struct Part {
        std::vector<std::size_t> bands;
        double least = 4, strong = 0;
        double raw = 0, smooth = 0, before = 0;
        // Its last rises, and what they come to.
        std::array<double, around> recent {};
        double sum = 0;
        // The size of each peak in the last twenty seconds.
        std::deque<std::pair<std::uint64_t, double>> peaks;
    };

    // The middle of its bands' rises, so one note bending into a band isn't one.
    double riseOf(Part& part, const LiveSpectrum& spectrum) {
        each.clear();
        for (const auto band : part.bands) {
            const auto frequency = bandFrequency(band);
            const std::size_t lag = frequency < Spectrum::lows ? 6 : frequency < Spectrum::middles ? 4 : 3;
            each.push_back(std::max(0.0, spectrum.level(0, band) - spectrum.level(lag, band)));
        }
        const auto middle = static_cast<std::ptrdiff_t>(.5 * static_cast<double>(each.size() - 1) + .5);
        std::nth_element(each.begin(), each.begin() + middle, each.end());
        const auto raw = each[static_cast<std::size_t>(middle)];
        const auto rise = .65 * raw + .35 * part.raw;
        part.raw = raw;
        return rise;
    }
    double loudness(const Part& part, const LiveSpectrum& spectrum) const {
        double most = 0;
        for (const auto band : part.bands) { most = std::max(most, spectrum.size(band)); }
        return most;
    }
    // Keeps what is usual there: its rises on average, and how big a strong one is.
    void follow(Part& part, double rise) {
        const auto peaked = part.smooth > part.before && part.smooth >= rise && part.smooth > 1;
        const auto stale = !part.peaks.empty() && frame - part.peaks.front().first > lately;
        if (peaked) {
            if (!part.peaks.empty() && frame - part.peaks.back().first < detail::gap) {
                part.peaks.back().second = std::max(part.peaks.back().second, part.smooth);
            } else {
                part.peaks.emplace_back(frame, part.smooth);
            }
        }
        while (!part.peaks.empty() && frame - part.peaks.front().first > lately) { part.peaks.pop_front(); }
        if (peaked || stale) { part.strong = strongOf(part); }
        part.before = part.smooth;
        part.smooth = rise;
        auto& oldest = part.recent[frame % around];
        part.sum = std::max(0.0, part.sum + rise - oldest);
        oldest = rise;
    }
    // The middle of the biggest sixth, of eight at least.
    double strongOf(const Part& part) {
        if (part.peaks.empty()) { return 0; }
        each.clear();
        for (const auto& [at, size] : part.peaks) { each.push_back(size); }
        const auto count = std::min(each.size(), std::max<std::size_t>(8, each.size() / 6));
        const auto middle = static_cast<std::ptrdiff_t>(count / 2);
        std::nth_element(each.begin(), each.begin() + middle, each.end(), std::greater<>());
        return each[static_cast<std::size_t>(middle)];
    }

    std::vector<Part> parts;
    std::vector<double> each;
    std::uint64_t frame = 0;
};

// Which of those are hits, for how sensitive it is.
class LiveHits {
public:
    explicit LiveHits(double sensitivity) : wanted(sensitivity < 50 ? 1 + (.55 - 1) * sensitivity / 50 : .55 + (.1 - .55) * (sensitivity - 50) / 50) {}

    // A hit just found, and how strong beside a strong one lately; or the last
    // one again (`more`), stronger than it seemed as it started.
    struct Found {
        double strength;
        bool more;
    };
    std::optional<Found> take(double score) {
        std::optional<Found> found;
        const auto strength = std::min(1.0, score);
        if (quiet > 0) {
            --quiet;
            // It's found as it starts, and is still getting louder.
            if (quiet >= detail::gap - growing && strength > latest) { found = Found {strength, true}; }
        } else if (ready && score >= wanted) {
            found = Found {strength, false};
            quiet = detail::gap;
            ready = false;
        }
        if (found.has_value()) { latest = strength; }
        // Not again until it has settled.
        if (score < wanted * .6) { ready = true; }
        return found;
    }

private:
    // The steps a hit goes on growing for: a fiftieth of a second.
    static constexpr std::size_t growing = 5;
    const double wanted;
    std::size_t quiet = 0;
    bool ready = true;
    double latest = 0;
};
}
