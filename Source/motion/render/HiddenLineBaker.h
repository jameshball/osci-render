#pragma once

#include "HiddenLineFingerprint.h"
#include "HiddenLines.h"
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <functional>
#include <limits>
#include <thread>

namespace motion::hidden {
// Bakes a composition's hidden lines on worker threads, each with its own
// prepared copy of the project (a prepared composition is rendered by one
// thread at a time), from the bake's focus on (see Bake::claim).
class Baker {
public:
    Baker() = default;
    ~Baker() {
        {
            const std::lock_guard<std::mutex> lock(mutex);
            quitting = true;
            if (current != nullptr) { current->cancel.store(true); }
        }
        wake.notify_all();
        for (auto& worker : workers) { worker->stopThread(-1); }
    }

    // Replaces any bake in progress. Its workers run at low priority, so they
    // can use every core but two (at most `most`) without the editor, the
    // Scope or the audio waiting on them. `frames` caps how many it bakes
    // (from the first on) before stopping.
    //
    // The workers are made once and kept: an edit only hands them new work,
    // so a drag never waits for threads to be made and scheduled.
    void start(std::shared_ptr<Bake> bake, double sampleRate, std::size_t firstFrame, unsigned most = 8, std::size_t frames = std::numeric_limits<std::size_t>::max()) {
        stop();
        if (bake == nullptr || bake->project == nullptr || bake->complete()) { return; }
        bake->focusOn(firstFrame);
        bake->goOn();
        const auto cores = std::thread::hardware_concurrency();
        const auto pool = std::clamp<unsigned>(cores > 2 ? cores - 2 : 1u, 1u, 8u);
        while (workers.size() < pool) {
            workers.push_back(std::make_unique<Worker>(*this, static_cast<unsigned>(workers.size())));
            workers.back()->startThread(juce::Thread::Priority::low);
        }
        auto job = std::make_shared<Job>();
        job->bake = std::move(bake);
        job->sampleRate = sampleRate;
        job->threads = std::clamp<unsigned>(most, 1u, pool);
        job->left.store(frames);
        {
            const std::lock_guard<std::mutex> lock(mutex);
            job->generation = ++generation;
            current = std::move(job);
        }
        wake.notify_all();
    }
    // Whether its workers have all done what they could.
    bool idle() const {
        const std::lock_guard<std::mutex> lock(mutex);
        return current == nullptr || current->ended.load() >= current->threads;
    }
    // Stops the bake without waiting: its workers finish the step they are
    // on, so an edit never waits for a frame.
    void stop() {
        const std::lock_guard<std::mutex> lock(mutex);
        if (current != nullptr) { current->cancel.store(true); }
        current.reset();
    }

    // Every frame, on this thread and helpers, before an export renders.
    static void bakeAll(Bake& bake, double sampleRate, const std::atomic<bool>& cancel) { bakeRange(bake, sampleRate, 0, bake.frameCount(), cancel); }
    // The frames from `first` to `last`. `worked` counts them as they are done.
    static void bakeRange(Bake& bake, double sampleRate, std::size_t first, std::size_t last, const std::atomic<bool>& cancel, std::atomic<std::size_t>* worked = nullptr) {
        bake.focusOn(first);
        // A few in a row to each worker: what one frame needed worked out (a
        // mesh that lasts for several of them), and often its lines, the next
        // needs too.
        constexpr std::size_t inARow = 5;
        std::atomic<std::size_t> rows {0};
        onThreads(std::thread::hardware_concurrency(), [&] {
            std::size_t frame = 0, end = 0;
            run(bake, sampleRate, [&]() -> std::optional<std::size_t> {
                for (;;) {
                    if (frame == end) {
                        frame = first + rows.fetch_add(1, std::memory_order_relaxed) * inARow;
                        end = frame + inARow;
                    }
                    if (frame >= std::min(last, bake.frameCount())) { return std::nullopt; }
                    if (bake.claim(frame++)) { return frame - 1; }
                    if (worked != nullptr) { worked->fetch_add(1, std::memory_order_relaxed); }
                }
            }, cancel, worked);
        });
    }
    // The frames `times` fall in, each once.
    static std::vector<std::size_t> framesAt(const Bake& bake, const std::vector<double>& times) {
        std::vector<std::size_t> frames;
        for (const auto time : times) { frames.push_back(bake.frameOf(time)); }
        std::sort(frames.begin(), frames.end());
        frames.erase(std::unique(frames.begin(), frames.end()), frames.end());
        return frames;
    }
    // Only the frames `times` fall in, likewise: what a look at a few frames
    // needs. For a bake nothing else is baking.
    static void bakeFrames(Bake& bake, double sampleRate, const std::vector<double>& times, const std::atomic<bool>& cancel, std::atomic<std::size_t>* worked = nullptr) {
        const auto frames = framesAt(bake, times);
        std::atomic<std::size_t> taken {0};
        const auto next = [&]() -> std::optional<std::size_t> {
            const auto index = taken.fetch_add(1, std::memory_order_relaxed);
            return index < frames.size() ? std::optional(frames[index]) : std::nullopt;
        };
        onThreads(static_cast<unsigned>(std::min<std::size_t>(frames.size(), std::thread::hardware_concurrency())), [&] { run(bake, sampleRate, next, cancel, worked); });
    }

