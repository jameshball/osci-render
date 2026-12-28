#pragma once

#include "../../../modules/osci_file_import/third_party/chinese_postman/ParallelWork.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <numeric>
#include <optional>
#include <vector>

// Finding what hits in a sound: a drum, a stab, a chop of a voice. The sound
// is split into 51 narrow bands, 240 times a second; where enough of them get
// louder at once, more than is usual there, something has hit.
namespace motion::sound {
inline constexpr double rate = 240, analysisRate = 24000;
inline constexpr std::size_t hop = 100, bandCount = 51;
// Six bands to an octave, from 30 Hz.
inline double bandFrequency(std::size_t band) { return 30 * std::pow(2.0, static_cast<double>(band) / 6); }
// And back: which band a frequency is in, or how far between two.
inline double bandOf(double frequency) { return std::log2(frequency / 30) * 6; }

// How loud each band is at each moment, in dB: kept in 65536ths of `span`, as an
// hour of it is 44 million.
struct Spectrum {
    static constexpr double lows = 180, middles = 1400;
    static constexpr float span = 100;
    std::size_t frames = 0;
    std::vector<std::uint16_t> levels;
    // The most the lows, middles and highs swing in each frame: rougher than
    // the bands, but exact about when, which a look long enough to tell low
    // notes apart can't be.
    std::vector<std::array<float, 3>> sizes;
    float at(std::size_t frame, std::size_t band) const { return levels[frame * bandCount + band] * (span / 65535); }
    bool empty() const { return frames == 0; }
};

struct Hit {
    double time = 0;
    // Beside a strong one here, 0 to 1.
    double strength = 0;
    bool operator==(const Hit&) const = default;
};

// A range of pitch, low to high, in Hz.
struct Range {
    double low = 30, high = 9700;
    double octaves() const { return std::log2(high / low); }
    bool holds(std::size_t band) const { return bandFrequency(band) >= low * .94 && bandFrequency(band) <= high * 1.06; }
};

namespace detail {
// The sizes of the first half of a real signal's frequencies, by a plain
// radix-2 transform, for two stretches of it at once: a transform is of pairs
// of numbers, so one goes in each half and they are told apart after. `size`
// is a power of two.
class Transform {
public:
    explicit Transform(std::size_t size) : size(size), window(size), order(size), real(size), imaginary(size) {
        for (std::size_t index = 0; index < size; ++index) {
            window[index] = .5 - .5 * std::cos(2 * std::numbers::pi * static_cast<double>(index) / static_cast<double>(size));
            std::size_t reversed = 0;
            for (std::size_t bit = 1, from = index; bit < size; bit <<= 1, from >>= 1) { reversed = reversed << 1 | (from & 1); }
            order[index] = reversed;
        }
        // Each pass's turns one after another, so they are read in order.
        turnsReal.reserve(size);
        turnsImaginary.reserve(size);
        for (std::size_t length = 2; length <= size; length <<= 1) {
            for (std::size_t index = 0; index < length / 2; ++index) {
                const auto turn = std::polar(1.0, -2 * std::numbers::pi * static_cast<double>(index) / static_cast<double>(length));
                turnsReal.push_back(turn.real());
                turnsImaginary.push_back(turn.imag());
            }
        }
        scale = 2 / std::accumulate(window.begin(), window.end(), 0.0);
    }
    // Squared sizes of `size / 2 + 1` frequencies of what `first` and `second`
    // read, windowed.
    template <typename First, typename Second>
    void run(First&& first, Second&& second, std::vector<double>& firstSquares, std::vector<double>& secondSquares) {
        for (std::size_t index = 0; index < size; ++index) {
            real[order[index]] = first(index) * window[index];
            imaginary[order[index]] = second(index) * window[index];
        }
        const auto* turnReal = turnsReal.data();
        const auto* turnImaginary = turnsImaginary.data();
        for (std::size_t half = 1; half < size; half <<= 1) {
            for (std::size_t start = 0; start < size; start += half * 2) {
                auto* lowReal = real.data() + start;
                auto* lowImaginary = imaginary.data() + start;
                auto* highReal = lowReal + half;
                auto* highImaginary = lowImaginary + half;
                for (std::size_t index = 0; index < half; ++index) {
                    const auto oddReal = highReal[index] * turnReal[index] - highImaginary[index] * turnImaginary[index];
                    const auto oddImaginary = highReal[index] * turnImaginary[index] + highImaginary[index] * turnReal[index];
                    highReal[index] = lowReal[index] - oddReal;
                    highImaginary[index] = lowImaginary[index] - oddImaginary;
                    lowReal[index] += oddReal;
                    lowImaginary[index] += oddImaginary;
                }
            }
            turnReal += half;
            turnImaginary += half;
        }
        firstSquares.resize(size / 2 + 1);
        secondSquares.resize(size / 2 + 1);
        const auto share = scale * scale / 4;
        for (std::size_t index = 0; index <= size / 2; ++index) {
            const auto mirrored = (size - index) % size;
            const auto a = real[index], b = imaginary[index], c = real[mirrored], d = imaginary[mirrored];
            firstSquares[index] = ((a + c) * (a + c) + (b - d) * (b - d)) * share;
            secondSquares[index] = ((b + d) * (b + d) + (c - a) * (c - a)) * share;
        }
    }

private:
    std::size_t size;
    std::vector<double> window;
    std::vector<std::size_t> order;
    std::vector<double> turnsReal, turnsImaginary, real, imaginary;
    double scale = 1;
};

// How much each frequency counts towards a band.
struct Weights {
    std::size_t band = 0;
    std::vector<std::pair<std::size_t, double>> parts;
};
inline std::vector<Weights> weightsFor(std::size_t size, double from, double to) {
    std::vector<Weights> made;
    for (std::size_t band = 0; band < bandCount; ++band) {
        const auto centre = bandFrequency(band);
        if (centre < from || centre >= to) { continue; }
        Weights weights {band, {}};
        double sum = 0;
        for (std::size_t bin = 0; bin <= size / 2; ++bin) {
            const auto frequency = static_cast<double>(bin) * analysisRate / static_cast<double>(size);
            const auto away = std::abs(bandOf(std::max(frequency, 1.0)) - static_cast<double>(band));
            if (away >= 1) { continue; }
            weights.parts.emplace_back(bin, 1 - away);
            sum += 1 - away;
        }
        if (sum < .5) {
            // Finer than the frequencies there are: read between the two nearest.
            const auto place = centre * static_cast<double>(size) / analysisRate;
            const auto bin = static_cast<std::size_t>(place);
            weights.parts = {{bin, 1 - (place - static_cast<double>(bin))}, {bin + 1, place - static_cast<double>(bin)}};
        }
        made.push_back(std::move(weights));
    }
    return made;
}

// What `share` of the values are no more than.
template <typename Value>
double percentile(std::vector<Value>& values, double share) {
    if (values.empty()) { return 0; }
    const auto place = share * static_cast<double>(values.size() - 1);
    const auto below = static_cast<std::size_t>(place);
    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(below), values.end());
    const double low = values[below];
    if (below + 1 >= values.size()) { return low; }
    const double high = *std::min_element(values.begin() + static_cast<std::ptrdiff_t>(below) + 1, values.end());
    return low + (high - low) * (place - static_cast<double>(below));
}

// One look at the sound: how many samples of it, for bands between two pitches.
struct Look {
    std::size_t size;
    double from, to;
};
inline constexpr std::array<Look, 3> looks {{{2048, 0, Spectrum::lows}, {1024, Spectrum::lows, Spectrum::middles}, {512, Spectrum::middles, 1.0e9}}};

// A band's size as a level that fits: 0 for 160 dB under a full wave.
inline constexpr double quietest = -160, loudestLevel = 40;
inline std::uint16_t packed(double size) { return static_cast<std::uint16_t>(std::lround(std::clamp((20 * std::log10(std::max(size, 1.0e-12)) - quietest) / (loudestLevel - quietest), 0.0, 1.0) * 65535)); }
inline double unpacked(double level) { return std::pow(10.0, (level / 65535 * (loudestLevel - quietest) + quietest) / 20); }

// The frames from `first` to `last` of a spectrum, from `mono`, which starts at
// sample `starts` of a sound `ends` long.
inline void hear(Spectrum& spectrum, std::size_t first, std::size_t last, const std::vector<float>& mono, std::ptrdiff_t starts, std::ptrdiff_t ends) {
    const auto sampleAt = [&](std::ptrdiff_t index) {
        const auto at = index - starts;
        return at >= 0 && at < static_cast<std::ptrdiff_t>(mono.size()) ? static_cast<double>(mono[static_cast<std::size_t>(at)]) : 0.0;
    };
    {
        // Two gentle filters, one after the other, at each edge.
        const auto turn = [](double frequency) { return 1 - std::exp(-2 * std::numbers::pi * frequency / analysisRate); };
        const auto low = turn(Spectrum::lows), middle = turn(Spectrum::middles);
        std::array<double, 4> held {};
        const auto from = static_cast<std::ptrdiff_t>(first * hop), until = static_cast<std::ptrdiff_t>(last * hop);
        for (auto index = starts; index < until; ++index) {
            const auto value = sampleAt(index);
            held[0] += low * (value - held[0]);
            held[1] += low * (held[0] - held[1]);
            held[2] += middle * (value - held[2]);
            held[3] += middle * (held[2] - held[3]);
            if (index < from) { continue; }
            auto& sizes = spectrum.sizes[static_cast<std::size_t>(index) / hop];
            const std::array<double, 3> parts {held[1], held[3] - held[1], value - held[3]};
            for (std::size_t part = 0; part < parts.size(); ++part) { sizes[part] = std::max(sizes[part], static_cast<float>(std::abs(parts[part]))); }
        }
    }
    for (const auto& look : looks) {
        Transform transform(look.size);
        const auto weights = weightsFor(look.size, look.from, look.to);
        std::array<std::vector<double>, 2> squares;
        const auto size = static_cast<std::ptrdiff_t>(look.size);
        // Never past the end: a song that goes on would seem cut off there, and a cut sounds like a click.
        const auto from = [&](std::size_t frame) { return std::min(static_cast<std::ptrdiff_t>(frame * hop) - size / 2, ends - size); };
        for (auto frame = first; frame < last; frame += 2) {
            const auto one = from(frame), other = from(std::min(frame + 1, last - 1));
            transform.run([&](std::size_t index) { return sampleAt(one + static_cast<std::ptrdiff_t>(index)); }, [&](std::size_t index) { return sampleAt(other + static_cast<std::ptrdiff_t>(index)); }, squares[0], squares[1]);
            for (std::size_t which = 0; which < 2 && frame + which < last; ++which) {
                for (const auto& band : weights) {
                    double sum = 0;
                    for (const auto& [bin, weight] : band.parts) { sum += squares[which][bin] * weight; }
                    spectrum.levels[(frame + which) * bandCount + band.band] = packed(std::sqrt(sum));
                }
            }
        }
    }
}
}

