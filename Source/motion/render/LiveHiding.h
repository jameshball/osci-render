#pragma once

#include "HiddenLines.h"
#include "../model/LiveSounds.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace motion::hidden {
// Hidden lines, lights and mirrors for a picture that follows a sound coming
// in, which can't be baked: each frame is worked out as it's wanted, several at
// once, and drawn at the moment it was worked out for. So lines and what hides
// them are always of one moment: a scene that takes long to work out is later,
// or has fewer frames a second, but never torn.
class LiveHider {
public:
    struct Shown {
        std::unique_ptr<const Frame> frame;
        // The bake it stands in for, whose clips it names; and the moment it is
        // of, on the timeline and by the clock (see LiveMoment).
        const Bake* of = nullptr;
        double time = 0, wall = 0;
        bool still = false;
        std::uint64_t order = 0;
    };

    explicit LiveHider(LiveSounds& liveSounds) : sounds(liveSounds) {}
    ~LiveHider() {
        {
            const std::lock_guard<std::mutex> lock(mutex);
            quitting = true;
            if (current != nullptr) { current->cancel.store(true); }
        }
        wake.notify_all();
        for (auto& worker : workers) { worker->stopThread(-1); }
    }

    // Message thread. The picture to work out, by its bake; none when nothing
    // in it both follows a live sound and needs one.
    void follow(std::shared_ptr<Bake> bake, double sampleRate) {
        if (bake == nullptr && current == nullptr) { return; }
        auto next = bake != nullptr ? std::make_shared<Job>(std::move(bake), sampleRate) : nullptr;
        if (next != nullptr && workers.empty()) {
            // Each has all of the picture in memory, so only a few.
            const auto cores = std::thread::hardware_concurrency();
            const auto count = std::clamp(cores / 2, 1u, 4u);
            for (unsigned index = 0; index < count; ++index) {
                workers.push_back(std::make_unique<Worker>(*this));
                workers.back()->startThread(juce::Thread::Priority::normal);
            }
        }
        {
            const std::lock_guard<std::mutex> lock(mutex);
            if (current != nullptr) { current->cancel.store(true); }
            current = std::move(next);
        }
        wake.notify_all();
    }

    // The thread that draws, before each picture: where the timeline is, whether
    // it is stopped, and that a sound is coming in there. Never waits.
    void want(double time, bool still) {
        wantedStill.store(still, std::memory_order_relaxed);
        wantedTime.store(time, std::memory_order_relaxed);
        wantedAt.store(clock(), std::memory_order_release);
    }
    // The newest frame for that bake, which stays until the next is read; none
    // until there is one.
    const Shown* read(const Bake* bake) const {
        for (;;) {
            const auto* shown = newest.load(std::memory_order_acquire);
            reading.store(shown, std::memory_order_seq_cst);
            if (newest.load(std::memory_order_seq_cst) == shown) { return shown != nullptr && shown->of == bake ? shown : nullptr; }
        }
    }

    // Message thread: how many frames it has worked out so far, to say how fast
    // that goes; none while nothing waits for one.
    std::optional<std::uint64_t> workedOut() const { return wanted() ? std::optional(finished.load(std::memory_order_relaxed)) : std::nullopt; }

    static double clock() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
    static constexpr double framesPerSecond = 60;

private:
    struct Job {
        Job(std::shared_ptr<Bake> bake, double rate) : bake(std::move(bake)), sampleRate(rate) {}
        const std::shared_ptr<Bake> bake;
        const double sampleRate;
        std::atomic<bool> cancel {false};
    };
    class Worker final : public juce::Thread {
    public:
        explicit Worker(LiveHider& hider) : juce::Thread("Live hidden lines"), owner(hider) {}
        void run() override {
            std::shared_ptr<Job> job;
            for (;;) {
                {
                    std::unique_lock<std::mutex> lock(owner.mutex);
                    owner.wake.wait(lock, [&] { return owner.quitting || (owner.current != nullptr && owner.current != job); });
                    if (owner.quitting) { return; }
                    job = owner.current;
                }
                try {
                    owner.work(*job);
                } catch (...) {
                    // Out of memory, say: the baked frames are drawn instead.
                }
            }
        }

    private:
        LiveHider& owner;
    };

    void work(Job& job) {
        // Made once a sound is on, not whenever something might follow one.
        while (!wanted()) {
            if (job.cancel.load()) { return; }
            juce::Thread::sleep(20);
        }
        const PreparedComposition composition(*job.bake->project, job.sampleRate, &job.cancel, CompositionPurpose::culling, job.bake->reach, job.bake->loudness, &sounds);
        if (composition.preparationError.isNotEmpty()) { return; }
        const auto workspace = std::make_unique<Workspace>();
        std::uint64_t made = 0;
        while (!job.cancel.load(std::memory_order_relaxed)) {
            // One frame each sixtieth of a second, to whoever is free first.
            const auto turn = static_cast<std::uint64_t>(clock() * framesPerSecond);
            auto last = taken.load(std::memory_order_relaxed);
            if (!wanted() || last >= turn || !taken.compare_exchange_strong(last, turn)) {
                juce::Thread::sleep(1);
                continue;
            }
            const auto time = wantedTime.load(std::memory_order_relaxed);
            const auto wall = composition.liveNow(time);
            if (!wall.has_value()) { continue; }
            const auto still = wantedStill.load(std::memory_order_relaxed);
            liveMoment() = {time, ++made, *wall, still};
            auto frame = cull(composition, time, *workspace, &job.cancel);
            if (frame == nullptr) { return; }
            publish(std::move(frame), job, {time, made, *wall, still}, turn);
        }
    }
    bool wanted() const { return clock() - wantedAt.load(std::memory_order_acquire) < .25; }

    void publish(std::unique_ptr<const Frame> frame, const Job& job, const LiveMoment& moment, std::uint64_t order) {
        auto shown = std::make_unique<Shown>();
        shown->frame = std::move(frame);
        shown->of = job.bake.get();
        shown->time = moment.time;
        shown->wall = moment.wall;
        shown->still = moment.still;
        shown->order = order;
        const std::lock_guard<std::mutex> lock(mutex);
        // One begun later has been shown already.
        if (current == nullptr || current.get() != &job || (!kept.empty() && kept.back()->order >= order)) { return; }
        newest.store(shown.get(), std::memory_order_seq_cst);
        finished.fetch_add(1, std::memory_order_relaxed);
        kept.push_back(std::move(shown));
        const auto* held = reading.load(std::memory_order_seq_cst);
        std::erase_if(kept, [&](const auto& each) { return each.get() != held && each != kept.back(); });
    }

    LiveSounds& sounds;
    std::mutex mutex;
    std::condition_variable wake;
    std::shared_ptr<Job> current;
    bool quitting = false;
    std::vector<std::unique_ptr<Worker>> workers;
    std::vector<std::unique_ptr<const Shown>> kept;
    std::atomic<const Shown*> newest {nullptr};
    mutable std::atomic<const Shown*> reading {nullptr};
    std::atomic<double> wantedTime {0}, wantedAt {-1};
    std::atomic<bool> wantedStill {false};
    std::atomic<std::uint64_t> taken {0}, finished {0};
};
}
