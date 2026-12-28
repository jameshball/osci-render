#pragma once

#include "FrameTiming.h"
#include "PointFrameStream.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace motion {
struct PointSample {
    float x = 0, y = 0, z = 0, r = 0, g = 0, b = 0;
    bool hasFinitePosition() const { return std::isfinite(x) && std::isfinite(y) && std::isfinite(z); }
};
static_assert(sizeof(PointSample) == 6 * sizeof(float));

// Immutable, uniformly sampled frame geometry. Prepare and destroy off the
// realtime thread. Sampling does not allocate, lock, or reparameterize by length.
//
// A long video's frames are streamed instead: kept in a file, with only those
// about to be drawn in memory. The render thread copies the one it draws (see
// copyFrame) and samples its copy; everything else reads them as it asks.
class PreparedPointFrames {
    struct Wait {
        bool on = false;
        const std::atomic<bool>* cancel = nullptr;
    };
public:
    static constexpr std::size_t maximumBytes = 256 * 1024 * 1024;
    static constexpr std::uint64_t maximumFrames = 100000;
    static constexpr std::size_t minimumPointsPerFrame = 16, maximumPointsPerFrame = 16384;
    static constexpr double maximumFrameRate = 240;
    // Of the way to a source with these: making them, the rest compressing
    // them for the project.
    static constexpr double madeShare = .5;
    struct Result {
        std::shared_ptr<const PreparedPointFrames> source;
        std::string error;
        explicit operator bool() const { return source != nullptr; }
    };

    // Builders must call this BEFORE allocating frames*pointsPerFrame entries.
    // Success guarantees that multiplication fits size_t and the payload budget.
    static std::string validate(double frameRate, std::uint64_t frames, std::size_t pointsPerFrame) {
        if (!std::isfinite(frameRate) || frameRate <= 0 || frameRate > maximumFrameRate) {
            return "Point frame rate must be finite, positive and at most 240 FPS.";
        }
        if (frames == 0 || frames > maximumFrames) { return "Point sources require 1-100000 frames."; }
        if (pointsPerFrame < minimumPointsPerFrame || pointsPerFrame > maximumPointsPerFrame) {
            return "Each point frame must contain 16-16384 samples.";
        }
        if (frames > (maximumBytes / sizeof(PointSample)) / pointsPerFrame) {
            return "This has too many points to hold in memory, over 256 MB. Use fewer points per frame, or make it shorter.";
        }
        const auto seconds = static_cast<double>(frames) / frameRate;
        if (!std::isfinite(seconds) || seconds <= 0) { return "Point source duration must be finite and positive."; }
        return {};
    }

    // Takes ownership only on success. Invalid metadata/content never exposes
    // a partial source. Excess reserved capacity also counts toward the budget.
    static Result create(double frameRate, std::uint64_t frames, std::size_t pointsPerFrame, std::vector<PointSample>&& points) {
        const auto error = validate(frameRate, frames, pointsPerFrame);
        if (!error.empty()) { return { nullptr, error }; }
        if (points.size() != static_cast<std::size_t>(frames) * pointsPerFrame) {
            return { nullptr, "Point sample count must exactly match frames times samples per frame." };
        }
        if (points.capacity() > maximumBytes / sizeof(PointSample)) {
            return { nullptr, "Reserved point storage exceeds the 256 MiB payload limit." };
        }
        bool explicitColour = false, anyDark = false;
        for (const auto& point : points) {
            if (!point.hasFinitePosition() || !validColour(point)) { return { nullptr, "Point samples require finite XYZ and RGB in [0,1], or RGB all -1." }; }
            explicitColour = explicitColour || point.r != -1;
            anyDark = anyDark || dark(point);
        }
        try {
            // Allocate shared ownership before moving the caller's vector so an
            // allocation failure leaves that vector intact.
            auto result = std::shared_ptr<PreparedPointFrames>(new PreparedPointFrames(frameRate, static_cast<std::size_t>(frames), pointsPerFrame, explicitColour));
            // One global prefix count permits independent per-frame range
            // queries without per-frame allocations. Only needed for blanking
            // guards: at most 42.67 MiB + 4 bytes beyond the 256 MiB raw payload.
            // Build before moving input so allocation failure retains ownership.
            if (anyDark) {
                result->darkPrefix.resize(points.size() + 1);
                for (std::size_t i = 0; i < points.size(); ++i) {
                    result->darkPrefix[i + 1] = result->darkPrefix[i] + (dark(points[i]) ? 1u : 0u);
                }
            }
            result->points = std::move(points);
            return { std::move(result), {} };
        } catch (const std::bad_alloc&) {
            return { nullptr, "Not enough memory to retain prepared point frames." };
        }
    }

