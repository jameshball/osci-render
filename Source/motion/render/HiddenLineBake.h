#pragma once

#include "../model/Modulation.h"
#include "../model/PreparedDrawing.h"
#include "../model/ScopeProfile.h"
#include "HiddenLineDepth.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <chrono>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace motion {
struct Project;
}

namespace motion::hidden {
// How much memory baked frames hold, wherever they are kept.
class FrameMemory {
public:
    FrameMemory() = default;
    FrameMemory(const FrameMemory& other) { hold(other.bytes); }
    FrameMemory& operator=(const FrameMemory& other) {
        if (this != &other) { hold(other.bytes); }
        return *this;
    }
    ~FrameMemory() { hold(0); }
    void hold(std::int64_t now) {
        total().fetch_add(now - bytes, std::memory_order_relaxed);
        bytes = now;
    }
    std::int64_t held() const { return bytes; }
    static std::int64_t used() { return total().load(std::memory_order_relaxed); }

private:
    static std::atomic<std::int64_t>& total() {
        static std::atomic<std::int64_t> bytes {0};
        return bytes;
    }
    std::int64_t bytes = 0;
};

// One video frame with hidden lines removed: the drawings of the clips that
// lose lines, by their index in the prepared composition. A clip not listed
// draws whole; one listed with no shapes is wholly hidden.
struct Frame {
    struct Entry {
        std::size_t clip;
        std::shared_ptr<const PreparedDrawing> drawing;
        // For a point source: the fraction of its path that shows, so its
        // share of the beam is measured as it always is, scaled by it.
        double shown = 1;
        // For a blend: its share of the beam.
        double share = 1;
    };
    std::vector<Entry> drawings;
    // What each reflecting clip shows of the scene: its drawing's points are
    // in the scene, coloured as they are drawn, and only the camera places
    // them. Drawn as part of that clip, with its share of the beam.
    std::vector<Entry> reflections;
    // The camera's hatching on each surface it shades, likewise in the scene.
    std::vector<Entry> hatching;
    // Clips part way through turning into others, likewise in the scene, each
    // drawn as part of the first clip of it; the clips themselves are listed
    // in `drawings` as wholly hidden.
    std::vector<Entry> blends;
    // Counted once it is made.
    mutable FrameMemory memory;
    void measure() const {
        std::size_t bytes = sizeof(*this);
        for (const auto* entries : {&drawings, &reflections, &hatching, &blends}) {
            for (const auto& entry : *entries) { bytes += sizeof(Entry) + (entry.drawing != nullptr ? entry.drawing->bytes() : 0); }
        }
        memory.hold(static_cast<std::int64_t>(bytes));
    }

    // Drawings are listed in clip order, so found by halving.
    const Entry* entry(std::size_t clip) const {
        const auto found = std::lower_bound(drawings.begin(), drawings.end(), clip, [](const Entry& item, std::size_t value) { return item.clip < value; });
        return found != drawings.end() && found->clip == clip ? &*found : nullptr;
    }
    const PreparedDrawing* drawing(std::size_t clip) const {
        const auto* found = entry(clip);
        return found != nullptr ? found->drawing.get() : nullptr;
    }
};

// A composition's frames with hidden lines removed, baked off the render
// thread at the project's frame rate. Workers claim frames nearest the
// playhead first and publish them; the render thread reads them without
// locks, drawing everything for a frame not yet baked. A bake made after an
// edit takes over the frames of the one before that the edit left as they
// were, so only what changed bakes again.
//
// Frames of a long composition would fill the memory. Past `budget` of it,
// those furthest from being played make room for those about to be, and the
// workers stop once a stretch ahead of the playhead is baked, until it moves
// on (see wantsMore).
class Bake {
public:
    Bake(std::shared_ptr<const Project> snapshot, double frameRate, double duration, Reach shown, double sampleRate = 48000)
        : project(std::move(snapshot)), reach(shown), samples(sampleRate), rate(std::isfinite(frameRate) && frameRate > 0 ? frameRate : 60),
          count(std::isfinite(duration) && duration > 0 ? static_cast<std::size_t>(std::ceil(duration * rate - 1.0e-9)) + 1 : 1),
          slots(std::make_unique<std::atomic<const Frame*>[]>(count)), states(std::make_unique<std::atomic<std::uint8_t>[]>(count)),
          kept(std::make_unique<std::shared_ptr<const Frame>[]>(count)), prints(std::make_unique<std::uint64_t[]>(count)) {
        for (std::size_t index = 0; index < count; ++index) {
            slots[index].store(nullptr, std::memory_order_relaxed);
            states[index].store(waiting, std::memory_order_relaxed);
        }
    }
    Bake(const Bake&) = delete;
    Bake& operator=(const Bake&) = delete;

