#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>

namespace motion {
// How far an export of the beam is, told by what writes it and read by what
// shows it. Where lines are hidden or lit, each frame is worked out before
// anything is drawn from it, which is most of the wait.
struct ExportProgress {
    std::atomic<std::size_t> frames {0}, worked {0};
    std::atomic<double> written {0.0};

    std::size_t framesDone() const { return std::min(worked.load(std::memory_order_relaxed), frames.load(std::memory_order_relaxed)); }
    bool workingOutFrames() const { return framesDone() < frames.load(std::memory_order_relaxed); }
    void begin(std::size_t toWorkOut) {
        worked.store(0, std::memory_order_relaxed);
        frames.store(toWorkOut, std::memory_order_relaxed);
        written.store(0.0, std::memory_order_relaxed);
    }
    double value() const {
        const auto all = frames.load(std::memory_order_relaxed);
        const auto drawn = written.load(std::memory_order_relaxed);
        if (all == 0) { return drawn; }
        return workingOut * static_cast<double>(framesDone()) / static_cast<double>(all) + (1.0 - workingOut) * drawn;
    }

private:
    static constexpr double workingOut = 0.8;
};
}
