#pragma once

#include "Camera.h"
#include <cmath>
#include <map>
#include <tuple>

// A camera read on a thread of its own, where the system leaves that to the
// app: Windows and Linux.
namespace motion::camera {

// The size and speed asked of a camera: as much as a trace can use, and no
// more to shrink.
struct Shape {
    static constexpr int mostWidth = 1280, mostHeight = 720;
    static constexpr double wantedRate = 30, smoothRate = 24;

    int width = mostWidth, height = mostHeight;
    // 0 if the camera doesn't say.
    double rate = 0;

    // Smooth first, then large: many cameras only manage their larger pictures
    // thirty times a second when they are compressed.
    bool betterThan(const Shape& other) const { return rank() > other.rank(); }

private:
    std::tuple<bool, bool, int, double> rank() const {
        const auto speed = rate > 0 ? rate : wantedRate;
        const auto fits = width <= mostWidth && height <= mostHeight;
        return {speed >= smoothRate, fits, fits ? width * height : -width * height, -std::abs(std::round(speed) - wantedRate)};
    }
};

// What the thread and the stream share. The thread keeps it until the camera
// is closed, which can be after the stream has gone.
class Reading {
public:
    Reading(juce::String device, Receive receiver) : id(std::move(device)), receive(std::move(receiver)) {}

    const juce::String id;
    // Signalled when the stream goes, and by whatever else the thread waits for.
    juce::WaitableEvent wake;

    bool gone() const { return stopping.load(); }
    State state() const { return now.load(); }
    void become(State state) { now.store(state); }
    void deliver(const Picture& picture) {
        const juce::ScopedLock lock(delivering);
        if (receive == nullptr) { return; }
        now.store(State::running);
        receive(picture);
    }

private:
    friend class ThreadStream;
    // Held while a picture is taken in, so that none is once the stream has gone.
    juce::CriticalSection delivering;
    Receive receive;
    std::atomic<State> now {State::starting};
    std::atomic<bool> stopping {false};
    juce::WaitableEvent closed {true};
};

class ThreadStream final : public Stream {
public:
    // Opens the camera, reads it until it is gone() or can't go on, and
    // closes it.
    using Read = void (*)(const std::shared_ptr<Reading>&);

    // `earlier`: the same camera's streams before this. Closing takes a
    // moment, and until then the camera would look as if another app had it.
    ThreadStream(std::shared_ptr<Reading> own, std::vector<std::shared_ptr<Reading>> earlier, Read read) : reading(std::move(own)) {
        const auto started = juce::Thread::launch([mine = reading, before = std::move(earlier), read] {
            for (const auto& each : before) {
                if (each->gone()) { each->closed.wait(5000); }
            }
            if (!mine->gone()) { read(mine); }
            mine->closed.signal();
        });
        if (!started) {
            reading->become(State::failed);
            reading->closed.signal();
        }
    }
    ~ThreadStream() override {
        reading->stopping.store(true);
        reading->wake.signal();
        const juce::ScopedLock lock(reading->delivering);
        reading->receive = nullptr;
    }
    State state() const override { return reading->state(); }

private:
    const std::shared_ptr<Reading> reading;
};

// Opens cameras, each once it is closed. Message thread.
class ThreadStreams {
public:
    std::unique_ptr<Stream> open(const juce::String& id, Receive receive, ThreadStream::Read read) {
        auto& known = readings[id];
        std::vector<std::shared_ptr<Reading>> earlier;
        for (const auto& each : known) {
            if (auto still = each.lock()) { earlier.push_back(std::move(still)); }
        }
        auto reading = std::make_shared<Reading>(id, std::move(receive));
        known.assign(earlier.begin(), earlier.end());
        known.push_back(reading);
        return std::make_unique<ThreadStream>(std::move(reading), std::move(earlier), read);
    }

private:
    std::map<juce::String, std::vector<std::weak_ptr<Reading>>> readings;
};
}
