#pragma once

#include <JuceHeader.h>
#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

namespace motion {
// How some letters are set, where that differs from the rest of their text.
struct LetterStyle {
    std::optional<juce::String> family; // Empty: the default font.
    static constexpr int bold = 1, italic = 2;
    std::optional<int> style; // Those bits, as TextSettings has them.
    double size = 1; // Beside the rest of the text.
    static constexpr double smallest = .25, largest = 4;

    bool operator==(const LetterStyle&) const = default;
    bool plain() const { return !family.has_value() && !style.has_value() && size == 1; }
    bool valid() const {
        return std::isfinite(size) && size >= smallest && size <= largest && (!family.has_value() || family->length() <= 256)
            && (!style.has_value() || (*style >= 0 && *style <= (bold | italic)));
    }
};

// Letters in a row that are set alike, by where they are in their text.
struct StyledPart {
    int start = 0, length = 0;
    LetterStyle look;
    int end() const { return start + length; }
    bool operator==(const StyledPart&) const = default;
};
using StyledParts = std::vector<StyledPart>; // In order, none over another, none plain.

namespace styled {
inline constexpr std::size_t mostParts = 4096;

inline LetterStyle lookAt(const StyledParts& parts, int letter) {
    const auto found = std::find_if(parts.begin(), parts.end(), [letter](const auto& part) { return letter >= part.start && letter < part.end(); });
    return found == parts.end() ? LetterStyle {} : found->look;
}

// In order and as few as say the same.
inline StyledParts tidied(StyledParts parts) {
    std::erase_if(parts, [](const auto& part) { return part.length <= 0 || part.look.plain(); });
    std::stable_sort(parts.begin(), parts.end(), [](const auto& a, const auto& b) { return a.start < b.start; });
    StyledParts tidy;
    for (auto& part : parts) {
        if (!tidy.empty() && part.start < tidy.back().end()) {
            part.length = part.end() - tidy.back().end();
            part.start = tidy.back().end();
            if (part.length <= 0) { continue; }
        }
        if (!tidy.empty() && tidy.back().end() == part.start && tidy.back().look == part.look) {
            tidy.back().length += part.length;
        } else {
            tidy.push_back(std::move(part));
        }
    }
    return tidy;
}

// Calls `each(start, end, look)` for every stretch of letters from `start` to
// `end` that is set alike, plain ones too.
template <typename Each>
void eachStretch(const StyledParts& parts, int start, int end, Each&& each) {
    auto at = start;
    for (const auto& part : parts) {
        if (part.end() <= at) { continue; }
        if (part.start >= end) { break; }
        if (part.start > at) { each(at, part.start, LetterStyle {}); }
        const auto from = std::max(at, part.start), to = std::min(end, part.end());
        each(from, to, part.look);
        at = to;
    }
    if (at < end) { each(at, end, LetterStyle {}); }
}

// Letters `start` to `end` changed by `change(look)`.
template <typename Change>
StyledParts restyled(const StyledParts& parts, int start, int end, Change&& change) {
    StyledParts made;
    for (const auto& part : parts) {
        made.push_back({part.start, std::min(part.end(), start) - part.start, part.look});
        made.push_back({std::max(part.start, end), part.end() - std::max(part.start, end), part.look});
    }
    eachStretch(parts, start, end, [&](int from, int to, LetterStyle look) {
        change(look);
        made.push_back({from, to - from, look});
    });
    return tidied(std::move(made));
}

// How letters put at `at`, in place of the `removed` there, are set: as those
// were, or as the one before.
inline LetterStyle lookForNew(const StyledParts& parts, int at, int removed) { return removed > 0 ? lookAt(parts, at) : at > 0 ? lookAt(parts, at - 1) : LetterStyle {}; }

// After `inserted` letters take the place of the `removed` at `at`.
inline StyledParts edited(const StyledParts& parts, int at, int removed, int inserted) {
    StyledParts made;
    const auto look = lookForNew(parts, at, removed);
    const auto moved = inserted - removed;
    for (const auto& part : parts) {
        made.push_back({part.start, std::min(part.end(), at) - part.start, part.look});
        const auto after = std::max(part.start, at + removed);
        made.push_back({after + moved, part.end() - after, part.look});
    }
    made.push_back({at, inserted, look});
    return tidied(std::move(made));
}

// Those of letters `start` to `end`, counted from `start`.
inline StyledParts within(const StyledParts& parts, int start, int end) {
    StyledParts made;
    for (const auto& part : parts) {
        const auto from = std::max(part.start, start), to = std::min(part.end(), end);
        if (to > from) { made.push_back({from - start, to - from, part.look}); }
    }
    return made;
}

inline bool valid(const StyledParts& parts) {
    int at = 0;
    return parts.size() <= mostParts && std::all_of(parts.begin(), parts.end(), [&at](const auto& part) {
        const auto good = part.start >= at && part.length > 0 && part.length <= 1 << 20 && part.start <= 1 << 24 && part.look.valid();
        at = part.end();
        return good;
    });
}
}
}