    // Frames read from `origin`, all coloured. As many as there is disk for.
    static Result stream(double frameRate, std::uint64_t frames, std::size_t pointsPerFrame, std::shared_ptr<PointFrameOrigin> origin) {
        if (origin == nullptr || !std::isfinite(frameRate) || frameRate <= 0 || frameRate > maximumFrameRate || frames == 0 || frames > mostStreamed
            || pointsPerFrame < minimumPointsPerFrame || pointsPerFrame > maximumPointsPerFrame) {
            return { nullptr, "These frames can't be played from disk." };
        }
        auto result = std::shared_ptr<PreparedPointFrames>(new PreparedPointFrames(frameRate, static_cast<std::size_t>(frames), pointsPerFrame, true));
        result->origin = std::move(origin);
        result->window = std::make_unique<PointFrameWindow<PointSample>>(*result->origin, result->frames, pointsPerFrame);
        PointFrameFiller::instance().add(result.get(), [window = result->window.get()] { return window->fill(); });
        return { std::move(result), {} };
    }
    ~PreparedPointFrames() {
        if (window != nullptr) { PointFrameFiller::instance().remove(this); }
    }
    // Twelve hours at 60 frames a second.
    static constexpr std::uint64_t mostStreamed = 12ull * 3600 * 60;
    bool isStreamed() const { return window != nullptr; }
    // Why its frames can't be had, if they can't.
    std::string failure() const { return origin != nullptr && origin->failed() ? origin->whyFailed() : std::string(); }
    // How many a thread that waits for them (see Waiting) has gone without.
    std::uint32_t refused() const { return refusals.load(std::memory_order_relaxed); }

    // A frame of its own for the render thread, with how many of its points
    // are dark before each one.
    struct Copy {
        std::vector<PointSample> points;
        std::vector<std::uint32_t> darkBefore;
        // What it holds.
        std::uint64_t source = 0;
        std::size_t frame = 0;
        void reserve() {
            points.resize(maximumPointsPerFrame);
            darkBefore.resize(maximumPointsPerFrame + 1);
        }
    };
    // Render thread, streamed frames only: `frame` into `copy`, which was
    // reserved, for the clip that `player` stands for. When it isn't in memory
    // yet the last frame copied is left as it is; false if there is nothing
    // to draw at all.
    bool copyFrame(std::size_t frame, std::size_t player, Copy& copy) const {
        const auto had = copy.source == identity;
        if (had && copy.frame == frame) {
            // Still said, so what comes next is read.
            window->ask(frame, player);
            return true;
        }
        if (!window->copy(frame, player, copy.points.data())) { return had; }
        finish(copy, frame);
        return true;
    }
    // As copyFrame, for any other thread: reads it, waiting if it may.
    bool fetchFrame(std::size_t frame, Copy& copy) const {
        if (copy.source == identity && copy.frame == frame) { return true; }
        copy.source = 0;
        if (!read(frame, copy.points.data())) { return false; }
        finish(copy, frame);
        return true;
    }
    // While one of these is in scope, its thread waits for streamed frames
    // still being made, until `cancel`. Others are given the last one they
    // had, if any, and ask again (see late).
    class Waiting {
    public:
        explicit Waiting(const std::atomic<bool>* cancel = nullptr) : before(std::exchange(waits(), {true, cancel})) {}
        ~Waiting() { waits() = before; }
        Waiting(const Waiting&) = delete;
        Waiting& operator=(const Waiting&) = delete;
    private:
        const Wait before;
    };
    // Goes up each time this thread is told a frame isn't made yet: what it
    // drew meanwhile wants drawing again in a moment.
    static std::uint64_t& late() {
        thread_local std::uint64_t count = 0;
        return count;
    }
    PointSample sampleCopy(const Copy& copy, double phase, double phaseSpan) const {
        return std::isfinite(phase) ? sampleIn(copy.points.data(), copy.darkBefore.data(), phase, phaseSpan) : PointSample {};
    }

