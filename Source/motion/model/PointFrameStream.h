#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace motion {
struct PointSample;

// Where the frames of a long source are kept, outside memory: a file of them,
// maybe still being made. Never touched by the render thread.
class PointFrameOrigin {
public:
    virtual ~PointFrameOrigin() = default;
    // Reads a frame; false while it isn't made, or can't be read. Any thread.
    virtual bool read(std::size_t frame, PointSample* destination) = 0;
    // Where frames are needed: they are made from there on first.
    virtual void want(std::size_t frame) = 0;
    // Whether a frame that isn't made never will be.
    virtual bool failed() const = 0;
    // Why, once it has.
    virtual std::string whyFailed() const = 0;
};

// The frames of a long source either side of where it is being played, in
// memory: a second or two for each clip playing it. The render thread copies
// the one it draws out of here and says where it is; a thread of its own
// reads the ones it will want next. Nothing here waits, locks or allocates on
// the render thread, whose copy is its own, so a frame can be replaced as
// soon as it is copied.
template <typename Sample>
class PointFrameWindow {
public:
    static constexpr std::size_t slots = 64, players = 8;

    PointFrameWindow(PointFrameOrigin& origin, std::size_t frames, std::size_t stride) : origin(origin), frames(frames), stride(stride) {
        for (auto& slot : window) { slot.points.resize(stride); }
    }

    // Render thread: where a clip is, when it needs no copy.
    void ask(std::size_t frame, std::size_t player) {
        auto& wanted = wants[player % players];
        wanted.frame.store(static_cast<std::int64_t>(frame), std::memory_order_relaxed);
        wanted.asked.fetch_add(1, std::memory_order_release);
    }

    // Render thread: copies `frame` for the clip `player` tells apart from
    // others. False if it isn't here yet: what it drew last is what to draw.
    bool copy(std::size_t frame, std::size_t player, Sample* destination) {
        ask(frame, player);
        for (auto& slot : window) {
            if (slot.frame.load(std::memory_order_relaxed) != static_cast<std::int64_t>(frame)) { continue; }
            // Counted in before it is looked at again, so the thread that
            // fills the window either sees this reader or has already taken
            // the frame away.
            slot.readers.fetch_add(1, std::memory_order_seq_cst);
            const auto here = slot.frame.load(std::memory_order_seq_cst) == static_cast<std::int64_t>(frame);
            if (here) { std::copy_n(slot.points.data(), stride, destination); }
            slot.readers.fetch_sub(1, std::memory_order_release);
            if (here) { return true; }
        }
        return false;
    }

