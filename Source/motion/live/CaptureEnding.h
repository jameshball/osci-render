#pragma once

#include <string>

namespace motion {
// Why a recording of a live source (Blender's, a webcam's, or a picture
// another app shares) stopped by itself: its sender went away, it holds all it
// can, or it couldn't go on, with nothing kept (which saving it says) or with
// some. It keeps what came before and is saved as if stopped there.
enum class CaptureEnding { none, disconnected, duration, updates, size, failed, stopped };

// What to say once it's saved; `source` is the live source's name.
inline std::string captureEndedBecause(CaptureEnding ending, const std::string& source) {
    switch (ending) {
        case CaptureEnding::none:
        case CaptureEnding::failed: return {};
        case CaptureEnding::disconnected: return source + " stopped sending, so its recording ended there.";
        case CaptureEnding::duration: return "The recording reached its ten-minute limit, so it ended there.";
        case CaptureEnding::updates: return "The recording reached the most updates it can hold, so it ended there.";
        case CaptureEnding::stopped: return "The recording couldn't go on, perhaps because the disk is full, so it ended there.";
        case CaptureEnding::size: return "The recording reached the most it can hold, so it ended there.";
    }
    return {};
}

// How long a recording has gone on, wherever it's said: 0:01.
inline std::string recordedFor(double seconds) {
    const auto whole = static_cast<int>(seconds > 0 ? seconds : 0);
    const auto rest = std::to_string(whole % 60);
    return std::to_string(whole / 60) + (rest.size() < 2 ? ":0" : ":") + rest;
}
}