    // Bakes a composition as it is drawn from start to end, for an export: all
    // of a short one at once, and a long one a stretch at a time, letting go
    // of what has been drawn, so its frames are never all in memory.
    class Ahead {
    public:
        Ahead(Bake& bake, double sampleRate, const std::atomic<bool>& cancel, std::atomic<std::size_t>* worked = nullptr) : bake(bake), sampleRate(sampleRate), cancel(cancel), worked(worked) {}
        static bool inStretches(const Bake& bake) { return static_cast<double>(bake.frameCount()) > 2 * stretch * bake.frameRate(); }
        // Before anything at `time` is drawn, each no earlier than the last.
        void reach(double time) {
            if (time < until) { return; }
            const auto frame = bake.frameOf(time), count = bake.frameCount();
            const auto each = static_cast<std::size_t>(stretch * bake.frameRate());
            // The beam may still be drawing one from a moment ago.
            const auto lately = static_cast<std::size_t>(std::ceil(bake.frameRate()));
            if (frame > lately) {
                bake.forget(forgotten, frame - lately);
                forgotten = frame - lately;
            }
            const auto last = inStretches(bake) ? std::min(count, std::max(baked, frame) + each) : count;
            bakeRange(bake, sampleRate, baked, last, cancel, worked);
            baked = last;
            until = baked >= count ? std::numeric_limits<double>::infinity() : bake.timeOf(baked - 1);
        }

    private:
        static constexpr double stretch = 30;
        Bake& bake;
        const double sampleRate;
        const std::atomic<bool>& cancel;
        std::atomic<std::size_t>* const worked;
        std::size_t baked = 0, forgotten = 0;
        double until = -std::numeric_limits<double>::infinity();
    };

private:
    // One bake, shared by the workers it asks for.
    struct Job {
        std::shared_ptr<Bake> bake;
        double sampleRate = 0.0;
        unsigned threads = 1;
        std::uint64_t generation = 0;
        std::atomic<bool> cancel {false};
        std::atomic<std::size_t> left {0};
        std::atomic<unsigned> ended {0};
    };
    class Worker final : public juce::Thread {
    public:
        Worker(Baker& baker, unsigned index) : juce::Thread("Hidden line bake"), baker(baker), index(index) {}
        void run() override {
            std::uint64_t ran = 0;
            for (;;) {
                std::shared_ptr<Job> job;
                {
                    std::unique_lock<std::mutex> lock(baker.mutex);
                    baker.wake.wait(lock, [&] { return baker.quitting || (baker.current != nullptr && baker.current->generation != ran && index < baker.current->threads); });
                    if (baker.quitting) { return; }
                    job = baker.current;
                }
                ran = job->generation;
                Baker::run(*job->bake, job->sampleRate, [&job]() -> std::optional<std::size_t> {
                    auto count = job->left.load(std::memory_order_relaxed);
                    do {
                        if (count == 0) { return std::nullopt; }
                    } while (!job->left.compare_exchange_weak(count, count - 1, std::memory_order_relaxed));
                    return job->bake->claim();
                }, job->cancel);
                ++job->ended;
            }
        }

    private:
        Baker& baker;
        unsigned index;
    };

    // `work` on up to eight threads, this one among them.
    template <typename Work>
    static void onThreads(unsigned wanted, Work&& work) {
        const auto threads = std::clamp<unsigned>(wanted, 1u, 8u);
        std::vector<std::thread> helpers;
        for (unsigned index = 1; index < threads; ++index) { helpers.emplace_back(work); }
        work();
        for (auto& helper : helpers) { helper.join(); }
    }
    // Bakes the frames `next()` hands out until it has none.
    template <typename Next>
    static void run(Bake& bake, double sampleRate, Next&& next, const std::atomic<bool>& cancel, std::atomic<std::size_t>* worked = nullptr) {
        if (cancel.load()) { return; }
        const PreparedPointFrames::Waiting waiting;
        // A worker that fails gives its frames up, drawn whole, so the bake
        // still finishes.
        const auto done = [worked] {
            if (worked != nullptr) { worked->fetch_add(1, std::memory_order_relaxed); }
        };
        const auto giveUp = [&bake, &next, &done](std::optional<std::size_t> frame) {
            for (; frame.has_value(); frame = next()) {
                bake.skip(*frame);
                done();
            }
        };
        std::unique_ptr<PreparedComposition> composition;
        try {
            composition = std::make_unique<PreparedComposition>(*bake.project, sampleRate, &cancel, CompositionPurpose::culling, bake.reach, bake.loudness);
        } catch (...) {
            if (!cancel.load()) { giveUp(next()); }
            return;
        }
        auto workspace = std::make_unique<Workspace>();
        // The last frame this worker culled and what it depended on: a frame
        // that depends on just the same is the same, and shared; so is one
        // the bake took over from the bake before it.
        Fingerprint lastPrint, print;
        std::shared_ptr<const Frame> last;
        while (!cancel.load(std::memory_order_relaxed)) {
            const auto frame = next();
            if (!frame.has_value()) { return; }
            try {
                const auto time = bake.timeOf(*frame);
                print.take(*composition, time);
                const auto hash = print.hash();
                if (last != nullptr && print == lastPrint) {
                    bake.publish(*frame, last, hash);
                    done();
                    continue;
                }
                auto inherited = bake.inherited(hash);
                if (inherited != nullptr) {
                    bake.publish(*frame, std::move(inherited), hash);
                    done();
                    continue;
                }
                std::shared_ptr<const Frame> result = cull(*composition, time, *workspace, &cancel);
                if (result == nullptr) {
                    // Cancelled mid-frame: it is free for whoever bakes next.
                    bake.release(*frame);
                    return;
                }
                last = result;
                std::swap(lastPrint, print);
                bake.publish(*frame, std::move(result), hash);
                done();
            } catch (...) {
                last.reset();
                giveUp(frame);
                return;
            }
        }
    }

    // Guards the current job, for the workers' waits.
    mutable std::mutex mutex;
    std::condition_variable wake;
    std::shared_ptr<Job> current;
    std::uint64_t generation = 0;
    bool quitting = false;
    std::vector<std::unique_ptr<Worker>> workers;
};
}
