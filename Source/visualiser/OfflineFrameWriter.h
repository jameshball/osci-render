#pragma once

#include <JuceHeader.h>
#include <osci_render_core/osci_render_core.h>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

// Hands an export's frames to FFmpeg on a thread of its own, in order, so the
// next is drawn while the last is taken. A few wait at most: when FFmpeg is
// the slower, drawing waits for it. Nothing else may use the process until
// finish() has returned.
class OfflineFrameWriter {
public:
    OfflineFrameWriter(osci::WriteProcess& process, int timeoutMs) : process(process), timeout(timeoutMs), thread([this] { run(); }) {}
    ~OfflineFrameWriter() { finish(false); }

    // Takes `frame`, leaving one that has been written in its place to draw
    // into; an empty one is the last given, again. False once a write has
    // failed.
    bool give(std::vector<unsigned char>& frame) {
        std::unique_lock lock(guard);
        changed.wait(lock, [this] { return waiting.size() < most || failed; });
        if (failed) { return false; }
        waiting.push_back(std::move(frame));
        frame.clear();
        if (!used.empty()) {
            frame = std::move(used.back());
            used.pop_back();
        }
        changed.notify_all();
        return true;
    }
    // Waits for what has been given to be written, or with `all` false only
    // for the one being written now. How many were, and whether none failed.
    std::pair<juce::int64, bool> finish(bool all) {
        {
            const std::lock_guard lock(guard);
            ended = true;
            if (!all) { waiting.clear(); }
        }
        changed.notify_all();
        if (thread.joinable()) { thread.join(); }
        return {written, !failed};
    }
    // How long FFmpeg took to take them.
    double milliseconds() const { return spent; }

private:
    void run() {
        for (;;) {
            std::vector<unsigned char> frame;
            {
                std::unique_lock lock(guard);
                changed.wait(lock, [this] { return !waiting.empty() || ended; });
                if (waiting.empty()) { return; }
                frame = std::move(waiting.front());
                waiting.pop_front();
            }
            const auto started = juce::Time::getMillisecondCounterHiRes();
            const auto again = frame.empty();
            const auto& bytes = again ? last : frame;
            const auto taken = !bytes.empty() && process.write(bytes.data(), bytes.size(), timeout) != 0;
            const std::lock_guard lock(guard);
            spent += juce::Time::getMillisecondCounterHiRes() - started;
            if (taken) {
                ++written;
                if (!again) {
                    std::swap(last, frame);
                    if (!frame.empty()) { used.push_back(std::move(frame)); }
                }
            } else {
                failed = true;
                waiting.clear();
            }
            changed.notify_all();
            if (failed) { return; }
        }
    }

    static constexpr std::size_t most = 3;
    osci::WriteProcess& process;
    const int timeout;
    std::mutex guard;
    std::condition_variable changed;
    std::deque<std::vector<unsigned char>> waiting;
    std::vector<std::vector<unsigned char>> used;
    // Only the thread's.
    std::vector<unsigned char> last;
    juce::int64 written = 0;
    double spent = 0;
    bool ended = false, failed = false;
    // Last, so all it uses is there before it starts.
    std::thread thread;
};