    // The filling thread: reads one frame somebody will want soon, nearest
    // first. False when there is nothing to do, or it isn't made yet.
    bool fill() {
        const auto now = std::chrono::steady_clock::now();
        std::array<Heading, players> heading;
        std::size_t playing = 0;
        for (std::size_t index = 0; index < players; ++index) {
            auto& wanted = wants[index];
            auto& last = seen[index];
            const auto asked = wanted.asked.load(std::memory_order_acquire);
            const auto frame = wanted.frame.load(std::memory_order_relaxed);
            if (asked != last.asked) {
                const auto step = frame - last.frame;
                if (step != 0) { last.step = std::abs(step) <= 8 ? step : 1; }
                last.asked = asked;
                last.frame = frame;
                last.when = now;
            }
            if (last.asked != 0 && now - last.when < std::chrono::seconds(2)) { heading[playing++] = {last.frame, last.step}; }
        }
        if (playing == 0) { return false; }
        // What to keep: each clip's next frames, the nearest of every clip's
        // first, and a few behind it.
        std::array<std::int64_t, slots> keep;
        std::size_t kept = 0;
        std::int64_t missing = -1;
        const auto count = static_cast<std::int64_t>(frames);
        const auto ahead = static_cast<std::int64_t>((slots - 2) / playing) - 4;
        const auto add = [&](std::int64_t frame) {
            // A source loops: past its end is its start.
            frame = (frame % count + count) % count;
            // Two slots stay free, for a frame to come in while one is read.
            if (kept >= slots - 2 || std::find(keep.begin(), keep.begin() + static_cast<std::ptrdiff_t>(kept), frame) != keep.begin() + static_cast<std::ptrdiff_t>(kept)) { return; }
            keep[kept++] = frame;
            if (missing < 0 && !holds(frame)) { missing = frame; }
        };
        for (std::int64_t distance = 0; distance < ahead; ++distance) {
            for (std::size_t index = 0; index < playing; ++index) { add(heading[index].frame + distance * heading[index].step); }
        }
        for (std::int64_t distance = 1; distance <= 4; ++distance) {
            for (std::size_t index = 0; index < playing; ++index) { add(heading[index].frame - distance * heading[index].step); }
        }
        // Said even when all are here, so they go on being made while they
        // are drawn.
        origin.want(static_cast<std::size_t>(missing < 0 ? ((heading[0].frame + ahead * heading[0].step) % count + count) % count : missing));
        if (missing < 0) { return false; }
        for (auto& slot : window) {
            const auto frame = slot.frame.load(std::memory_order_relaxed);
            if (frame >= 0 && std::find(keep.begin(), keep.begin() + static_cast<std::ptrdiff_t>(kept), frame) != keep.begin() + static_cast<std::ptrdiff_t>(kept)) { continue; }
            slot.frame.store(-1, std::memory_order_seq_cst);
            // Being copied this moment: another slot will do.
            if (slot.readers.load(std::memory_order_seq_cst) > 0) { continue; }
            if (!origin.read(static_cast<std::size_t>(missing), slot.points.data())) { return false; }
            slot.frame.store(missing, std::memory_order_release);
            return true;
        }
        return false;
    }

private:
    struct Slot {
        std::atomic<std::int64_t> frame {-1};
        std::atomic<int> readers {0};
        std::vector<Sample> points;
    };
    struct Want {
        std::atomic<std::int64_t> frame {0};
        std::atomic<std::uint32_t> asked {0};
    };
    struct Seen {
        std::uint32_t asked = 0;
        std::int64_t frame = 0, step = 1;
        std::chrono::steady_clock::time_point when;
    };
    struct Heading { std::int64_t frame = 0, step = 1; };
    bool holds(std::int64_t frame) const {
        return std::any_of(window.begin(), window.end(), [frame](const Slot& slot) { return slot.frame.load(std::memory_order_relaxed) == frame; });
    }

    PointFrameOrigin& origin;
    const std::size_t frames, stride;
    std::array<Slot, slots> window;
    std::array<Want, players> wants;
    // The filling thread's alone.
    std::array<Seen, players> seen;
};

// The one thread that fills every window, for as long as there are any.
class PointFrameFiller {
public:
    // One round of filling: true if there is more to do.
    using Fill = std::function<bool()>;
    static PointFrameFiller& instance() {
        static PointFrameFiller filler;
        return filler;
    }
    void add(const void* owner, Fill fill) {
        const std::lock_guard lock(mutex);
        fills.push_back({owner, std::move(fill)});
        if (!thread.joinable()) { thread = std::thread([this] { run(); }); }
        wake.notify_one();
    }
    // Once this returns, `owner` is filled no more.
    void remove(const void* owner) {
        const std::lock_guard lock(mutex);
        std::erase_if(fills, [owner](const auto& entry) { return entry.first == owner; });
    }
    ~PointFrameFiller() {
        {
            const std::lock_guard lock(mutex);
            stopping = true;
        }
        wake.notify_one();
        if (thread.joinable()) { thread.join(); }
    }

private:
    void run() {
        std::unique_lock lock(mutex);
        while (!stopping) {
            wake.wait(lock, [this] { return stopping || !fills.empty(); });
            bool more = false;
            for (std::size_t index = 0; index < fills.size() && !stopping; ++index) { more = fills[index].second() || more; }
            // Let go between rounds, for sources to come and go.
            lock.unlock();
            std::this_thread::sleep_for(more ? std::chrono::microseconds(0) : std::chrono::milliseconds(2));
            lock.lock();
        }
    }
    std::mutex mutex;
    std::condition_variable wake;
    std::vector<std::pair<const void*, Fill>> fills;
    std::thread thread;
    bool stopping = false;
};
}
