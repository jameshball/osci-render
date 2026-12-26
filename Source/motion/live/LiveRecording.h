#pragma once

#include "CaptureEnding.h"
#include "TextureSource.h"
#include "../model/AssetKinds.h"
#include <osci_render_core/osci_render_core.h>
#include <atomic>
#include <memory>
#include <vector>

namespace motion {

// A live picture being recorded: a small video, without sound, of the picture
// itself, so how it is traced can still be changed afterwards. FFmpeg writes it
// as it goes, to a file of its own that goes with this; nothing is held in
// memory but the newest picture.
class LiveRecording final : private juce::Thread {
public:
    static constexpr double frameRate = 30;
    // As large as a trace can use.
    static constexpr int dimension = 512;
    // What a source can hold, less what a video's index may add at the end. At
    // the rate it's written, nearly nine minutes.
    static constexpr juce::int64 mostBytes = static_cast<juce::int64>(maximumSourceBytes) - 2 * 1024 * 1024;

    // Where on the timeline it starts, against its clip: `blank` seconds of
    // black first when the clip had started already, or the first `skip`
    // seconds left out when it hadn't yet.
    struct Place {
        double blank = 0, skip = 0;
    };

    LiveRecording(juce::File encoder, Place where) : juce::Thread("osci-motion live recording"), ffmpeg(std::move(encoder)), place(where) {
        folder().createDirectory();
        startThread(juce::Thread::Priority::normal);
    }
    ~LiveRecording() override {
        discarded.store(true);
        stopThread(-1);
        for (const auto& file : {written, video}) { file.deleteFile(); }
    }

    // The newest picture, on whichever thread it arrives.
    void take(const texture::Frame& frame, bool webcam) {
        if (why.load() != CaptureEnding::none || frame.width <= 0 || frame.height <= 0) { return; }
        if (width.load() == 0) { setSize(frame, webcam); }
        const juce::SpinLock::ScopedLockType alone(takeLock);
        texture::fitInto(frame, webcam, width.load(), height.load(), scratch);
        const juce::SpinLock::ScopedLockType lock(newestLock);
        std::swap(scratch, newest);
        arrivedAt = now();
        if (firstAt < 0) { firstAt = arrivedAt; }
    }
    // Since it began.
    double seconds() const { return (endedAt.load() >= 0 ? endedAt.load() : now()) - began; }
    // Whether anything has arrived to record.
    bool empty() const {
        const juce::SpinLock::ScopedLockType lock(newestLock);
        return firstAt < 0;
    }
    CaptureEnding ending() const { return why.load(); }
    // It stops by itself, keeping what came before: the picture gone (at its
    // last), or no room left (now).
    void end(CaptureEnding reason) {
        auto none = CaptureEnding::none;
        if (!why.compare_exchange_strong(none, reason)) { return; }
        const juce::SpinLock::ScopedLockType lock(newestLock);
        endedAt.store(reason == CaptureEnding::disconnected && arrivedAt >= 0 ? std::min(now(), arrivedAt + 1 / frameRate) : now());
    }
    // Stops now, if it hasn't: what comes after isn't in it.
    void stop() {
        auto open = -1.0;
        endedAt.compare_exchange_strong(open, now());
    }

    // The finished video, once FFmpeg has it all; on a worker, after stop.
    juce::Result finish(juce::MemoryBlock& data) {
        stop();
        waitForThreadToExit(-1);
        if (failure.isNotEmpty()) { return juce::Result::fail(failure); }
        // Its pictures as they are, in the kind of file anything opens. What was
        // written is used itself if that can't be done: on a full disk, say.
        osci::Subprocess wrap;
        const auto wrapped = wrap.start(juce::StringArray {ffmpeg.getFullPathName(), "-nostdin", "-hide_banner", "-loglevel", "error", "-y", "-i", written.getFullPathName(), "-c", "copy", video.getFullPathName()}, osci::Subprocess::Output::discard) && wrap.wait(60000) && wrap.exitedCleanly();
        // Read where it is: on Windows it may still be held open.
        const auto& kept = wrapped ? video : written;
        if (!kept.existsAsFile() || !kept.loadFileAsData(data) || data.isEmpty()) { return juce::Result::fail("Nothing arrived while recording."); }
        if (data.getSize() > maximumSourceBytes) { return juce::Result::fail("The recording is too large to keep."); }
        return juce::Result::ok();
    }