    // A frame's points, for any thread but the render thread: streamed ones
    // are read (see Waiting), and good until this thread asks for another.
    // Null when they can't be had.
    const PointSample* frame(std::size_t index) const {
        if (index >= frames) { return nullptr; }
        if (window == nullptr) { return points.data() + index * stride; }
        const auto* read = readFrame(index);
        return read != nullptr ? read->points.data() : nullptr;
    }

    bool hasExplicitColour() const { return explicitColour; }
    std::size_t frameCount() const { return frames; }
    double frameRate() const { return rate; }
    double duration() const { return static_cast<double>(frames) / rate; }
    std::size_t pointsPerFrame() const { return stride; }
    const std::vector<PointSample>& data() const { return points; }
    // These frames and no others, for as long as the program runs: what a
    // bake's fingerprints know them by, as PreparedDrawing::serial().
    std::uint64_t serial() const { return identity; }

    // Negative local times wrap into the final source frame, matching PreparedSource.
    std::size_t frameIndex(double seconds) const {
        if (frames == 1 || !std::isfinite(seconds)) { return 0; }
        const auto index = frameNumber(seconds, duration(), rate);
        return index >= static_cast<double>(frames) ? frames - 1 : static_cast<std::size_t>(index);
    }

    // Phase clamps to [0,nextafter(1,0)] rather than wrapping. Interpolate the
    // final sample toward sample zero within this frame, never into another frame.
    // Sentinel colour remains sentinel across a mixed sentinel/explicit segment;
    // exact point samples retain their own colour. Invalid runtime inputs are dark.
    // phaseSpan is the caller's phase travel per output sample. Expanding dark
    // guards in both directions prevents decimation from skipping travel blanks.
    // Zero retains legacy interpolation; no temporal sampling state is stored.
    PointSample sample(double seconds, double phase, double phaseSpan = 0) const {
        if (!std::isfinite(seconds) || !std::isfinite(phase)) { return {}; }
        return sampleFrame(frameIndex(seconds), phase, phaseSpan);
    }

    PointSample sampleFrame(std::size_t frame, double phase, double phaseSpan = 0) const {
        if (frame >= frames || !std::isfinite(phase)) { return {}; }
        if (window != nullptr) {
            const auto* read = readFrame(frame);
            return read != nullptr ? sampleIn(read->points.data(), read->darkBefore.data(), phase, phaseSpan) : PointSample {};
        }
        return sampleIn(points.data() + frame * stride, darkPrefix.empty() ? nullptr : darkPrefix.data() + frame * stride, phase, phaseSpan);
    }

