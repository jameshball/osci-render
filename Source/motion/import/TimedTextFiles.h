#pragma once

#include "../model/TimedText.h"

// Lyric and subtitle files: .lrc, .srt, .vtt, .ass and .ssa, read into lines
// with times; and the plain form a project keeps, which is .lrc with ends:
//
//   [0:11.600 - 0:15.000] <0:11.600>I <0:12.100>wrote you
//   a second row of the same line
//
// Read forgivingly: a comma or a dot, any line ending, a missing blank line,
// times out of order. Styles, places on the screen and comments are left.
namespace motion::timedtext {

inline const juce::String extension = ".lyrics";
bool isFile(const juce::String& extension);
// For a file chooser: "*.lrc;*.srt".
inline juce::String wildcard() { return "*.lrc;*.srt;*.vtt;*.ass;*.ssa"; }

struct Read {
    TimedText text;
    // Lines with words but no time that can be read.
    int unread = 0;
    juce::String error;
    explicit operator bool() const { return error.isEmpty(); }
};
// `extension` says which kind; the plain form is ".lyrics".
Read read(const juce::MemoryBlock& data, const juce::String& extension);
Read readPlain(const juce::String& text);
juce::String writePlain(const TimedText& text);

// A new source's own settings: centred, and rows no longer than reads well.
inline constexpr int usualWrap = 24;

// A time as people write one: 1:02.5, 0:01:02,500. Nothing if it isn't.
std::optional<double> parseTime(juce::String text);
// 1:02.500, or 1:01:02.500 from an hour on.
juce::String timeText(double seconds);
}