// The spectrum of `count` samples of sound at analysisRate, mono: `read` gives
// each, from several threads at once. Empty if cancelled. Long looks for the
// lows, which need them, and short ones for the highs, which come and go
// quickly.
template <typename Read>
Spectrum spectrumOf(std::size_t count, const Read& read, const std::atomic<bool>* cancel = nullptr, int threads = 1) {
    Spectrum spectrum;
    spectrum.frames = count / hop + 1;
    spectrum.levels.assign(spectrum.frames * bandCount, 0);
    spectrum.sizes.assign(spectrum.frames, {});
    const auto stopped = [cancel] { return cancel != nullptr && cancel->load(std::memory_order_relaxed); };
    // Ten seconds or so at a time, each with enough before it to settle its
    // filters and enough either side for the longest look.
    constexpr std::size_t stretch = 2400, before = 2400, after = 1024;
    ParallelWork work(threads);
    work.forEach((spectrum.frames + stretch - 1) / stretch, [&](std::size_t number) {
        if (stopped()) { return; }
        const auto first = number * stretch, last = std::min(spectrum.frames, first + stretch);
        const auto from = first * hop > before ? first * hop - before : 0, until = std::min(count, last * hop + after);
        std::vector<float> mono(until > from ? until - from : 0);
        for (std::size_t index = 0; index < mono.size(); ++index) { mono[index] = read(from + index); }
        detail::hear(spectrum, first, last, mono, static_cast<std::ptrdiff_t>(from), static_cast<std::ptrdiff_t>(count));
    });
    if (stopped()) { return {}; }
    // In dB above a floor 55 below each band's own loudest, so that quiet
    // highs count for as much as the bass.
    std::array<double, bandCount> loudest {};
    work.forEach(bandCount, [&](std::size_t band) {
        std::vector<std::uint16_t> column(spectrum.frames);
        for (std::size_t frame = 0; frame < spectrum.frames; ++frame) { column[frame] = spectrum.levels[frame * bandCount + band]; }
        loudest[band] = detail::unpacked(detail::percentile(column, .997));
    });
    const auto top = *std::max_element(loudest.begin(), loudest.end());
    if (!(top > 1.0e-6)) {
        std::fill(spectrum.levels.begin(), spectrum.levels.end(), std::uint16_t {0});
        return spectrum;
    }
    work.forEach(bandCount, [&](std::size_t band) {
        const auto floor = std::max(loudest[band], top * .02) * std::pow(10.0, -55.0 / 20);
        // The same few levels come up again and again: each is worked out once,
        // when it first does.
        std::vector<std::int32_t> becomes(65536, -1);
        for (std::size_t frame = 0; frame < spectrum.frames; ++frame) {
            auto& level = spectrum.levels[frame * bandCount + band];
            auto& known = becomes[level];
            if (known < 0) { known = static_cast<std::int32_t>(std::lround(std::clamp(20 * std::log10(detail::unpacked(static_cast<double>(level)) / floor + 1) / Spectrum::span, 0.0, 1.0) * 65535)); }
            level = static_cast<std::uint16_t>(known);
        }
    });
    return stopped() ? Spectrum {} : spectrum;
}
inline Spectrum spectrumOf(const std::vector<float>& mono, const std::atomic<bool>* cancel = nullptr, int threads = 1) {
    return spectrumOf(mono.size(), [&mono](std::size_t index) { return mono[index]; }, cancel, threads);
}