    // Recordings left by a crash, some time ago (another osci-motion may be
    // recording now).
    static void sweep() {
        for (const auto& file : folder().findChildFiles(juce::File::findFiles, false, "*.mp4;*.mkv")) {
            if (juce::Time::getCurrentTime() - file.getLastModificationTime() > juce::RelativeTime::hours(1)) { file.deleteFile(); }
        }
    }

private:
    static double now() { return juce::Time::getMillisecondCounterHiRes() / 1000.0; }
    static juce::File folder() { return juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("osci-motion recordings"); }

    // A webcam's square; another app's picture its own shape. Even both ways,
    // as video asks.
    void setSize(const texture::Frame& frame, bool webcam) {
        const auto scale = webcam ? 1.0 : std::min(1.0, static_cast<double>(dimension) / std::max(frame.width, frame.height));
        const auto even = [&](int size) { return std::max(2, static_cast<int>(std::lround(size * scale / 2)) * 2); };
        height.store(webcam ? dimension : even(frame.height));
        width.store(webcam ? dimension : even(frame.width));
    }

    void run() override {
        // Nothing starts until there is a picture to give it.
        while (empty()) {
            if (threadShouldExit() || discarded.load() || endedAt.load() >= 0) { return; }
            wait(5);
        }
        const auto start = began + place.skip;
        double first;
        {
            const juce::SpinLock::ScopedLockType lock(newestLock);
            first = std::max(firstAt, start);
        }
        osci::WriteProcess encoder;
        if (!encoder.start(command(place.blank + first - start))) {
            failure = "Couldn't start FFmpeg to record.";
            end(CaptureEnding::failed);
            return;
        }
        std::vector<std::uint8_t> picture;
        juce::int64 count = 0;
        while (!threadShouldExit() && !discarded.load()) {
            const auto until = endedAt.load() >= 0 ? endedAt.load() : now();
            const auto due = static_cast<juce::int64>(std::floor((until - first) * frameRate));
            if (count >= due) {
                if (endedAt.load() >= 0) { break; }
                wait(3);
                continue;
            }
            {
                const juce::SpinLock::ScopedLockType lock(newestLock);
                picture = newest;
            }
            // A full disk stops it, usually: what is there already is kept.
            if (encoder.write(picture.data(), picture.size()) != picture.size()) {
                if (count < static_cast<juce::int64>(frameRate)) { failure = "FFmpeg stopped as it began to record. Check that this computer's disk has room."; }
                end(failure.isNotEmpty() ? CaptureEnding::failed : CaptureEnding::stopped);
                break;
            }
            ++count;
            if (count % 30 == 0 && written.getSize() > mostBytes) { end(CaptureEnding::size); }
        }
        if (discarded.load()) {
            encoder.close(0);
            return;
        }
        // What it had already written plays, however it ended.
        if (!encoder.close(30000) && failure.isEmpty() && count < static_cast<juce::int64>(frameRate)) { failure = "FFmpeg couldn't finish the recording."; }
    }
    // Plain H.264 anything can read, small whatever the room looks like, with
    // a whole picture every second so jumping about in it is quick.
    juce::String command(double blank) const {
        juce::String line;
        line << ffmpeg.getFullPathName().quoted() << " -hide_banner -loglevel error -y -f rawvideo -pix_fmt rgba -s " << width.load() << "x" << height.load()
             << " -r " << juce::String(frameRate, 0) << " -i -";
        if (blank > 0) { line << " -vf tpad=start_duration=" << juce::String(blank, 4) << ":color=black"; }
        line << " -an -c:v libx264 -preset veryfast -crf 21 -maxrate 1000k -bufsize 2000k -g 30 -pix_fmt yuv420p " << written.getFullPathName().quoted();
        return line;
    }

    const juce::File ffmpeg;
    const Place place;
    const juce::File video {folder().getChildFile(juce::Uuid().toString() + ".mp4")};
    // As it's recorded: a kind of file that plays however suddenly it ends.
    const juce::File written {video.withFileExtension(".mkv")};
    const double began = now();
    std::atomic<int> width {0}, height {0};
    std::atomic<double> endedAt {-1};
    std::atomic<CaptureEnding> why {CaptureEnding::none};
    std::atomic<bool> discarded {false};
    mutable juce::SpinLock takeLock, newestLock;
    std::vector<std::uint8_t> scratch, newest;
    double firstAt = -1, arrivedAt = -1;
    // Set by the thread, read once it has ended.
    juce::String failure;
};
}