    // RGB in [0,1], or all -1 to inherit the line colour.
    static bool validColour(const PointSample& point) {
        if (point.r == -1 && point.g == -1 && point.b == -1) { return true; }
        const auto valid = [](float value) { return std::isfinite(value) && value >= 0 && value <= 1; };
        return valid(point.r) && valid(point.g) && valid(point.b);
    }
private:
    PreparedPointFrames(double rate, std::size_t frames, std::size_t stride, bool explicitColour) : rate(rate), frames(frames), stride(stride), explicitColour(explicitColour) {}
    static bool dark(const PointSample& point) { return point.r == 0 && point.g == 0 && point.b == 0; }
    // The last streamed frame this thread read, of any source.
    const Copy* readFrame(std::size_t index) const {
        thread_local Copy last;
        if (last.points.size() < stride) {
            last.points.resize(stride);
            last.darkBefore.resize(stride + 1);
        }
        if (last.source != identity || last.frame != index) {
            if (read(index, last.points.data())) {
                finish(last, index);
            } else if (last.source != identity) {
                last.source = 0;
                return nullptr;
            }
        }
        return &last;
    }
    static Wait& waits() {
        thread_local Wait wait;
        return wait;
    }
    bool read(std::size_t index, PointSample* destination) const {
        // Made in a moment, from where it is asked for.
        for (int waited = 0; !origin->read(index, destination); ++waited) {
            const auto& wait = waits();
            if (origin->failed()) {
                if (wait.on) { refusals.fetch_add(1, std::memory_order_relaxed); }
                return false;
            }
            origin->want(index);
            if (!wait.on) { ++late(); }
            if (!wait.on || waited > 10000 || (wait.cancel != nullptr && wait.cancel->load())) { return false; }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return true;
    }
    void finish(Copy& copy, std::size_t frame) const {
        std::uint32_t count = 0;
        for (std::size_t point = 0; point < stride; ++point) {
            copy.darkBefore[point] = count;
            count += dark(copy.points[point]) ? 1u : 0u;
        }
        copy.darkBefore[stride] = count;
        copy.source = identity;
        copy.frame = frame;
    }
    // One frame's points, and how many dark ones come before each (null when
    // none are).
    PointSample sampleIn(const PointSample* points, const std::uint32_t* darkBefore, double phase, double phaseSpan) const {
        const auto position = std::clamp(phase, 0.0, std::nextafter(1.0, 0.0)) * static_cast<double>(stride);
        const auto first = std::min(stride - 1, static_cast<std::size_t>(position));
        const auto next = (first + 1) % stride;
        const auto fraction = std::clamp(position - static_cast<double>(first), 0.0, 1.0);
        const auto& a = points[first];
        const auto& b = points[next];

        const auto interpolate = [fraction](float a, float b) {
            return static_cast<float>(static_cast<double>(a) * (1 - fraction) + static_cast<double>(b) * fraction);
        };
        const bool sentinel = a.r == -1 || b.r == -1;
        auto result = fraction == 0 ? a : PointSample { interpolate(a.x, b.x), interpolate(a.y, b.y), interpolate(a.z, b.z),
            sentinel ? -1 : interpolate(a.r, b.r), sentinel ? -1 : interpolate(a.g, b.g), sentinel ? -1 : interpolate(a.b, b.b) };
        if (!std::isfinite(phaseSpan) || phaseSpan < 0
            || (phaseSpan > 0 && hasDarkInSpan(darkBefore, position, phaseSpan))) {
            result.r = result.g = result.b = 0;
        }
        return result;
    }
    bool hasDarkInSpan(const std::uint32_t* darkBefore, double position, double phaseSpan) const {
        if (darkBefore == nullptr || darkBefore[stride] == darkBefore[0]) { return false; }
        if (phaseSpan >= 0.5) { return true; }
        // Values are bounded by [-stride/2, 1.5*stride] before conversion.
        // Floor/ceil conservatively include both interpolation support points.
        const auto radius = phaseSpan * static_cast<double>(stride);
        const auto low = static_cast<std::ptrdiff_t>(std::floor(position - radius));
        const auto high = static_cast<std::ptrdiff_t>(std::ceil(position + radius));
        const auto count = static_cast<std::size_t>(high - low + 1);
        if (count >= stride) { return true; }
        const auto start = static_cast<std::size_t>((low + static_cast<std::ptrdiff_t>(stride)) % static_cast<std::ptrdiff_t>(stride));
        const auto end = start + count;
        if (end <= stride) { return darkBefore[end] != darkBefore[start]; }
        return darkBefore[stride] != darkBefore[start] || darkBefore[end - stride] != darkBefore[0];
    }
    const std::uint64_t identity = nextSerial();
    mutable std::atomic<std::uint32_t> refusals {0};
    const double rate;
    const std::size_t frames, stride;
    const bool explicitColour;
    std::vector<PointSample> points;
    std::vector<std::uint32_t> darkPrefix;
    // Streamed frames: where they are kept, and those in memory.
    std::shared_ptr<PointFrameOrigin> origin;
    std::unique_ptr<PointFrameWindow<PointSample>> window;
};
}