namespace detail {
// How much a range is getting louder at each moment: the middle of its bands'
// rises, so one note bending into a band isn't a hit.
inline std::vector<double> rises(const Spectrum& spectrum, const Range& range) {
    std::vector<std::size_t> bands;
    for (std::size_t band = 0; band < bandCount; ++band) {
        if (range.holds(band)) { bands.push_back(band); }
    }
    std::vector<double> raw(spectrum.frames, 0.0);
    if (bands.empty()) { return raw; }
    // All there is rises from the silence before the start: it only hits there
    // if it's louder than it is between hits, in the second after.
    std::vector<float> opening(bands.size());
    for (std::size_t index = 0; index < bands.size(); ++index) {
        std::vector<float> soon(std::min(spectrum.frames, static_cast<std::size_t>(rate)));
        for (std::size_t frame = 0; frame < soon.size(); ++frame) { soon[frame] = spectrum.at(frame, bands[index]); }
        opening[index] = static_cast<float>(percentile(soon, .1));
    }
    std::vector<double> each(bands.size());
    const auto middle = static_cast<std::size_t>(.5 * static_cast<double>(bands.size() - 1) + .5);
    for (std::size_t frame = 0; frame < spectrum.frames; ++frame) {
        for (std::size_t index = 0; index < bands.size(); ++index) {
            const auto frequency = bandFrequency(bands[index]);
            const std::size_t lag = frequency < Spectrum::lows ? 6 : frequency < Spectrum::middles ? 4 : 3;
            each[index] = std::max(0.0, static_cast<double>(spectrum.at(frame, bands[index])) - (frame >= lag ? spectrum.at(frame - lag, bands[index]) : opening[index]));
        }
        std::nth_element(each.begin(), each.begin() + static_cast<std::ptrdiff_t>(middle), each.end());
        raw[frame] = each[middle];
    }
    auto smooth = raw;
    for (std::size_t frame = 0; frame < raw.size(); ++frame) { smooth[frame] = .5 * raw[frame] + .25 * ((frame > 0 ? raw[frame - 1] : 0.0) + (frame + 1 < raw.size() ? raw[frame + 1] : 0.0)); }
    return smooth;
}

struct Peak {
    std::size_t frame;
    double size, around;
};
inline constexpr std::size_t gap = 12;
// The highest moment of each twentieth of a second either side, and how much
// is going on about it.
inline std::vector<Peak> peaksOf(const std::vector<double>& rise) {
    constexpr std::size_t before = 72, after = 36;
    std::vector<Peak> peaks;
    std::vector<double> sums(rise.size() + 1, 0.0);
    std::partial_sum(rise.begin(), rise.end(), sums.begin() + 1);
    for (std::size_t frame = 0; frame < rise.size(); ++frame) {
        const auto previous = frame > 0 ? rise[frame - 1] : 0.0;
        if (!(rise[frame] > 0) || !(rise[frame] > previous)) { continue; }
        const auto from = frame > gap ? frame - gap : 0, to = std::min(rise.size(), frame + gap + 1);
        if (*std::max_element(rise.begin() + static_cast<std::ptrdiff_t>(from), rise.begin() + static_cast<std::ptrdiff_t>(to)) > rise[frame]) { continue; }
        const auto first = frame > before ? frame - before : 0, last = std::min(rise.size(), frame + after);
        peaks.push_back({frame, rise[frame], (sums[last] - sums[first]) / static_cast<double>(last - first)});
    }
    return peaks;
}
// When what rises about a frame does so, in seconds: where the level of the
// lows, middles or highs, whichever `range` is among, leaps the most.
inline double landing(const Spectrum& spectrum, const Range& range, std::size_t frame) {
    constexpr std::size_t before = 6, after = 14, apart = 8, reach = 10;
    constexpr float heardAt = .4f; // Of its loudest there: less isn't a click.
    const auto middle = std::sqrt(range.low * range.high);
    const auto part = middle < Spectrum::lows ? 0u : middle < Spectrum::middles ? 1u : 2u;
    const auto level = [&](std::size_t at, unsigned which) { return at < spectrum.frames ? spectrum.sizes[at][which] : 0.0f; };
    // Where a part starts to leap between two frames, waves aside and with them, and by how much of its loudest there.
    struct Start { std::size_t at, earliest; float share; };
    const auto loudestBefore = [&](std::size_t at, unsigned which, std::size_t back) {
        float most = 0;
        for (std::size_t step = 1; step <= back && step <= at; ++step) { most = std::max(most, level(at - step, which)); }
        return most;
    };
    const auto startOf = [&](unsigned which, std::size_t from, std::size_t to, std::size_t back) {
        std::vector<float> leaps(to - from + 1);
        for (std::size_t index = 0; index < leaps.size(); ++index) { leaps[index] = level(from + index, which) - loudestBefore(from + index, which, back); }
        const auto most = *std::max_element(leaps.begin(), leaps.end());
        float loudest = 1.0e-9f;
        for (auto at = from; at <= to + 4; ++at) { loudest = std::max(loudest, level(at, which)); }
        const auto leapt = [&](std::size_t index) { return leaps[index] >= most * .25f; };
        // A held chord's own waves leap too, but little higher than they just have, and fall most of the way back.
        const auto isWave = [&](std::size_t index) {
            const auto at = from + index;
            return level(at, which) <= loudestBefore(at, which, apart) * 1.2f && std::max(level(at + 2, which), level(at + 3, which)) <= level(at, which) - leaps[index] * .6f;
        };
        std::size_t earliest = 0;
        while (earliest + 1 < leaps.size() && !leapt(earliest)) { ++earliest; }
        auto start = earliest;
        while (start < leaps.size() && (!leapt(start) || isWave(start))) { ++start; }
        // Too long after is something else: it was no wave after all.
        if (start == leaps.size() || start > earliest + reach || from + start > frame + (which == 0 ? 6 : 2)) { start = earliest; }
        return Start {from + start, from + earliest, most / loudest};
    };
    const auto first = frame > before ? frame - before : 0;
    const auto body = startOf(part, first, first + before + after, 3);
    auto best = body.at;
    // A bass drum's click comes before its body has got loud: where the middles
    // or highs leap just before the lows do, that is when it is heard to start.
    if (part == 0) {
        const auto from = body.earliest > reach ? body.earliest - reach : 0;
        auto heard = best;
        for (const auto higher : {1u, 2u}) {
            // Louder than for a while: a held bass note clicks at every wave.
            const auto start = startOf(higher, from, best + 1, apart);
            if (start.share >= heardAt) { heard = std::min(heard, start.at); }
        }
        best = heard;
    }
    return static_cast<double>(best) / rate;
}
// How big a strong one is: the middle of the biggest sixth, of eight at least.
// Not from the very start: what is only heard to start there never hits.
inline double typical(const std::vector<Peak>& peaks) {
    std::vector<double> sizes;
    for (const auto& peak : peaks) {
        if (peak.frame >= gap) { sizes.push_back(peak.size); }
    }
    if (sizes.empty()) { return 0; }
    std::sort(sizes.rbegin(), sizes.rend());
    const auto count = std::min(sizes.size(), std::max<std::size_t>(8, sizes.size() / 6));
    return count % 2 == 1 ? sizes[count / 2] : (sizes[count / 2 - 1] + sizes[count / 2]) / 2;
}
// Steady noise and held notes rise a little too: less than this is neither.
inline double least(double low) { return low < 200 ? 7 : 4; }
// Whether so little hits that even the biggest sixth are mostly ripples. If so
// they are taken out, leaving only what is far bigger than they are.
inline bool leaveRare(std::vector<double>& rise, double least) {
    const auto ripple = typical(peaksOf(rise));
    if (ripple >= least) { return false; }
    const auto enough = std::max(least, 3 * ripple);
    for (auto& value : rise) { value = value < enough ? 0 : value; }
    return true;
}
}

