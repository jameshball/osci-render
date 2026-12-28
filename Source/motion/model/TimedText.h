#pragma once

#include "TextStyles.h"
#include <JuceHeader.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <numeric>
#include <vector>

namespace motion::timedtext {
// What a source of lyrics or subtitles is kept as, whatever file it came from.
inline const juce::String extension = ".lyrics";
}

namespace motion {
class PreparedSource;

// Words shown for a while: a line of a song or a subtitle.
struct TimedLine {
    double start = 0, end = 0;
    // One row, or several with a new line between.
    juce::String text;
    // When each word is sung, where the file says: from which letter of
    // `text`, and at what time. In order.
    struct Sung {
        int letter = 0;
        double time = 0;
        bool operator==(const Sung&) const = default;
    };
    std::vector<Sung> sung;
    // Words of it with a font, style or size of their own.
    StyledParts parts;
    // When a letter of a word is: as the file says, or with no times in it, as
    // if the words took as long as they are, one after another. `letters`: how
    // long `text` is.
    double sungAt(int letter, int word, int letters) const {
        if (sung.empty()) { return start + (end - start) * word / std::max(1, letters); }
        const auto after = std::upper_bound(sung.begin(), sung.end(), letter, [](int value, const Sung& each) { return value < each.letter; });
        return after == sung.begin() ? start : after[-1].time;
    }
    bool operator==(const TimedLine&) const = default;
};

// Lyrics or subtitles: lines with times, in order of their starts. Two may
// overlap, and both show.
struct TimedText {
    std::vector<TimedLine> lines;
    bool operator==(const TimedText&) const = default;

    static constexpr std::size_t mostLines = 5000;
    // The most letters in one: far more is a file that lost its line endings.
    static constexpr int longestLine = 2000;
    // The least time a line shows for.
    static constexpr double shortest = 0.05;

    bool empty() const { return lines.empty(); }
    double end() const {
        double latest = 0;
        for (const auto& line : lines) { latest = std::max(latest, line.end); }
        return latest;
    }
    bool hasSungWords() const {
        return std::any_of(lines.begin(), lines.end(), [](const auto& line) { return !line.sung.empty(); });
    }
    void sort() {
        std::stable_sort(lines.begin(), lines.end(), [](const auto& a, const auto& b) { return a.start < b.start; });
    }
};

// Lines after a change to when they show: which each was before, and where
// the one changed is now.
struct ArrangedLines {
    TimedText text;
    std::vector<std::size_t> from;
    std::size_t index = 0;
};
// Lines that show together, and for how long, as they are drawn.
struct LyricPicture {
    double start = 0, end = 0;
    // Which lines, by their order.
    std::vector<std::size_t> lines;
    std::shared_ptr<const PreparedSource> source;
    // Where each letter is in it, in the order they are read.
    std::shared_ptr<const std::vector<juce::Rectangle<float>>> letters;
    // When each is sung.
    std::shared_ptr<const std::vector<double>> sung;
};

enum class LinePart { whole, start, end };

// Line `index` moved by `delta` seconds, or only its start or end. It stops at
// the lines either side and at `first` and `last`, but passes over lines it
// already shares time with. To the thousandth, as lines are kept.
inline ArrangedLines shiftLine(const TimedText& text, std::size_t index, LinePart part, double delta, double first, double last) {
    ArrangedLines result {text, {}, index};
    auto& line = result.text.lines[index];
    constexpr auto touching = 1.0e-6;
    auto low = std::max(0.0, std::min(first, line.start)), high = std::max(last, line.end);
    for (std::size_t other = 0; other < text.lines.size(); ++other) {
        if (other == index) { continue; }
        if (text.lines[other].end <= line.start + touching) {
            low = std::max(low, text.lines[other].end);
        } else if (text.lines[other].start >= line.end - touching) {
            high = std::min(high, text.lines[other].start);
        }
    }
    const auto kept = [](double time) { return std::round(time * 1000) / 1000; };
    if (part == LinePart::whole) {
        const auto length = line.end - line.start;
        const auto start = kept(std::max(low, std::min(line.start + delta, high - length)));
        for (auto& word : line.sung) { word.time = kept(word.time + start - line.start); }
        line.start = start;
        line.end = kept(start + length);
    } else if (part == LinePart::start) {
        line.start = kept(std::max(low, std::min(line.start + delta, line.end - TimedText::shortest)));
    } else {
        line.end = kept(std::min(high, std::max(line.end + delta, line.start + TimedText::shortest)));
    }
    result.from.resize(text.lines.size());
    std::iota(result.from.begin(), result.from.end(), std::size_t {0});
    std::stable_sort(result.from.begin(), result.from.end(), [&](auto a, auto b) { return result.text.lines[a].start < result.text.lines[b].start; });
    TimedText ordered;
    for (std::size_t at = 0; at < result.from.size(); ++at) {
        ordered.lines.push_back(result.text.lines[result.from[at]]);
        if (result.from[at] == index) { result.index = at; }
    }
    result.text = std::move(ordered);
    return result;
}
inline ArrangedLines withoutLine(const TimedText& text, std::size_t index) {
    ArrangedLines result;
    for (std::size_t at = 0; at < text.lines.size(); ++at) {
        if (at == index) { continue; }
        result.text.lines.push_back(text.lines[at]);
        result.from.push_back(at);
    }
    return result;
}
}
