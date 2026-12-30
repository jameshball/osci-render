#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace motion {
// Much of the world types 8,5 for 8.5: wherever a number or time is typed, one
// comma reads as its decimal point. Not where it could as well part thousands
// (1,500 is 1500 to some, 1.5 to others): that isn't guessed, but asked again.
struct DecimalComma {
    // `text` with its comma as a point; as it is without one; none when a comma
    // there can't be read.
    static std::optional<std::string> read(std::string_view text) {
        const auto comma = text.find(',');
        if (comma == std::string_view::npos) { return std::string(text); }
        if (text.find(',', comma + 1) != std::string_view::npos || text.find('.') != std::string_view::npos || partsThousands(text)) { return std::nullopt; }
        auto result = std::string(text);
        result[comma] = '.';
        return result;
    }
    // How to say it so it can only mean one thing ("Type 1500 or 1.5"); empty
    // when that isn't what is wrong with `text`.
    static std::string help(std::string_view text) {
        if (!partsThousands(text)) { return {}; }
        const auto comma = text.find(',');
        auto from = comma, to = comma + 4;
        while (from > 0 && digit(text[from - 1])) { --from; }
        if (from > 0 && text[from - 1] == '-') { --from; }
        const auto whole = std::string(text.substr(from, comma - from)), rest = std::string(text.substr(comma + 1, to - comma - 1));
        const auto last = rest.find_last_not_of('0');
        return "Type " + whole + rest + " or " + whole + (last == std::string::npos ? "" : "." + rest.substr(0, last + 1));
    }

private:
    static bool digit(char c) { return c >= '0' && c <= '9'; }
    // One comma, up to three digits before it, the first not 0, and exactly
    // three after; in no time with a colon, whose seconds stay below 60.
    static bool partsThousands(std::string_view text) {
        const auto comma = text.find(',');
        if (comma == std::string_view::npos || text.find_first_of(",.:", comma + 1) != std::string_view::npos || text.substr(0, comma).find_first_of(".:") != std::string_view::npos) { return false; }
        std::size_t before = 0, after = 0;
        while (before < comma && digit(text[comma - before - 1])) { ++before; }
        while (comma + after + 1 < text.size() && digit(text[comma + after + 1])) { ++after; }
        return before >= 1 && before <= 3 && text[comma - before] != '0' && after == 3;
    }
};
}