// What hits in a range, in order. `sensitivity`: 0 only the strongest, 100
// nearly everything.
inline std::vector<Hit> findHits(const Spectrum& spectrum, const Range& range, double sensitivity) {
    if (spectrum.empty()) { return {}; }
    std::vector<double> rise;
    const auto wide = range.octaves() >= 5;
    // Which part each moment's rise is in, when heard in parts.
    std::vector<Range> thirds;
    std::vector<unsigned char> leading;
    if (!wide) {
        rise = detail::rises(spectrum, range);
        detail::leaveRare(rise, detail::least(range.low));
    } else {
        // Heard in three parts, each against its own strong hits, so a kick
        // counts though nothing moves in the highs.
        struct Part {
            double strong;
            std::vector<double> rise;
        };
        std::vector<Part> parts;
        double top = 0, strongest = 0;
        for (int part = 0; part < 3; ++part) {
            const Range third {range.low * std::pow(2.0, range.octaves() * part / 3), range.low * std::pow(2.0, range.octaves() * (part + 1) / 3) / 1.07};
            auto own = detail::rises(spectrum, third);
            const auto rare = detail::leaveRare(own, detail::least(third.low));
            const auto strong = detail::typical(detail::peaksOf(own));
            thirds.push_back(third);
            parts.push_back({strong >= detail::least(third.low) ? strong : 0, std::move(own)});
            strongest = std::max(strongest, parts.back().strong);
            // A few loud hits don't make those that keep coming in another part too small to count.
            if (!rare) { top = std::max(top, parts.back().strong); }
        }
        if (!(strongest > .5)) { return {}; }
        rise.assign(spectrum.frames, 0.0);
        leading.assign(spectrum.frames, 0);
        for (std::size_t index = 0; index < parts.size(); ++index) {
            const auto& part = parts[index];
            if (!(part.strong > std::max(.5, .35 * top))) { continue; }
            for (std::size_t frame = 0; frame < rise.size(); ++frame) {
                const auto own = 10 * part.rise[frame] / part.strong;
                if (own > rise[frame]) {
                    rise[frame] = own;
                    leading[frame] = static_cast<unsigned char>(index);
                }
            }
        }
    }
    const auto peaks = detail::peaksOf(rise);
    const auto strong = detail::typical(peaks);
    if (peaks.empty() || (!wide && strong < detail::least(range.low))) { return {}; }
    const auto wanted = (sensitivity < 50 ? 1 + (.55 - 1) * sensitivity / 50 : .55 + (.1 - .55) * (sensitivity - 50) / 50) * strong;
    std::vector<Hit> hits;
    for (const auto& peak : peaks) {
        if (peak.size < wanted || !(peak.size > peak.around * 1.5)) { continue; }
        hits.push_back({detail::landing(spectrum, wide ? thirds[leading[peak.frame]] : range, peak.frame), std::min(1.0, peak.size / strong)});
    }
    // In order, and one at a time, wherever each was found to land.
    std::stable_sort(hits.begin(), hits.end(), [](const auto& a, const auto& b) { return a.time < b.time; });
    std::vector<Hit> apart;
    for (const auto& hit : hits) {
        if (!apart.empty() && hit.time - apart.back().time < 1.5 / rate) {
            apart.back().strength = std::max(apart.back().strength, hit.strength);
        } else {
            apart.push_back(hit);
        }
    }
    return apart;
}

