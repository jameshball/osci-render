#include "TimedTextFiles.h"
#include <map>

namespace motion::timedtext {
namespace {
// A line without an end (.lrc has none) shows until the next, and no longer
// than this.
constexpr double longestOpenLine = 8;

bool digit(juce::juce_wchar letter) { return letter >= '0' && letter <= '9'; }

juce::StringArray linesOf(const juce::String& text) {
    juce::StringArray lines;
    lines.addLines(text);
    return lines;
}

// The mark that starts words set as `look`: <font face="Georgia" size="160%" style="bold">.
juce::String markFor(const LetterStyle& look) {
    juce::String mark = "<font";
    if (look.family.has_value()) { mark << " face=\"" << look.family->removeCharacters("\"<>") << "\""; }
    if (look.size != 1) { mark << " size=\"" << juce::String(std::round(look.size * 1000) / 10) << "%\""; }
    if (look.style.has_value()) {
        juce::StringArray names;
        if ((*look.style & LetterStyle::bold) != 0) { names.add("bold"); }
        if ((*look.style & LetterStyle::italic) != 0) { names.add("italic"); }
        mark << " style=\"" << (names.isEmpty() ? juce::String("plain") : names.joinIntoString(" ")) << "\"";
    }
    return mark + ">";
}
const juce::String markEnd = "</font>";

// What such a mark says. `fonts`: whether its font is wanted (subtitle files
// name ones meant for a television).
LetterStyle lookFrom(const juce::String& mark, bool fonts) {
    LetterStyle look;
    const auto value = [&mark](const char* name) {
        const auto after = mark.fromFirstOccurrenceOf(juce::String(" ") + name + "=", false, true);
        return after.startsWithChar('"') ? after.substring(1).upToFirstOccurrenceOf("\"", false, false) : after.upToFirstOccurrenceOf(" ", false, false);
    };
    if (fonts && mark.containsIgnoreCase(" face=")) { look.family = value("face").substring(0, 256); }
    const auto size = value("size");
    if (size.endsWithChar('%') && size.getDoubleValue() > 0) { look.size = std::clamp(size.getDoubleValue() / 100, LetterStyle::smallest, LetterStyle::largest); }
    const auto style = value("style");
    if (style.isNotEmpty()) { look.style = (style.containsIgnoreCase("bold") ? LetterStyle::bold : 0) | (style.containsIgnoreCase("italic") ? LetterStyle::italic : 0); }
    return look;
}

// The styles marks open and close as a line is read, one inside another.
class Marks {
public:
    explicit Marks(bool fonts) : fonts(fonts) {}
    // Takes a mark at letter `at` of `parts`' text; false when it isn't one.
    bool take(const juce::String& mark, int at, StyledParts& parts) {
        const auto whole = mark.trim().toLowerCase();
        const auto closing = whole.startsWithChar('/');
        // <b> and <i> say nothing more: "<i am here>" is words.
        const auto kind = whole.startsWith("font ") ? juce::String("font") : closing ? whole.substring(1) : whole;
        if (kind != "b" && kind != "i" && kind != "font") { return false; }
        finish(at, parts);
        if (closing) {
            const auto found = std::find_if(open.rbegin(), open.rend(), [&kind](const auto& each) { return each.first == kind; });
            if (found != open.rend()) { open.erase(std::next(found).base()); }
        } else {
            auto look = current();
            if (kind == "font") {
                const auto own = lookFrom(mark, fonts);
                if (own.family.has_value()) { look.family = own.family; }
                if (own.style.has_value()) { look.style = own.style; }
                look.size = std::clamp(own.size * look.size, LetterStyle::smallest, LetterStyle::largest);
            } else {
                look.style = look.style.value_or(0) | (kind == "b" ? LetterStyle::bold : LetterStyle::italic);
            }
            open.emplace_back(kind, look);
        }
        from = at;
        return true;
    }
    void finish(int at, StyledParts& parts) {
        if (!open.empty() && at > from) { parts.push_back({from, at - from, current()}); }
        from = at;
    }

private:
    LetterStyle current() const { return open.empty() ? LetterStyle {} : open.back().second; }
    bool fonts;
    int from = 0;
    std::vector<std::pair<juce::String, LetterStyle>> open;
};

// Rows trimmed, blank ones gone, the sung words' letters moved with them, and
// the styled ones'.
void tidy(TimedLine& line) {
    juce::String text;
    std::vector<TimedLine::Sung> sung;
    StyledParts parts;
    std::optional<double> next;
    int at = 0;
    for (const auto& row : juce::StringArray::fromTokens(line.text, "\n", "")) {
        const auto lead = row.length() - row.trimStart().length();
        const auto kept = row.trim();
        const auto before = text.isEmpty() ? 0 : text.length() + 1;
        const auto held = std::exchange(next, std::nullopt);
        for (const auto& word : line.sung) {
            if (word.letter < at || word.letter > at + row.length()) { continue; }
            // A time after a row's last word is the next row's, or says when
            // that word stops: it's no word of its own.
            const auto letter = word.letter - at - lead;
            if (letter < kept.length()) { sung.push_back({before + std::max(letter, 0), word.time}); } else { next = word.time; }
        }
        // The row's own first, where its first word has one.
        if (held.has_value() && kept.isNotEmpty()) { sung.push_back({before, *held}); }
        if (kept.isEmpty() && !next.has_value()) { next = held; }
        for (auto part : styled::within(line.parts, at + lead, at + lead + kept.length())) {
            part.start += before;
            parts.push_back(std::move(part));
        }
        if (kept.isNotEmpty()) { text << (text.isEmpty() ? "" : "\n") << kept; }
        at += row.length() + 1;
    }
    // One time for one letter, in order: the first said.
    std::stable_sort(sung.begin(), sung.end(), [](const auto& a, const auto& b) { return a.letter < b.letter; });
    sung.erase(std::unique(sung.begin(), sung.end(), [](const auto& a, const auto& b) { return a.letter == b.letter; }), sung.end());
    line.text = text;
    line.sung = std::move(sung);
    line.parts = styled::tidied(std::move(parts));
}

// The lines in order and usable, or why there are none.
Read finished(TimedText text, int unread, const juce::String& kind) {
    std::erase_if(text.lines, [](const auto& line) { return line.text.isEmpty(); });
    for (auto& line : text.lines) {
        line.start = std::max(0.0, line.start);
        line.end = std::max(line.end, line.start + TimedText::shortest);
    }
    if (std::any_of(text.lines.begin(), text.lines.end(), [](const auto& line) { return line.text.length() > TimedText::longestLine; })) {
        return {{}, unread, "One line of this has over " + juce::String(TimedText::longestLine) + " letters. Split it into shorter ones."};
    }
    text.sort();
    if (text.empty()) { return {{}, unread, "No lines with times in this " + kind + " file."}; }
    if (text.lines.size() > TimedText::mostLines) { return {{}, unread, "This has over " + juce::String(static_cast<int>(TimedText::mostLines)) + " lines. Split it into shorter files."}; }
    return {std::move(text), unread, {}};
}

// A line with its marks, each letter as quick to reach as the first: a drawing
// in one can run to a million.
class Marked {
public:
    explicit Marked(const juce::String& text) {
        letters.reserve(static_cast<std::size_t>(text.length()));
        for (auto at = text.getCharPointer(); !at.isEmpty();) { letters.push_back(at.getAndAdvance()); }
    }
    int length() const { return static_cast<int>(letters.size()); }
    juce::juce_wchar operator[](int index) const { return letters[static_cast<std::size_t>(index)]; }
    int indexOfChar(int from, juce::juce_wchar letter) const {
        const auto found = std::find(letters.begin() + from, letters.end(), letter);
        return found != letters.end() ? static_cast<int>(found - letters.begin()) : -1;
    }
    juce::String substring(int from, int to) const {
        const auto end = std::min(to, length());
        return from < end ? juce::String(juce::CharPointer_UTF32(letters.data() + from), static_cast<std::size_t>(end - from)) : juce::String();
    }

private:
    std::vector<juce::juce_wchar> letters;
};

// What HTML means by the letters between & and ; ("amp", "#39", "#x266a");
// none for what it doesn't spell.
std::optional<juce::String> spelledOut(const juce::String& name) {
    if (name.startsWithChar('#')) {
        const auto hex = name.length() > 1 && (name[1] == 'x' || name[1] == 'X');
        const auto digits = name.substring(hex ? 2 : 1);
        if (digits.isEmpty() || !digits.containsOnly(hex ? "0123456789abcdefABCDEF" : "0123456789")) { return std::nullopt; }
        const auto letter = hex ? digits.getHexValue32() : digits.getIntValue();
        // Not a control character, half of a pair, or past the last letter there is.
        if (letter < 32 || (letter >= 0xd800 && letter < 0xe000) || letter > 0x10ffff) { return std::nullopt; }
        return juce::String::charToString(static_cast<juce::juce_wchar>(letter));
    }
    static const std::map<juce::String, const char*> known {
        {"amp", "&"}, {"lt", "<"}, {"gt", ">"}, {"quot", "\""}, {"apos", "'"}, {"nbsp", " "}, {"lrm", ""}, {"rlm", ""}, {"shy", ""},
        {"hellip", "\xe2\x80\xa6"}, {"mdash", "\xe2\x80\x94"}, {"ndash", "\xe2\x80\x93"}, {"lsquo", "\xe2\x80\x98"}, {"rsquo", "\xe2\x80\x99"}, {"ldquo", "\xe2\x80\x9c"}, {"rdquo", "\xe2\x80\x9d"},
        {"laquo", "\xc2\xab"}, {"raquo", "\xc2\xbb"}, {"iexcl", "\xc2\xa1"}, {"iquest", "\xc2\xbf"}, {"copy", "\xc2\xa9"}, {"deg", "\xc2\xb0"},
        {"agrave", "\xc3\xa0"}, {"aacute", "\xc3\xa1"}, {"acirc", "\xc3\xa2"}, {"atilde", "\xc3\xa3"}, {"auml", "\xc3\xa4"}, {"aring", "\xc3\xa5"}, {"aelig", "\xc3\xa6"}, {"ccedil", "\xc3\xa7"},
        {"egrave", "\xc3\xa8"}, {"eacute", "\xc3\xa9"}, {"ecirc", "\xc3\xaa"}, {"euml", "\xc3\xab"}, {"igrave", "\xc3\xac"}, {"iacute", "\xc3\xad"}, {"icirc", "\xc3\xae"}, {"iuml", "\xc3\xaf"},
        {"ntilde", "\xc3\xb1"}, {"ograve", "\xc3\xb2"}, {"oacute", "\xc3\xb3"}, {"ocirc", "\xc3\xb4"}, {"otilde", "\xc3\xb5"}, {"ouml", "\xc3\xb6"}, {"oslash", "\xc3\xb8"},
        {"ugrave", "\xc3\xb9"}, {"uacute", "\xc3\xba"}, {"ucirc", "\xc3\xbb"}, {"uuml", "\xc3\xbc"}, {"szlig", "\xc3\x9f"}};
    const auto found = known.find(name);
    if (found != known.end()) { return juce::String::fromUTF8(found->second); }
    // A capital's name is its letter's with a capital first: Eacute.
    const auto lower = known.find(name.toLowerCase());
    if (lower == known.end()) { return std::nullopt; }
    // The capitals come 32 before, whatever the computer's language is.
    const auto letter = juce::String::fromUTF8(lower->second);
    const auto accented = letter.length() == 1 && letter[0] >= 0xe0 && letter[0] <= 0xfe;
    return accented ? juce::String::charToString(letter[0] - 32) : letter;
}

// Tags such as <v Ann> and {\an8} gone, and the few letters HTML spells out; a
// tag that is a time says when the word after it is sung, and <b>, <i> and
// <font> how words are set.
void readMarked(const juce::String& text, TimedLine& line, bool braces) {
    const Marked marked(text);
    Marks marks(!braces);
    marks.finish(line.text.length(), line.parts);
    auto written = line.text.length();
    for (int index = 0; index < marked.length();) {
        const auto letter = marked[index];
        const auto closing = letter == '<' ? '>' : braces && letter == '{' ? '}' : 0;
        const auto close = closing != 0 ? marked.indexOfChar(index, static_cast<juce::juce_wchar>(closing)) : -1;
        const auto next = index + 1 < marked.length() ? marked[index + 1] : juce::juce_wchar {0};
        // "<3" is a heart, not a tag.
        if (close > index && (letter == '{' || digit(next) || next == '/' || juce::CharacterFunctions::isLetter(next))) {
            const auto inside = marked.substring(index + 1, close);
            const auto time = letter == '<' && digit(next) ? parseTime(inside) : std::nullopt;
            if (time.has_value() || !digit(next) || letter == '{') {
                if (time.has_value()) {
                    line.sung.push_back({line.text.length(), *time});
                } else if (letter == '<') {
                    marks.take(inside, line.text.length(), line.parts);
                }
                index = close + 1;
                continue;
            }
        }
        if (letter == '&') {
            const auto end = marked.indexOfChar(index, ';');
            const auto meant = end > index + 1 && end - index < 10 ? spelledOut(marked.substring(index + 1, end)) : std::nullopt;
            if (meant.has_value()) {
                line.text << *meant;
                written += meant->length();
                index = end + 1;
                continue;
            }
        }
        line.text << juce::String::charToString(letter);
        // Enough for `finished` to say it's too long.
        if (++written > TimedText::longestLine) { break; }
        ++index;
    }
    marks.finish(line.text.length(), line.parts);
}

// Seconds a file gives by themselves; none if they're not a number, or over a day.
double sensible(double seconds) { return std::isfinite(seconds) && std::abs(seconds) < 86400 ? seconds : 0.0; }

Read readLrc(const juce::String& content) {
    TimedText text;
    double sooner = 0;
    int unread = 0;
    std::vector<double> starts;
    for (const auto& raw : linesOf(content)) {
        auto row = raw.trim();
        std::vector<double> times;
        bool tagged = false;
        while (row.startsWithChar('[')) {
            const auto close = row.indexOfChar(']');
            if (close < 0) { break; }
            const auto tag = row.substring(1, close).trim();
            const auto time = parseTime(tag);
            if (time.has_value()) {
                times.push_back(*time);
            } else if (tag.containsChar(':') && !digit(tag[0])) {
                // What the file says of itself: only its offset matters.
                tagged = true;
                if (tag.startsWithIgnoreCase("offset:")) { sooner = sensible(tag.fromFirstOccurrenceOf(":", false, false).trim().getDoubleValue() / 1000); }
            } else {
                break;
            }
            row = row.substring(close + 1).trimStart();
        }
        if (times.empty()) {
            if (!tagged && row.isNotEmpty()) { ++unread; }
            continue;
        }
        for (const auto time : times) {
            TimedLine line;
            line.start = time;
            readMarked(row, line, false);
            // A chorus with several times: its words' are the first's.
            for (auto& word : line.sung) { word.time += time - times.front(); }
            starts.push_back(time);
            tidy(line);
            // The same moment twice is one line of two rows (often a language each).
            const auto same = std::find_if(text.lines.begin(), text.lines.end(), [&](const auto& known) { return known.start == time && known.text.isNotEmpty(); });
            if (same != text.lines.end() && line.text.isNotEmpty()) {
                const auto before = same->text.length() + 1;
                for (const auto& word : line.sung) { same->sung.push_back({before + word.letter, word.time}); }
                for (auto part : line.parts) {
                    part.start += before;
                    same->parts.push_back(std::move(part));
                }
                same->text << "\n" << line.text;
            } else {
                text.lines.push_back(line);
            }
        }
    }
    std::sort(starts.begin(), starts.end());
    for (auto& line : text.lines) {
        // A time with no words clears the scope, so it ends the line before it too.
        const auto next = std::upper_bound(starts.begin(), starts.end(), line.start);
        line.end = next != starts.end() ? std::min(*next, line.start + longestOpenLine) : line.start + longestOpenLine;
        line.start -= sooner;
        line.end -= sooner;
        for (auto& word : line.sung) { word.time -= sooner; }
    }
    return finished(std::move(text), unread, ".lrc");
}

// "0:01.0 --> 0:02.5", with whatever follows it.
bool readArrow(const juce::String& row, TimedLine& line) {
    const auto arrow = row.indexOf("-->");
    if (arrow < 0) { return false; }
    const auto from = parseTime(row.substring(0, arrow).trim());
    const auto to = parseTime(row.substring(arrow + 3).trim().upToFirstOccurrenceOf(" ", false, false).upToFirstOccurrenceOf("\t", false, false));
    if (!from.has_value() || !to.has_value()) { return false; }
    line.start = *from;
    line.end = *to;
    return true;
}

Read readCues(const juce::String& content, const juce::String& kind) {
    const auto rows = linesOf(content);
    const auto vtt = kind == ".vtt";
    TimedText text;
    int unread = 0;
    for (int index = 0; index < rows.size();) {
        const auto row = rows[index].trim();
        // Notes, styles and regions are blocks of their own, up to a blank line.
        if (vtt && (row == "NOTE" || row.startsWith("NOTE ") || row.startsWith("NOTE\t") || row == "STYLE" || row == "REGION" || (index == 0 && row.startsWith("WEBVTT")))) {
            // Or up to the next times, where the blank line is missing.
            do { ++index; } while (index < rows.size() && rows[index].trim().isNotEmpty() && !rows[index].contains("-->"));
            continue;
        }
        if (!row.contains("-->")) {
            ++index;
            continue;
        }
        TimedLine line;
        const auto timed = readArrow(row, line);
        juce::StringArray words;
        for (++index; index < rows.size() && rows[index].trim().isNotEmpty(); ++index) {
            // No blank line between two: the next one's number, then its times.
            const auto numbered = rows[index].trim().containsOnly("0123456789") && index + 1 < rows.size() && rows[index + 1].contains("-->");
            if (numbered || rows[index].contains("-->")) { break; }
            words.add(rows[index]);
        }
        if (!timed) {
            unread += words.isEmpty() ? 0 : 1;
            continue;
        }
        readMarked(words.joinIntoString("\n"), line, true);
        tidy(line);
        text.lines.push_back(std::move(line));
    }
    return finished(std::move(text), unread, kind);
}

// How an .ass line's words are set, beside most of the file's: `size` is what \fs
// counts from, 0 where it isn't known.
struct AssStyle {
    LetterStyle look;
    double size = 0;
};
// The words of an .ass line: \N a new row, \k how long each syllable is
// sung for, in hundredths; drawings (\p) aren't words.
void readAssText(const juce::String& text, TimedLine& line, const AssStyle& style, double usual) {
    const Marked marked(text);
    auto time = line.start;
    int written = 0;
    bool drawing = false, sings = false;
    auto look = style.look;
    int from = 0;
    const auto finish = [&] {
        if (line.text.length() > from) { line.parts.push_back({from, line.text.length() - from, look}); }
        from = line.text.length();
    };
    const auto flag = [&](int bit, bool on) { look.style = on ? look.style.value_or(0) | bit : look.style.value_or(0) & ~bit; };
    for (int index = 0; index < marked.length();) {
        const auto letter = marked[index];
        const auto next = index + 1 < marked.length() ? marked[index + 1] : juce::juce_wchar {0};
        if (letter == '{') {
            const auto close = marked.indexOfChar(index, '}');
            if (close < 0) { break; }
            for (const auto& each : juce::StringArray::fromTokens(marked.substring(index + 1, close), "\\", "")) {
                const auto tag = each.trim();
                if (tag.startsWithIgnoreCase("k")) {
                    const auto hundredths = sensible(tag.trimCharactersAtStart("kKfot").getDoubleValue());
                    if (!sings || line.sung.empty() || line.sung.back().letter != line.text.length()) { line.sung.push_back({line.text.length(), time}); }
                    sings = true;
                    time += hundredths / 100;
                } else if (tag.startsWithChar('p') && tag.length() > 1 && digit(tag[1])) {
                    drawing = tag.substring(1).getIntValue() > 0;
                } else if (tag.length() > 1 && (tag[0] == 'b' || tag[0] == 'i') && digit(tag[1])) {
                    // \b700 is a weight.
                    finish();
                    const auto amount = tag.substring(1).getIntValue();
                    flag(tag[0] == 'b' ? LetterStyle::bold : LetterStyle::italic, amount == 1 || amount >= 600);
                } else if (tag.startsWith("fs") && tag.length() > 2 && digit(tag[2]) && usual > 0) {
                    finish();
                    look.size = std::clamp(tag.substring(2).getDoubleValue() / usual, LetterStyle::smallest, LetterStyle::largest);
                } else if (tag == "r") {
                    finish();
                    look = style.look;
                }
            }
            index = close + 1;
            continue;
        }
        if (letter == '\\' && (next == 'N' || next == 'n' || next == 'h')) {
            if (!drawing) { line.text << (next == 'h' ? " " : "\n"); }
            index += 2;
            continue;
        }
        if (!drawing) {
            line.text << juce::String::charToString(letter);
            // Enough for `finished` to say it's too long.
            if (++written > TimedText::longestLine) { break; }
        }
        ++index;
    }
    finish();
    // Not bold and not italic is how the rest are, too.
    for (auto& part : line.parts) {
        if (part.look.style == 0) { part.look.style.reset(); }
    }
}

// A file's named styles, and each beside the one most of its lines are in.
struct AssStyles {
    struct Named {
        double size = 0;
        int style = 0;
    };
    std::map<juce::String, Named> named;
    juce::String usual;
    double usualSize() const {
        const auto found = named.find(usual);
        return found != named.end() ? found->second.size : 0;
    }
    AssStyle of(const juce::String& name) const {
        const auto found = named.find(name), most = named.find(usual);
        if (found == named.end() || most == named.end()) { return {}; }
        AssStyle made;
        if (found->second.style != most->second.style) { made.look.style = found->second.style; }
        if (found->second.size > 0 && most->second.size > 0) { made.look.size = std::clamp(found->second.size / most->second.size, LetterStyle::smallest, LetterStyle::largest); }
        made.size = most->second.size;
        return made;
    }
};
AssStyles readAssStyles(const juce::StringArray& rows) {
    AssStyles styles;
    std::map<juce::String, int> uses;
    int nameAt = 0, sizeAt = 2, boldAt = 7, italicAt = 8, styleAt = 3, most = 0;
    juce::String section;
    for (const auto& raw : rows) {
        const auto row = raw.trim();
        if (row.startsWithChar('[')) {
            section = row.toLowerCase();
            continue;
        }
        auto columns = juce::StringArray::fromTokens(row.fromFirstOccurrenceOf(":", false, false), ",", "");
        columns.trim();
        const auto column = [&columns](const char* name, int otherwise) { return columns.contains(name, true) ? columns.indexOf(name, true) : otherwise; };
        if (section.contains("styles")) {
            if (row.startsWithIgnoreCase("Format:")) {
                nameAt = column("Name", nameAt);
                sizeAt = column("Fontsize", sizeAt);
                boldAt = column("Bold", boldAt);
                italicAt = column("Italic", italicAt);
            } else if (row.startsWithIgnoreCase("Style:")) {
                styles.named[columns[nameAt].trimCharactersAtStart("*")] = {columns[sizeAt].getDoubleValue(), (columns[boldAt].getIntValue() != 0 ? LetterStyle::bold : 0) | (columns[italicAt].getIntValue() != 0 ? LetterStyle::italic : 0)};
            }
        } else if (section == "[events]") {
            if (row.startsWithIgnoreCase("Format:")) {
                styleAt = column("Style", styleAt);
            } else if (row.startsWithIgnoreCase("Dialogue:")) {
                const auto name = columns[styleAt].trimCharactersAtStart("*");
                if (++uses[name] > most) {
                    most = uses[name];
                    styles.usual = name;
                }
            }
        }
    }
    return styles;
}

Read readAss(const juce::String& content) {
    TimedText text;
    int unread = 0;
    bool events = false;
    // Where a line's columns are, as its own Format says; the usual otherwise.
    int startAt = 1, endAt = 2, styleAt = 3, textAt = 9;
    const auto styles = readAssStyles(linesOf(content));
    for (const auto& raw : linesOf(content)) {
        const auto row = raw.trim();
        if (row.startsWithChar('[')) {
            events = row.equalsIgnoreCase("[Events]");
            continue;
        }
        if (!events) { continue; }
        const auto rest = row.fromFirstOccurrenceOf(":", false, false).trimStart();
        if (row.startsWithIgnoreCase("Format:")) {
            auto columns = juce::StringArray::fromTokens(rest, ",", "");
            columns.trim();
            startAt = std::max(0, columns.indexOf("Start", true));
            endAt = std::max(0, columns.indexOf("End", true));
            styleAt = std::max(0, columns.indexOf("Style", true));
            textAt = columns.contains("Text", true) ? columns.indexOf("Text", true) : columns.size() - 1;
            continue;
        }
        if (!row.startsWithIgnoreCase("Dialogue:")) { continue; }
        // The text is last, and may hold commas.
        juce::StringArray columns;
        auto words = rest;
        for (int column = 0; column < textAt && words.containsChar(','); ++column) {
            columns.add(words.upToFirstOccurrenceOf(",", false, false).trim());
            words = words.fromFirstOccurrenceOf(",", false, false);
        }
        const auto from = parseTime(columns[startAt]), to = parseTime(columns[endAt]);
        if (!from.has_value() || !to.has_value()) {
            ++unread;
            continue;
        }
        TimedLine line;
        line.start = *from;
        line.end = *to;
        readAssText(words, line, styles.of(columns[styleAt].trimCharactersAtStart("*")), styles.usualSize());
        tidy(line);
        text.lines.push_back(std::move(line));
    }
    return finished(std::move(text), unread, ".ass");
}
}

bool isFile(const juce::String& kind) {
    const auto lower = kind.toLowerCase();
    return lower == extension || lower == ".lrc" || lower == ".srt" || lower == ".vtt" || lower == ".ass" || lower == ".ssa";
}

std::optional<double> parseTime(juce::String text) {
    text = text.trim().replaceCharacter(',', '.');
    if (text.isEmpty() || !text.containsOnly("0123456789:.") || !text.containsChar(':')) { return std::nullopt; }
    const auto parts = juce::StringArray::fromTokens(text, ":", "");
    if (parts.size() > 3) { return std::nullopt; }
    double seconds = 0;
    for (int index = 0; index < parts.size(); ++index) {
        const auto& part = parts[index];
        const auto last = index == parts.size() - 1;
        if (part.isEmpty() || part.length() > 12 || !digit(part[0]) || (!last && part.containsChar('.')) || part.indexOfChar('.') != part.lastIndexOfChar('.')) { return std::nullopt; }
        seconds = seconds * 60 + part.getDoubleValue();
    }
    return std::isfinite(seconds) && seconds < 1.0e6 ? std::optional(seconds) : std::nullopt;
}

juce::String timeText(double seconds) {
    const auto thousandths = static_cast<juce::int64>(std::llround(std::max(0.0, seconds) * 1000));
    const auto hours = thousandths / 3600000, minutes = thousandths / 60000 % 60;
    const auto rest = juce::String(thousandths / 1000 % 60).paddedLeft('0', 2) + "." + juce::String(thousandths % 1000).paddedLeft('0', 3);
    return hours > 0 ? juce::String(hours) + ":" + juce::String(minutes).paddedLeft('0', 2) + ":" + rest : juce::String(minutes) + ":" + rest;
}

// When a row of the plain form starts and ends, if it says.
static std::optional<std::pair<double, double>> timesOf(const juce::String& row) {
    const auto close = row.startsWithChar('[') ? row.indexOfChar(']') : -1;
    const auto times = close > 0 ? row.substring(1, close) : juce::String();
    const auto from = parseTime(times.upToFirstOccurrenceOf("-", false, false)), to = parseTime(times.fromFirstOccurrenceOf("-", false, false));
    return from.has_value() && to.has_value() ? std::optional(std::pair(*from, *to)) : std::nullopt;
}

std::optional<int> rowStarting(const juce::String& words, double start) {
    const auto rows = linesOf(words);
    for (int index = 0; index < rows.size(); ++index) {
        const auto times = timesOf(rows[index].trim());
        if (times.has_value() && std::abs(times->first - start) < .0005) { return index; }
    }
    return std::nullopt;
}

Read readPlain(const juce::String& content) {
    TimedText text;
    int unread = 0;
    // A row that starts with no times is one more row of the line above.
    for (const auto& raw : linesOf(content)) {
        const auto row = raw.trim();
        const auto close = row.startsWithChar('[') ? row.indexOfChar(']') : -1;
        const auto times = timesOf(row);
        if (times.has_value()) {
            text.lines.push_back({times->first, times->second, {}, {}, {}});
            readMarked(row.substring(close + 1).trimStart().replace("\\[", "["), text.lines.back(), false);
        } else if (row.isNotEmpty() && !text.empty() && close < 0) {
            text.lines.back().text << "\n";
            readMarked(row.startsWith("\\[") ? row.substring(1) : row, text.lines.back(), false);
        } else if (row.isNotEmpty()) {
            ++unread;
        }
    }
    for (auto& line : text.lines) { tidy(line); }
    return finished(std::move(text), unread, "lyrics");
}

juce::String writePlain(const TimedText& text) {
    juce::MemoryOutputStream all;
    for (const auto& line : text.lines) {
        juce::String written;
        written << "[" << timeText(line.start) << " - " << timeText(line.end) << "] ";
        std::size_t word = 0;
        bool rowStart = false;
        auto part = line.parts.begin();
        bool open = false;
        for (int index = 0; index < line.text.length(); ++index) {
            // Closed at the end of a row and opened again on the next, so each
            // row says all there is to say of it.
            if (open && (index >= part->end() || line.text[index] == '\n')) {
                written << markEnd;
                open = false;
                if (index >= part->end()) { ++part; }
            }
            bool marked = false;
            for (; word < line.sung.size() && line.sung[word].letter <= index; ++word) {
                written << "<" << timeText(line.sung[word].time) << ">";
                marked = true;
            }
            const auto letter = line.text[index];
            // Read back as itself: a bracket that would start a line's times,
            // an ampersand or arrow that would start a mark.
            if (!open && part != line.parts.end() && index >= part->start && letter != '\n') {
                written << markFor(part->look);
                open = marked = true;
            }
            if (letter == '[' && rowStart && !marked) { written << "\\"; }
            if (letter == '&') {
                written << "&amp;";
            } else if (letter == '<') {
                written << "&lt;";
            } else {
                written << juce::String::charToString(letter);
            }
            rowStart = letter == '\n';
        }
        all << written << (open ? markEnd : juce::String()) << "\n";
    }
    return all.toUTF8();
}

namespace {
// A string's letters, for finding one by its number: a String walks to each
// from its start, and a film's subtitles have a hundred thousand.
std::vector<juce::juce_wchar> lettersOf(const juce::String& text) {
    std::vector<juce::juce_wchar> letters;
    letters.reserve(text.getNumBytesAsUTF8());
    for (auto at = text.getCharPointer(); !at.isEmpty();) { letters.push_back(at.getAndAdvance()); }
    return letters;
}
juce::String textFrom(const std::vector<juce::juce_wchar>& letters, std::size_t from, std::size_t to) {
    return to > from ? juce::String(juce::CharPointer_UTF32(letters.data() + from), to - from) : juce::String();
}
// Where the mark that starts at `from` ends: on its own row, or it isn't one.
std::optional<std::size_t> endOf(const std::vector<juce::juce_wchar>& letters, std::size_t from, juce::juce_wchar closing) {
    for (auto at = from + 1; at < letters.size() && letters[at] != '\n' && at - from < 600; ++at) {
        if (letters[at] == closing) { return at; }
    }
    return std::nullopt;
}
}

Words wordsOf(const juce::String& plain) {
    const auto letters = lettersOf(plain);
    std::vector<juce::juce_wchar> kept;
    kept.reserve(letters.size());
    Words words;
    Marks marks(true);
    const auto here = [&kept] { return static_cast<int>(kept.size()); };
    for (std::size_t index = 0; index < letters.size();) {
        const auto letter = letters[index];
        // What a row left open doesn't go on to the next.
        if (letter == '\n') {
            marks.finish(here(), words.parts);
            marks = Marks(true);
            marks.finish(here() + 1, words.parts);
        }
        const auto close = letter == '<' ? endOf(letters, index, '>') : std::nullopt;
        if (close.has_value() && marks.take(textFrom(letters, index + 1, *close), here(), words.parts)) {
            index = *close + 1;
            continue;
        }
        kept.push_back(letter);
        ++index;
    }
    marks.finish(here(), words.parts);
    words.text = textFrom(kept, 0, kept.size());
    words.parts = styled::tidied(std::move(words.parts));
    return words;
}

juce::String plainFrom(const Words& words) {
    if (words.parts.empty()) { return words.text; }
    juce::MemoryOutputStream all;
    int at = 0;
    juce::StringArray rows;
    rows.addTokens(words.text, "\n", "");
    for (int number = 0; number < rows.size(); ++number) {
        const auto& row = rows[number];
        // Past its times.
        int first = 0;
        if (row.trimStart().startsWithChar('[')) {
            const auto close = row.indexOfChar(']');
            const auto times = row.fromFirstOccurrenceOf("[", false, false).upToFirstOccurrenceOf("]", false, false);
            if (close > 0 && parseTime(times.upToFirstOccurrenceOf("-", false, false)).has_value()) { first = close + 1; }
        }
        while (first < row.length() && juce::CharacterFunctions::isWhitespace(row[first])) { ++first; }
        // Neither end of a style inside a mark such as <0:12.100> or &lt;.
        const auto outside = [&row](int place, bool start) {
            for (const auto& [opens, closes] : {std::pair {'<', '>'}, std::pair {'&', ';'}}) {
                const auto from = row.substring(0, place).lastIndexOfChar(static_cast<juce::juce_wchar>(opens));
                const auto to = from >= 0 ? row.indexOfChar(from, static_cast<juce::juce_wchar>(closes)) : -1;
                const auto inside = from >= 0 && to >= place && !row.substring(from, to).containsAnyOf(" \t") && to - from < 16;
                if (inside) { return start ? from : to + 1; }
            }
            return place;
        };
        juce::String plain = row.substring(0, first);
        auto done = first;
        for (const auto& part : styled::within(words.parts, at, at + row.length())) {
            const auto from = std::max(done, outside(part.start, true)), to = std::max(from, outside(part.end(), false));
            if (row.substring(from, to).trim().isEmpty()) { continue; }
            // A bracket that starts a row needs no slash after a mark.
            const auto slash = from == 0 && row.startsWith("\\[") ? 1 : 0;
            plain << row.substring(done, from) << markFor(part.look) << row.substring(from + slash, to) << markEnd;
            done = to;
        }
        plain << row.substring(done);
        if (number + 1 < rows.size()) { plain << "\n"; }
        all << plain;
        at += row.length() + 1;
    }
    return all.toUTF8();
}

std::vector<juce::Range<int>> timesIn(const juce::String& words) {
    std::vector<juce::Range<int>> found;
    const auto letters = lettersOf(words);
    bool rowStart = true;
    for (std::size_t index = 0; index < letters.size(); ++index) {
        const auto letter = letters[index];
        const auto close = letter == '[' && rowStart ? endOf(letters, index, ']') : letter == '<' ? endOf(letters, index, '>') : std::nullopt;
        if (close.has_value() && *close - index < 40) {
            const auto inside = textFrom(letters, index + 1, *close);
            const auto times = letter == '<' ? parseTime(inside).has_value() : parseTime(inside.upToFirstOccurrenceOf("-", false, false)).has_value() && parseTime(inside.fromFirstOccurrenceOf("-", false, false)).has_value();
            if (times) {
                found.push_back({static_cast<int>(index), static_cast<int>(*close) + 1});
                index = *close;
            }
        }
        rowStart = letter == '\n' || (rowStart && juce::CharacterFunctions::isWhitespace(letter));
    }
    return found;
}

Read read(const juce::MemoryBlock& data, const juce::String& kind) {
    const auto content = juce::String::createStringFromData(data.getData(), static_cast<int>(data.getSize()));
    const auto lower = kind.toLowerCase();
    if (lower == extension) { return readPlain(content); }
    if (lower == ".lrc") { return readLrc(content); }
    if (lower == ".ass" || lower == ".ssa") { return readAss(content); }
    return readCues(content, lower);
}
}