    // The project the composition was prepared from, and what the Scope
    // shows of it, for the bake's workers.
    const std::shared_ptr<const Project> project;
    const Reach reach;
    // How it bakes: a bake takes frames over only from one baked the same way.
    struct Settings {
        // What it bakes: lines a camera hides, light from lights, reflections,
        // surfaces drawn other than by their edges, hatching, clips turning
        // into others, or any of them.
        bool hides = true, lights = false, reflects = false, restyles = false, hatches = false, blends = false;
        // The beam's cycles a second, which size the hatching drawn in one.
        double beamRate = 60;
        // How the Scope draws, which shapes how lines are cut.
        ScopeProfile scope;
        bool operator==(const Settings&) const = default;
    };
    Settings settings;
    // The soundtrack's loudness by band as the composition that made the bake
    // built it (null where it built none), which its workers' compositions
    // share rather than each build again.
    SoundtrackEnvelopes loudness;

    double frameRate() const { return rate; }
    std::size_t frameCount() const { return count; }
    // The frame a time falls in, and the time a frame is baked at (its start).
    std::size_t frameOf(double time) const {
        const auto index = std::isfinite(time) ? std::floor(time * rate + 1.0e-9) : 0.0;
        return static_cast<std::size_t>(std::clamp(index, 0.0, static_cast<double>(count - 1)));
    }
    double timeOf(std::size_t frame) const { return static_cast<double>(frame) / rate; }

    // The frame at `time`, if baked: good for a moment (see readFrame).
    const Frame* at(double time) const { return slots[frameOf(time)].load(std::memory_order_acquire); }
    // Render thread: the same, and it stays until the next is read, however
    // long that is. Any other to be let go is once nothing can still be
    // looking at it.
    const Frame* readFrame(double time) const {
        const auto& slot = slots[frameOf(time)];
        for (;;) {
            const auto* frame = slot.load(std::memory_order_acquire);
            reading.store(frame, std::memory_order_seq_cst);
            if (slot.load(std::memory_order_seq_cst) == frame) { return frame; }
        }
    }

    // How much memory frames may take before some make room; 0 for no limit.
    std::int64_t budget = 0;
    // Whether the workers stopped with frames still to bake because there is
    // no room for more, and whether the playhead has since come far enough
    // that they should go on.
    bool full() const { return reached.load(std::memory_order_relaxed) > 0; }
    bool wantsMore() const {
        const auto ahead = reached.load(std::memory_order_relaxed);
        const auto from = focus.load(std::memory_order_relaxed);
        for (std::size_t step = 0; step < ahead - ahead / 4; ++step) {
            if (states[(from + step) % count].load(std::memory_order_relaxed) == waiting) { return true; }
        }
        return false;
    }
    // Workers starting again.
    void goOn() { reached.store(0, std::memory_order_relaxed); }
    // Frames from `first` to `last` let go, when only this thread uses it.
    void forget(std::size_t first, std::size_t last) {
        for (auto frame = first; frame < std::min(last, count); ++frame) {
            slots[frame].store(nullptr, std::memory_order_relaxed);
            kept[frame].reset();
        }
    }

    // Where a frame is: still to bake, being baked, or done (a frame that
    // couldn't be baked is done too, and drawn whole).
    enum class State : std::uint8_t { waiting, baking, done };
    State state(std::size_t frame) const { return static_cast<State>(states[std::min(frame, count - 1)].load(std::memory_order_relaxed)); }

