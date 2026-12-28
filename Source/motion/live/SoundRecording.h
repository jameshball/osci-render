#pragma once

#include "CaptureEnding.h"
#include "../model/AssetKinds.h"
#include <JuceHeader.h>
#include <array>
#include <atomic>
#include <cmath>
#include <vector>

namespace motion {
// A live sound being recorded, in stereo, losing nothing, into a file of its own
// that goes with this. The input's thread leaves its samples here; a thread of
// its own writes them.
class SoundRecording final : private juce::Thread {
public:
    // What a source can hold, less what may still be on its way: ten minutes or
    // so.
    static constexpr juce::int64 mostBytes = static_cast<juce::int64>(maximumSourceBytes) - 2 * 1024 * 1024;

    // Where on the timeline it starts, against its clip: `blank` seconds of
    // silence first when the clip had started already, or the first `skip`
    // seconds left out when it hadn't yet.
    explicit SoundRecording(double blank = 0, double skip = 0) : juce::Thread("osci-motion sound recording"), silence(blank), leftOut(skip) {
        folder().createDirectory();
        startThread(juce::Thread::Priority::normal);
    }
    ~SoundRecording() override {
        discarded.store(true);
        stopThread(-1);
        file.deleteFile();
    }

    // The input's thread, which it never holds up.
    void take(const float* const* channels, int count, int frames, double rate) {
        if (endedAt.load(std::memory_order_relaxed) >= 0 || frames <= 0 || count <= 0 || !(rate > 0)) { return; }
        if (sampleRate.load(std::memory_order_relaxed) == 0) {
            // Its first sample was when this block began.
            firstAt.store(now() - frames / rate, std::memory_order_relaxed);
            sampleRate.store(rate, std::memory_order_release);
        } else if (sampleRate.load(std::memory_order_relaxed) != rate) {
            end(CaptureEnding::stopped);
            return;
        }
        const auto room = queue.write(std::min(frames, queue.getFreeSpace()));
        for (int side = 0; side < 2; ++side) {
            const auto* from = channels[std::min(side, count - 1)];
            if (from == nullptr) { from = channels[0]; }
            const auto put = [&](int start, int size, int at) {
                if (from != nullptr) { juce::FloatVectorOperations::copy(waiting[static_cast<std::size_t>(side)].data() + start, from + at, size); } else { juce::FloatVectorOperations::clear(waiting[static_cast<std::size_t>(side)].data() + start, size); }
            };
            if (room.blockSize1 > 0) { put(room.startIndex1, room.blockSize1, 0); }
            if (room.blockSize2 > 0) { put(room.startIndex2, room.blockSize2, room.blockSize1); }
        }
    }
    // Since it began.
    double seconds() const { return (endedAt.load() >= 0 ? endedAt.load() : now()) - began; }
    bool empty() const { return sampleRate.load() == 0; }
    CaptureEnding ending() const { return why.load(); }
    // It stops by itself, keeping what came before.
    void end(CaptureEnding reason) {
        auto none = CaptureEnding::none;
        if (why.compare_exchange_strong(none, reason)) { stop(); }
    }
    void stop() {
        auto open = -1.0;
        endedAt.compare_exchange_strong(open, now());
    }

    // The finished sound; on a worker, after stop.
    juce::Result finish(juce::MemoryBlock& data) {
        stop();
        waitForThreadToExit(-1);
        if (failure.isNotEmpty()) { return juce::Result::fail(failure); }
        if (!file.existsAsFile() || !file.loadFileAsData(data) || data.isEmpty()) { return juce::Result::fail("Nothing arrived while recording."); }
        if (data.getSize() > maximumSourceBytes) { return juce::Result::fail("The recording is too large to keep."); }
        return juce::Result::ok();
    }

