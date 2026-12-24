#pragma once

#include <JuceHeader.h>
#include <algorithm>
#include <cmath>
#include <vector>

namespace motion {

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
    bool operator==(const TimedLine&) const = default;
};

// Lyrics or subtitles: lines with times, in order of their starts. Two may
// overlap, and both show.
struct TimedText {
    std::vector<TimedLine> lines;
    bool operator==(const TimedText&) const = default;

    static constexpr std::size_t mostLines = 5000;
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
}