    // The frame workers start from, and go on from: the playhead's, so what
    // is looked at bakes first, then what plays next.
    void focusOn(std::size_t frame) { focus.store(std::min(frame, count - 1), std::memory_order_relaxed); }

    // Workers: the next frame to bake, the first after the focus not yet
    // taken (wrapping to the start), or none left.
    std::optional<std::size_t> claim() {
        const auto from = focus.load(std::memory_order_relaxed);
        // Every frame from the focus to the last one taken from it is taken:
        // the search goes on from there.
        const auto last = hint.load(std::memory_order_relaxed);
        auto step = static_cast<std::size_t>(last >> 32) == from ? static_cast<std::size_t>(last & 0xffffffffu) : 0;
        for (; step < count; ++step) {
            const auto frame = (from + step) % count;
            auto expected = waiting;
            if (states[frame].load(std::memory_order_relaxed) == waiting && states[frame].compare_exchange_strong(expected, baking, std::memory_order_relaxed)) {
                if (budget > 0 && !makeRoom(step)) {
                    states[frame].store(waiting, std::memory_order_relaxed);
                    reached.store(std::max<std::size_t>(1, step), std::memory_order_relaxed);
                    return std::nullopt;
                }
                hint.store(hintAt(from, step), std::memory_order_relaxed);
                return frame;
            }
        }
        hint.store(hintAt(from, count), std::memory_order_relaxed);
        return std::nullopt;
    }
    // Workers: whether a frame was still to bake, and is now this worker's.
    bool claim(std::size_t frame) {
        auto expected = waiting;
        return frame < count && states[frame].compare_exchange_strong(expected, baking, std::memory_order_relaxed);
    }
    // A frame baked, and the fingerprint (its hash) of what it depends on.
    void publish(std::size_t frame, std::shared_ptr<const Frame> result, std::uint64_t print) {
        if (states[frame].load(std::memory_order_relaxed) == done) { return; }
        prints[frame] = print;
        kept[frame] = std::move(result);
        slots[frame].store(kept[frame].get(), std::memory_order_release);
        states[frame].store(done, std::memory_order_release);
        finished.fetch_add(1, std::memory_order_relaxed);
    }
    // A claimed frame given back unbaked (its worker was stopped), for the
    // next claim to find again.
    void release(std::size_t frame) {
        auto expected = baking;
        if (states[frame].compare_exchange_strong(expected, waiting, std::memory_order_relaxed)) { hint.store(~std::uint64_t {0}, std::memory_order_relaxed); }
    }
    // A frame that could not be baked: it is drawn whole, as before it was.
    void skip(std::size_t frame) {
        if (states[frame].exchange(done, std::memory_order_relaxed) != done) { finished.fetch_add(1, std::memory_order_relaxed); }
    }
    std::size_t remaining() const { return count - std::min(finished.load(std::memory_order_relaxed), count); }
    double progress() const { return static_cast<double>(count - remaining()) / static_cast<double>(count); }
    bool complete() const { return remaining() == 0; }