    // Recordings left by a crash, some time ago.
    static void sweep() {
        for (const auto& left : folder().findChildFiles(juce::File::findFiles, false, "*.flac")) {
            if (juce::Time::getCurrentTime() - left.getLastModificationTime() > juce::RelativeTime::hours(1)) { left.deleteFile(); }
        }
    }

private:
    static double now() { return juce::Time::getMillisecondCounterHiRes() / 1000; }
    static juce::File folder() { return juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("osci-motion recordings"); }

    void run() override {
        while (sampleRate.load(std::memory_order_acquire) == 0) {
            if (threadShouldExit() || discarded.load() || endedAt.load() >= 0) { return; }
            wait(5);
        }
        const auto rate = sampleRate.load();
        juce::FlacAudioFormat format;
        std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
        const auto writer = stream != nullptr ? format.createWriterFor(stream, juce::AudioFormatWriterOptions().withSampleRate(rate).withNumChannels(2).withBitsPerSample(16)) : nullptr;
        if (writer == nullptr) {
            failure = "Couldn't write the recording. Check that this computer's disk has room.";
            end(CaptureEnding::failed);
            return;
        }
        // Silence up to where the sound begins, or its start left out.
        const auto offset = silence + firstAt.load() - (began + leftOut);
        auto skipped = static_cast<juce::int64>(std::llround(std::max(0.0, -offset) * rate));
        juce::AudioBuffer<float> block(2, 4096);
        block.clear();
        auto fine = true;
        for (auto left = static_cast<juce::int64>(std::llround(std::max(0.0, offset) * rate)); left > 0 && fine; left -= block.getNumSamples()) {
            fine = writer->writeFromAudioSampleBuffer(block, 0, static_cast<int>(std::min<juce::int64>(left, block.getNumSamples())));
        }
        juce::int64 count = 0;
        while (fine && !threadShouldExit() && !discarded.load()) {
            const auto ready = std::min(queue.getNumReady(), block.getNumSamples());
            if (ready == 0) {
                if (endedAt.load() >= 0) { break; }
                wait(5);
                continue;
            }
            {
                const auto space = queue.read(ready);
                for (int side = 0; side < 2; ++side) {
                    if (space.blockSize1 > 0) { block.copyFrom(side, 0, waiting[static_cast<std::size_t>(side)].data() + space.startIndex1, space.blockSize1); }
                    if (space.blockSize2 > 0) { block.copyFrom(side, space.blockSize1, waiting[static_cast<std::size_t>(side)].data() + space.startIndex2, space.blockSize2); }
                }
            }
            const auto without = static_cast<int>(std::min<juce::int64>(skipped, ready));
            skipped -= without;
            if (ready > without) { fine = writer->writeFromAudioSampleBuffer(block, without, ready - without); }
            const auto before = count / static_cast<juce::int64>(rate);
            count += ready;
            if (count / static_cast<juce::int64>(rate) != before && file.getSize() > mostBytes) { end(CaptureEnding::size); }
        }
        // A full disk stops it, usually: what is there already is kept.
        if (!fine && !discarded.load()) {
            if (count < static_cast<juce::int64>(rate)) { failure = "The recording stopped as it began. Check that this computer's disk has room."; }
            end(failure.isNotEmpty() ? CaptureEnding::failed : CaptureEnding::stopped);
        }
    }

    const double silence, leftOut;
    const juce::File file {folder().getChildFile(juce::Uuid().toString() + ".flac")};
    const double began = now();
    static constexpr int room = 1 << 18;
    // Plain samples: a juce::AudioBuffer notes whether it is clear, which both
    // threads would touch at once.
    std::array<std::vector<float>, 2> waiting {std::vector<float>(room), std::vector<float>(room)};
    juce::AbstractFifo queue {room};
    std::atomic<double> sampleRate {0}, firstAt {0}, endedAt {-1};
    std::atomic<CaptureEnding> why {CaptureEnding::none};
    std::atomic<bool> discarded {false};
    // Set by the thread, read once it has ended.
    juce::String failure;
};
}
