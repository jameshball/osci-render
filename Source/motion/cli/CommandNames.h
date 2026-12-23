#pragma once

// What osci-motion takes as a command rather than a file to open. Plain C++:
// osci-motion.com is built from it without JUCE.
namespace motion::cli {
inline constexpr const char* commandNames[] = {"--help", "-h", "make", "render", "video", "stats", "diff", "frame", "points", "check"};
}