    // Takes over `previous`'s frames, before any worker starts: a frame
    // whose fingerprint matches one of them is that frame. Only from a bake
    // of the same settings, which no fingerprint holds.
    void inherit(const Bake& previous) {
        if (previous.rate != rate || previous.samples != samples || !(previous.reach == reach) || !(previous.settings == settings)) {
            return;
        }
        const std::lock_guard<std::mutex> lock(previous.letting);
        for (std::size_t index = 0; index < previous.count; ++index) {
            // A frame's print and drawing are written before it is published.
            if (previous.slots[index].load(std::memory_order_acquire) != nullptr) { reusable.emplace(previous.prints[index], previous.kept[index]); }
        }
    }
    // Workers: an inherited frame with this fingerprint, if any.
    std::shared_ptr<const Frame> inherited(std::uint64_t print) const {
        const std::lock_guard<std::mutex> lock(letting);
        const auto found = reusable.find(print);
        return found != reusable.end() ? found->second : nullptr;
    }

private:
    static constexpr std::uint8_t waiting = static_cast<std::uint8_t>(State::waiting), baking = static_cast<std::uint8_t>(State::baking), done = static_cast<std::uint8_t>(State::done);
    // The focus and how far from it the last claim was, in one word.
    static std::uint64_t hintAt(std::size_t from, std::size_t step) { return (static_cast<std::uint64_t>(from) << 32) | static_cast<std::uint64_t>(step); }
    // Whether there is memory for one more frame, `step` from the playhead:
    // made, if need be, by letting go of frames that are further from it.
    bool makeRoom(std::size_t step) {
        if (FrameMemory::used() - retiring.load(std::memory_order_relaxed) <= budget) { return true; }
        const std::lock_guard<std::mutex> lock(letting);
        const auto now = std::chrono::steady_clock::now();
        // Anything but the render thread looks at a frame for a moment only.
        std::erase_if(retired, [&](const Retired& frame) {
            if (now - frame.since < std::chrono::seconds(2) || frame.frame.get() == reading.load(std::memory_order_seq_cst)) { return false; }
            retiring.fetch_sub(frame.bytes, std::memory_order_relaxed);
            return true;
        });
        const auto over = [this](std::int64_t limit) { return FrameMemory::used() - retiring.load(std::memory_order_relaxed) > limit; };
        // What an edit left unlike it was goes first.
        if (over(budget)) { reusable.clear(); }
        if (!over(budget)) { return true; }
        // A frame just played may be played again, but less likely than one to come.
        const auto from = focus.load(std::memory_order_relaxed);
        const auto distance = [&](std::size_t frame) {
            const auto ahead = (frame + count - from) % count;
            return std::min(ahead, 4 * (count - ahead));
        };
        std::vector<std::pair<std::size_t, std::size_t>> further;
        for (std::size_t frame = 0; frame < count; ++frame) {
            if (states[frame].load(std::memory_order_acquire) == done && kept[frame] != nullptr && distance(frame) > step) { further.push_back({distance(frame), frame}); }
        }
        std::sort(further.rbegin(), further.rend());
        // A good few at once, so this is seldom done.
        for (const auto& [away, frame] : further) {
            if (!over(budget - budget / 10)) { break; }
            slots[frame].store(nullptr, std::memory_order_seq_cst);
            const auto bytes = kept[frame].use_count() == 1 ? kept[frame]->memory.held() : 0;
            retiring.fetch_add(bytes, std::memory_order_relaxed);
            retired.push_back({std::move(kept[frame]), now, bytes});
            kept[frame].reset();
            finished.fetch_sub(1, std::memory_order_relaxed);
            states[frame].store(waiting, std::memory_order_release);
        }
        hint.store(~std::uint64_t {0}, std::memory_order_relaxed);
        return !over(budget);
    }
    struct Retired {
        std::shared_ptr<const Frame> frame;
        std::chrono::steady_clock::time_point since;
        std::int64_t bytes = 0;
    };
    // Guards which frames are let go, and what was taken over.
    mutable std::mutex letting;
    std::vector<Retired> retired;
    std::atomic<std::int64_t> retiring {0};
    mutable std::atomic<const Frame*> reading {nullptr};
    std::atomic<std::size_t> reached {0};
    const double samples, rate;
    const std::size_t count;
    std::unique_ptr<std::atomic<const Frame*>[]> slots;
    std::unique_ptr<std::atomic<std::uint8_t>[]> states;
    // Each frame's owner and fingerprint, written by the one worker that
    // claimed it, before its slot is published.
    std::unique_ptr<std::shared_ptr<const Frame>[]> kept;
    std::unique_ptr<std::uint64_t[]> prints;
    std::unordered_map<std::uint64_t, std::shared_ptr<const Frame>> reusable;
    std::atomic<std::size_t> focus {0}, finished {0};
    std::atomic<std::uint64_t> hint {0};
};
}