// What each hit does, in seconds: up over `rise`, all before it hits, so it is
// at its top as it does; there for `hold`; and down over `fall`. As high as the
// hit is hard, or with `even` all as high as the hardest.
struct HitShape {
    double rise = 0, hold = 0, fall = .28;
    bool even = false;
    // How far up, `since` a hit that goes up to `top`. It gathers speed into the
    // hit, and loses it after.
    double at(double since, double top = 1) const {
        if (since < 0) {
            const auto risen = rise > 0 ? 1 + since / rise : 0.0;
            return risen > 0 ? top * risen * risen : 0;
        }
        const auto left = 1 - (since - std::min(since, hold)) / std::max(.01, fall);
        return left > 0 ? top * left * left : 0;
    }
};

// That at each hit, on the modulators' own grid; the higher where two overlap.
inline std::vector<float> jumpsFrom(const std::vector<Hit>& hits, double duration, const HitShape& shape) {
    std::vector<float> values(static_cast<std::size_t>(std::ceil(std::max(0.0, duration) * rate)) + 2, 0.0f);
    for (const auto& hit : hits) {
        // With no rise, from the first moment at or after it, so it is never
        // seen early.
        for (auto frame = static_cast<std::size_t>(std::ceil(std::max(0.0, (hit.time - shape.rise) * rate - 1.0e-9))); frame < values.size(); ++frame) {
            const auto since = shape.rise > 0 ? static_cast<double>(frame) / rate - hit.time : std::max(0.0, static_cast<double>(frame) / rate - hit.time);
            const auto height = shape.at(since, shape.even ? 1.0 : hit.strength);
            if (since > 0 && height <= 0) { break; }
            values[frame] = std::max(values[frame], static_cast<float>(height));
        }
    }
    return values;
}

// How far into a step, `since` its hit: quick at first, and easing into place.
inline double stepAt(double since, double takes) {
    if (since < 0) { return 0; }
    if (since >= takes) { return 1; }
    const auto left = 1 - since / takes;
    return 1 - left * left * left;
}

// On by one at each hit, however hard, taking `takes` seconds to get there; how
// many there have been, from then on.
inline std::vector<float> stepsFrom(const std::vector<Hit>& hits, double duration, double takes = .15) {
    std::vector<float> values(static_cast<std::size_t>(std::ceil(std::max(0.0, duration) * rate)) + 2, 0.0f);
    std::size_t arrived = 0, begun = 0;
    for (std::size_t frame = 0; frame < values.size(); ++frame) {
        const auto time = static_cast<double>(frame) / rate;
        while (begun < hits.size() && hits[begun].time <= time + 1.0e-9) { ++begun; }
        while (arrived < begun && time - hits[arrived].time >= takes) { ++arrived; }
        auto value = static_cast<double>(arrived);
        for (auto hit = arrived; hit < begun; ++hit) { value += stepAt(time - hits[hit].time, takes); }
        values[frame] = static_cast<float>(value);
    }
    return values;
}
}
