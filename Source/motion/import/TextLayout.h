#pragma once

#include "../model/TextSettings.h"
#include <JuceHeader.h>
#include <map>
#include <mutex>
#include <vector>

// Letters set in a text's font, for text and lyrics alike.
namespace motion::textlayout {

// Fonts most computers have, in the order they are tried for a letter the
// text's own font (and what the system falls back to) can't draw.
inline const std::vector<const char*>& stands() {
#if JUCE_MAC
    static const std::vector<const char*> fonts {"Hiragino Sans", "Hiragino Sans GB", "Apple SD Gothic Neo", "STHeiti", "Songti SC", "Arial Unicode MS", "Apple Symbols", "Zapf Dingbats", "Menlo"};
#elif JUCE_WINDOWS
    static const std::vector<const char*> fonts {"Yu Gothic", "Microsoft YaHei", "Microsoft JhengHei", "Malgun Gothic", "Segoe UI Symbol", "Segoe UI Emoji", "Nirmala UI", "Arial Unicode MS"};
#else
    static const std::vector<const char*> fonts {"Noto Sans CJK JP", "Noto Sans CJK SC", "Droid Sans Fallback", "WenQuanYi Micro Hei", "Noto Sans Symbols2", "Noto Sans Symbols", "Noto Emoji", "DejaVu Sans"};
#endif
    return fonts;
}

// Draws nothing by itself, and is meant to: spaces, joiners, the marks that
// only change the letter before them.
inline bool silent(juce::juce_wchar letter) {
    return juce::CharacterFunctions::isWhitespace(letter) || letter < 0x20 || letter == 0xad || (letter >= 0x200b && letter <= 0x200f) || (letter >= 0x2028 && letter <= 0x202e)
        || (letter >= 0x2060 && letter <= 0x206f) || (letter >= 0xfe00 && letter <= 0xfe0f) || letter == 0xfeff || letter == 0x3000 || (letter >= 0xe0000 && letter <= 0xe01ef);
}

// One of them, set as `font` is.
inline juce::Font standIn(const juce::String& name, const juce::Font& font) {
    return juce::Font(juce::FontOptions(name, font.getHeight(), font.getStyleFlags()).withFallbackEnabled(false)).withExtraKerningFactor(font.getExtraKerningFactor());
}

// Which font draws `letter`: the text's own (or what the system finds for it),
// one of the stands-in by name, or nothing.
struct Drawn {
    juce::String family;
    bool any = true;
};
inline Drawn drawnBy(const juce::Font& font, juce::juce_wchar letter) {
    // Plain Latin letters are in every font people set text in.
    if ((letter > 0x20 && letter < 0x7f) || silent(letter)) { return {}; }
    static std::mutex mutex;
    static std::map<std::pair<juce::String, juce::juce_wchar>, Drawn> known;
    const auto key = std::pair {font.getTypefaceName() + "/" + font.getTypefaceStyle(), letter};
    const std::lock_guard lock(mutex);
    const auto found = known.find(key);
    if (found != known.end()) { return found->second; }
    const auto draws = [letter](const juce::Font& candidate) {
        juce::GlyphArrangement one;
        juce::Path path;
        one.addLineOfText(candidate, juce::String::charToString(letter), 0, 0);
        one.createPath(path);
        // A colour emoji has an outline in name only: two dots.
        return path.getLength() > 0;
    };
    Drawn result;
    if (!draws(font)) {
        result.any = false;
        for (const auto* name : stands()) {
            // Its own letter, not the box it shows for one it hasn't got.
            const auto stand = standIn(name, font);
            const auto typeface = stand.getTypefacePtr();
            if (typeface != nullptr && typeface->getNominalGlyphForCodepoint(letter).has_value() && draws(stand)) {
                result = {name, true};
                break;
            }
        }
    }
    known.emplace(key, result);
    return result;
}

// One row of text along a baseline from the left, as the font sets it; letters
// it can't draw come from a font that can. Those nothing here can draw are
// left out, and added to `missing` once each.
inline juce::GlyphArrangement row(const juce::Font& font, const juce::String& text, juce::String* missing = nullptr) {
    juce::GlyphArrangement glyphs;
    float x = 0;
    juce::String run, family;
    const auto place = [&] {
        if (run.isEmpty()) { return; }
        const auto set = family.isNotEmpty() ? standIn(family, font) : font;
        const auto first = glyphs.getNumGlyphs();
        glyphs.addLineOfText(set, run, x, 0);
        x = first < glyphs.getNumGlyphs() ? glyphs.getBoundingBox(first, glyphs.getNumGlyphs() - first, true).getRight() : x;
        run.clear();
    };
    for (auto letters = text.getCharPointer(); !letters.isEmpty();) {
        const auto letter = letters.getAndAdvance();
        const auto drawn = drawnBy(font, letter);
        if (!drawn.any) {
            if (missing != nullptr && !missing->containsChar(letter)) { *missing += juce::String::charToString(letter); }
            continue;
        }
        // What says nothing by itself stays with the run it is in.
        if (!silent(letter) && drawn.family != family) {
            place();
            family = drawn.family;
        }
        run += juce::String::charToString(letter);
    }
    place();
    return glyphs;
}

// Letters written without spaces between words.
inline bool unspaced(juce::juce_wchar letter) {
    return (letter >= 0x3040 && letter <= 0x30ff) || (letter >= 0x3400 && letter <= 0x9fff) || (letter >= 0xf900 && letter <= 0xfaff) || (letter >= 0x20000 && letter <= 0x3ffff);
}
// Written from right to left: Hebrew, Arabic and the like.
inline bool leftwards(juce::juce_wchar letter) { return (letter >= 0x590 && letter <= 0x8ff) || (letter >= 0xfb1d && letter <= 0xfdff) || (letter >= 0xfe70 && letter <= 0xfeff); }

// Which letter of a line each one drawn is, and which its word starts at.
struct Place {
    int letter = 0, word = 0;
};
// The places of `row`'s letters, set as `glyphs`, which starts at or after
// `from` in `line`; `from` is then where it ends.
inline std::vector<Place> placesOf(const juce::GlyphArrangement& glyphs, const juce::String& row, const juce::String& line, int& from) {
    struct Word {
        int start = 0;
        juce::String text;
    };
    std::vector<Word> words;
    auto right = false;
    for (const auto& text : juce::StringArray::fromTokens(row, " \t", "")) {
        if (text.isEmpty()) { continue; }
        const auto found = line.indexOf(from, text);
        const auto start = found >= 0 ? found : from;
        from = std::min(line.length(), start + text.length());
        right = right || leftwards(text[0]);
        words.push_back({start, text});
    }
    // The letters drawn between one space and the next.
    std::vector<std::vector<bool>> drawn;
    auto apart = true;
    for (int index = 0; index < glyphs.getNumGlyphs(); ++index) {
        const auto& glyph = glyphs.getGlyph(index);
        if (glyph.isWhitespace()) {
            apart = true;
            continue;
        }
        if (apart) { drawn.emplace_back(); }
        apart = false;
        juce::Path outline;
        glyph.createPath(outline);
        drawn.back().push_back(!outline.isEmpty());
    }
    std::vector<Place> places;
    for (std::size_t group = 0; group < drawn.size(); ++group) {
        // As many as there are words, unless some couldn't be drawn.
        const auto nth = right ? drawn.size() - 1 - group : group;
        const auto* word = words.empty() ? nullptr : &words[std::min(nth, words.size() - 1)];
        const auto count = static_cast<int>(drawn[group].size());
        for (int index = 0; index < count; ++index) {
            if (!drawn[group][static_cast<std::size_t>(index)]) { continue; }
            const auto along = right ? count - 1 - index : index;
            const auto letter = word == nullptr ? 0 : word->start + along * word->text.length() / count;
            places.push_back({letter, word == nullptr ? 0 : unspaced(line[letter]) ? letter : word->start});
        }
    }
    return places;
}

// Rows broken so none has over `wrap` letters where it can be helped: between
// words, or anywhere among letters written without spaces.
inline juce::StringArray wrapped(const juce::StringArray& lines, int wrap) {
    if (wrap <= 0) { return lines; }
    juce::StringArray rows;
    for (const auto& line : lines) {
        auto rest = line.trimEnd();
        while (rest.length() > wrap) {
            int cut = -1;
            // The last place it may break, a letter past the end at most: a space there is dropped.
            for (int index = std::min(wrap, rest.length() - 1); index > 0 && cut < 0; --index) {
                if (juce::CharacterFunctions::isWhitespace(rest[index]) || (index < wrap + 1 && index > 0 && (unspaced(rest[index]) && unspaced(rest[index - 1])))) { cut = index; }
            }
            // One long word is left whole: up to where it ends.
            for (int index = wrap; index < rest.length() && cut < 0; ++index) {
                if (juce::CharacterFunctions::isWhitespace(rest[index])) { cut = index; }
            }
            if (cut < 0) { break; }
            rows.add(rest.substring(0, cut).trimEnd());
            rest = rest.substring(cut).trimStart();
        }
        rows.add(rest);
    }
    return rows;
}

// As few rows as `wrap` allows, broken so they are as even as they can be: never
// a word left on its own under a full row when two halves would do.
inline juce::StringArray balanced(const juce::String& line, int wrap) {
    auto rows = wrapped({line}, wrap);
    if (rows.size() < 2) { return rows; }
    for (auto less = wrap - 1; less > 0; --less) {
        auto even = wrapped({line}, less);
        if (even.size() > rows.size()) { break; }
        rows = std::move(even);
    }
    return rows;
}

// Where a row starts, by its alignment: left, centred or right on 0.
inline float offset(const juce::GlyphArrangement& glyphs, int alignment) {
    if (glyphs.getNumGlyphs() == 0) { return 0; }
    const auto width = glyphs.getBoundingBox(0, glyphs.getNumGlyphs(), true).getWidth();
    return alignment == 1 ? -0.5f * width : alignment == 2 ? -width : 0.0f;
}

// A row whose words may each be set their own way, `parts` counted from its
// first letter.
inline juce::GlyphArrangement row(const TextSettings& settings, float height, const juce::String& text, const StyledParts& parts, juce::String* missing = nullptr) {
    if (parts.empty()) { return row(settings.font(height), text, missing); }
    std::vector<std::pair<juce::Range<int>, LetterStyle>> stretches;
    styled::eachStretch(parts, 0, text.length(), [&](int from, int to, const LetterStyle& look) { stretches.push_back({{from, to}, look}); });
    // What is read from the right has its first words there.
    const auto* letters = text.toUTF32().getAddress();
    if (std::any_of(letters, letters + text.length(), [](auto letter) { return leftwards(static_cast<juce::juce_wchar>(letter)); })) { std::reverse(stretches.begin(), stretches.end()); }
    juce::GlyphArrangement all;
    float x = 0;
    for (const auto& [range, look] : stretches) {
        auto glyphs = row(settings.font(height, look), text.substring(range.getStart(), range.getEnd()), missing);
        if (glyphs.getNumGlyphs() == 0) { continue; }
        glyphs.moveRangeOfGlyphs(0, glyphs.getNumGlyphs(), x, 0);
        x = glyphs.getBoundingBox(0, glyphs.getNumGlyphs(), true).getRight();
        all.addGlyphArrangement(glyphs);
    }
    return all;
}

// How tall a row is beside a plain one: as its biggest letters.
inline float tallness(const juce::String& text, const StyledParts& parts) {
    double most = 0;
    styled::eachStretch(parts, 0, text.length(), [&](int from, int to, const LetterStyle& look) {
        if (text.substring(from, to).trim().isNotEmpty()) { most = std::max(most, look.size); }
    });
    return most > 0 ? static_cast<float>(most) : 1.0f;
}

// `wrap` for a line whose words may be bigger or smaller: bigger, it breaks
// sooner, and is about as wide.
inline int wrapFor(int wrap, const juce::String& line, const StyledParts& parts) {
    if (wrap <= 0 || parts.empty() || line.isEmpty()) { return wrap; }
    double sizes = 0;
    styled::eachStretch(parts, 0, line.length(), [&](int from, int to, const LetterStyle& look) { sizes += look.size * (to - from); });
    return std::max(1, static_cast<int>(std::floor(wrap * line.length() / sizes + 1.0e-6)));
}

// Calls `each(row, parts)` for each row of `written` as `wrap` breaks it, with
// how its words are set. `parts` is counted from the first letter of `written`.
template <typename Break, typename Each>
void eachRow(const juce::String& written, const StyledParts& parts, int wrap, Break&& broken, Each&& each) {
    juce::StringArray lines;
    lines.addLines(written);
    int from = 0;
    for (const auto& line : lines) {
        const auto start = parts.empty() || line.isEmpty() ? from : std::max(from, written.indexOf(from, line));
        const auto own = styled::within(parts, start, start + line.length());
        from = start + line.length();
        int at = 0;
        for (const auto& text : broken(line, wrapFor(wrap, line, own))) {
            const auto first = own.empty() || text.isEmpty() ? at : std::max(at, line.indexOf(at, text));
            at = first + text.length();
            each(text, styled::within(own, first, at));
        }
    }
}

// A text's rows, one under another, each as tall as its biggest letters.
inline juce::GlyphArrangement rows(const TextSettings& settings, const juce::String& written, float height, juce::String* missing = nullptr) {
    const auto font = settings.font(height);
    const auto above = font.getAscent() / font.getHeight();
    juce::GlyphArrangement all;
    float baseline = 0, last = 0;
    eachRow(written, settings.parts, settings.wrap, [](const juce::String& line, int wrap) { return wrapped({line}, wrap); }, [&](const juce::String& text, const StyledParts& parts) {
        const auto tall = tallness(text, parts);
        // What is under the last row's letters, and over this one's.
        if (last > 0) { baseline += font.getHeight() * static_cast<float>(settings.lineSpacing) * (last * (1 - above) + tall * above); }
        last = tall;
        auto glyphs = row(settings, height, text, parts, missing);
        glyphs.moveRangeOfGlyphs(0, glyphs.getNumGlyphs(), offset(glyphs, settings.alignment), baseline);
        all.addGlyphArrangement(glyphs);
    });
    return all;
}

// "Nothing here can draw 😀 or ☕": what to say of letters left out.
inline juce::String missingMessage(const juce::String& missing) {
    if (missing.isEmpty()) { return {}; }
    juce::StringArray letters;
    for (auto at = missing.getCharPointer(); !at.isEmpty() && letters.size() < 5;) { letters.add(juce::String::charToString(at.getAndAdvance())); }
    const auto more = missing.length() - letters.size();
    if (more > 0) { return letters.joinIntoString(" ") + " and " + juce::String(more) + " more can't be drawn as lines, so " + "they're left out."; }
    const auto last = letters[letters.size() - 1];
    letters.remove(letters.size() - 1);
    return (letters.isEmpty() ? last : letters.joinIntoString(", ") + " and " + last) + " can't be drawn as lines, so " + (letters.isEmpty() ? "it's" : "they're") + " left out.";
}
}
