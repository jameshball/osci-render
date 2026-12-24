#include "TimedTextFiles.h"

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

// Rows trimmed, blank ones gone, the sung words' letters moved with them.
void tidy(TimedLine& line) {
    juce::String text;
    std::vector<TimedLine::Sung> sung;
    int at = 0;
    for (const auto& row : juce::StringArray::fromTokens(line.text, "\n", "")) {
        const auto lead = row.length() - row.trimStart().length();
        const auto kept = row.trim();
        const auto before = text.isEmpty() ? 0 : text.length() + 1;
        for (const auto& word : line.sung) {
            if (word.letter >= at && word.letter <= at + row.length() && kept.isNotEmpty()) { sung.push_back({before + std::clamp(word.letter - at - lead, 0, kept.length() - 1), word.time}); }
        }
        if (kept.isNotEmpty()) { text << (text.isEmpty() ? "" : "\n") << kept; }
        at += row.length() + 1;
    }
    // One time for one letter, in order: the first said.
    std::stable_sort(sung.begin(), sung.end(), [](const auto& a, const auto& b) { return a.letter < b.letter; });
    sung.erase(std::unique(sung.begin(), sung.end(), [](const auto& a, const auto& b) { return a.letter == b.letter; }), sung.end());
    line.text = text;
    line.sung = std::move(sung);
}

// The lines in order and usable, or why there are none.
Read finished(TimedText text, int unread, const juce::String& kind) {
    std::erase_if(text.lines, [](const auto& line) { return line.text.isEmpty(); });
    for (auto& line : text.lines) {
        line.start = std::max(0.0, line.start);
        line.end = std::max(line.end, line.start + TimedText::shortest);
    }
    text.sort();
    if (text.empty()) { return {{}, unread, "No lines with times in this " + kind + " file."}; }
    if (text.lines.size() > TimedText::mostLines) { return {{}, unread, "This has over " + juce::String(static_cast<int>(TimedText::mostLines)) + " lines. Split it into shorter files."}; }
    return {std::move(text), unread, {}};
}

// Tags such as <i> and {\an8} gone, and the few letters HTML spells out; a
// tag that is a time says when the word after it is sung.
void readMarked(const juce::String& marked, TimedLine& line, bool braces) {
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
                if (time.has_value()) { line.sung.push_back({line.text.length(), *time}); }
                index = close + 1;
                continue;
            }
        }
        if (letter == '&') {
            bool spelled = false;
            for (const auto& [name, meant] : std::initializer_list<std::pair<const char*, const char*>> {{"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&nbsp;", " "}, {"&quot;", "\""}, {"&#39;", "'"}, {"&lrm;", ""}, {"&rlm;", ""}}) {
                if (marked.substring(index).startsWithIgnoreCase(name)) {
                    line.text << meant;
                    index += static_cast<int>(std::strlen(name));
                    spelled = true;
                    break;
                }
            }
            if (spelled) { continue; }
        }
        line.text << juce::String::charToString(letter);
        ++index;
    }
}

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
                if (tag.startsWithIgnoreCase("offset:")) { sooner = tag.fromFirstOccurrenceOf(":", false, false).trim().getDoubleValue() / 1000; }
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
        if (vtt && (row.startsWith("NOTE") || row == "STYLE" || row == "REGION" || row.startsWith("WEBVTT"))) {
            while (index < rows.size() && rows[index].trim().isNotEmpty() && !(index > 0 && rows[index].contains("-->"))) { ++index; }
            ++index;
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

// The words of an .ass line: \N a new row, \k how long each syllable is
// sung for, in hundredths; drawings (\p) aren't words.
void readAssText(const juce::String& marked, TimedLine& line) {
    auto time = line.start;
    bool drawing = false, sings = false;
    for (int index = 0; index < marked.length();) {
        const auto letter = marked[index];
        const auto next = index + 1 < marked.length() ? marked[index + 1] : juce::juce_wchar {0};
        if (letter == '{') {
            const auto close = marked.indexOfChar(index, '}');
            if (close < 0) { break; }
            for (const auto& each : juce::StringArray::fromTokens(marked.substring(index + 1, close), "\\", "")) {
                const auto tag = each.trim();
                if (tag.startsWithIgnoreCase("k")) {
                    const auto hundredths = tag.trimCharactersAtStart("kKfot").getDoubleValue();
                    if (!sings || line.sung.empty() || line.sung.back().letter != line.text.length()) { line.sung.push_back({line.text.length(), time}); }
                    sings = true;
                    time += hundredths / 100;
                } else if (tag.startsWithChar('p') && tag.length() > 1 && digit(tag[1])) {
                    drawing = tag.substring(1).getIntValue() > 0;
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
        if (!drawing) { line.text << juce::String::charToString(letter); }
        ++index;
    }
}

Read readAss(const juce::String& content) {
    TimedText text;
    int unread = 0;
    bool events = false;
    // Where a line's columns are, as its own Format says; the usual otherwise.
    int startAt = 1, endAt = 2, textAt = 9;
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
        readAssText(words, line);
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

Read readPlain(const juce::String& content) {
    TimedText text;
    int unread = 0;
    // A row that starts with no times is one more row of the line above.
    for (const auto& raw : linesOf(content)) {
        const auto row = raw.trim();
        const auto close = row.startsWithChar('[') ? row.indexOfChar(']') : -1;
        const auto times = close > 0 ? row.substring(1, close) : juce::String();
        const auto from = parseTime(times.upToFirstOccurrenceOf("-", false, false)), to = parseTime(times.fromFirstOccurrenceOf("-", false, false));
        if (from.has_value() && to.has_value()) {
            text.lines.push_back({*from, *to, {}, {}});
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
    juce::String written;
    for (const auto& line : text.lines) {
        written << "[" << timeText(line.start) << " - " << timeText(line.end) << "] ";
        std::size_t word = 0;
        bool rowStart = false;
        for (int index = 0; index < line.text.length(); ++index) {
            for (; word < line.sung.size() && line.sung[word].letter <= index; ++word) { written << "<" << timeText(line.sung[word].time) << ">"; }
            const auto letter = line.text[index];
            // Read back as itself: a bracket that would start a line's times,
            // an ampersand or arrow that would start a mark.
            if (letter == '[' && rowStart) { written << "\\"; }
            if (letter == '&') {
                written << "&amp;";
            } else if (letter == '<') {
                written << "&lt;";
            } else {
                written << juce::String::charToString(letter);
            }
            rowStart = letter == '\n';
        }
        written << "\n";
    }
    return written;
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
