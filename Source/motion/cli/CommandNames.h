#pragma once

#include <algorithm>
#include <iterator>
#include <string_view>

// What osci-motion takes as a command rather than a file to open. Plain C++:
// osci-motion.com is built from it without JUCE.
namespace motion::cli {
inline constexpr std::string_view commandNames[] = {"help", "--help", "-h", "--version", "make", "properties", "render", "video", "stats", "diff", "frame", "points", "check"};

// Whether the app's first argument is meant as a command: one of the names, or
// a plain word, which no file it opens is (they have extensions), so that a
// mistyped command is answered in the terminal rather than by opening the app.
inline bool meansCommand(std::string_view argument) {
    if (std::find(std::begin(commandNames), std::end(commandNames), argument) != std::end(commandNames)) { return true; }
    return !argument.empty() && argument.front() != '-' && std::all_of(argument.begin(), argument.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-'; });
}
}
