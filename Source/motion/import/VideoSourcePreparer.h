#pragma once

#include "../model/Cancellation.h"
#include "RasterBeamBuilder.h"
#include "../model/RasterSettings.h"
#include <JuceHeader.h>
#include <thread>

namespace motion {
// Worker-only conversion. FFmpeg writes bounded temporary RGBA data; the worker
// never blocks reading a pipe, so cancellation can terminate a stalled decoder.
class VideoSourcePreparer {
public:
    // The FFmpeg a project is opened with, where nobody says otherwise: set
    // once, as the app starts.
    static juce::File& usualDecoder() {
        static juce::File file;
        return file;
    }
    struct Limits {
        std::uint64_t rawBytes = 2ULL * 1024 * 1024 * 1024;
        int decodeMilliseconds = 120000;
    };
    static PreparedPointFrames::Result prepare(const juce::MemoryBlock& data, const juce::File& executable, const RasterSettings& settings,
        const std::atomic<bool>* cancel = nullptr, std::atomic<double>* progress = nullptr) {
        return prepare(data, executable, settings, cancel, progress, Limits{});
    }
    static PreparedPointFrames::Result prepare(const juce::MemoryBlock& data, const juce::File& executable, const RasterSettings& settings,
        const std::atomic<bool>* cancel, std::atomic<double>* progress, Limits limits) {
        if (data.getSize() == 0 || data.getSize() > 64 * 1024 * 1024) { return {nullptr, "Video source must contain 1 byte to 64 MiB."}; }
        juce::TemporaryFile input(".mov");
        if (!input.getFile().replaceWithData(data.getData(), data.getSize())) { return {nullptr, "Couldn't create a temporary copy of the video."}; }
        return prepare(input.getFile(), executable, settings, cancel, progress, limits);
    }
    // A video read where it is on disk: one linked rather than held, however
    // large.
    static PreparedPointFrames::Result prepare(const juce::File& input, const juce::File& executable, const RasterSettings& settings,
        const std::atomic<bool>* cancel = nullptr, std::atomic<double>* progress = nullptr) {
        return prepare(input, executable, settings, cancel, progress, Limits{});
    }
    static PreparedPointFrames::Result prepare(const juce::File& input, const juce::File& executable, const RasterSettings& settings,
        const std::atomic<bool>* cancel, std::atomic<double>* progress, Limits limits) {
        const auto invalid = settings.validate();
        if (!invalid.empty()) { return {nullptr, invalid}; }
        if (cancelled(cancel)) { return {nullptr, "Video preparation cancelled."}; }
        if (!executable.existsAsFile()) { return {nullptr, "Video decoding requires FFmpeg. Install it and prepare the source again."}; }
        if (!input.existsAsFile() || input.getSize() == 0) { return {nullptr, "The video file is missing or empty."}; }
        const auto dimension = settings.resolution;
        const auto frameBytes = static_cast<std::uint64_t>(dimension) * dimension * 4;
        // As many frames as fit at the fewest points a long video is drawn
        // with (see fittedPoints).
        const auto fewest = std::min<std::size_t>(settings.pointsPerFrame, fewestPoints);
        const auto maximumFrames = std::min({PreparedPointFrames::maximumFrames,
            static_cast<std::uint64_t>(PreparedPointFrames::maximumBytes / sizeof(PointSample) / fewest), limits.rawBytes / frameBytes});
        if (maximumFrames == 0 || limits.decodeMilliseconds <= 0) { return {nullptr, "Video preparation limits are invalid."}; }
        juce::TemporaryFile output(".rgba");
        const auto filter = frameFilter(settings.videoFrameRate, dimension);
        juce::StringArray args {executable.getFullPathName(), "-nostdin", "-hide_banner", "-loglevel", "error", "-xerror", "-y",
            "-protocol_whitelist", "file,pipe", "-i", input.getFullPathName(), "-map", "0:v:0", "-an", "-sn", "-dn",
            "-vf", filter, "-frames:v", juce::String(static_cast<juce::int64>(maximumFrames + 1)), "-pix_fmt", "rgba", "-f", "rawvideo", output.getFile().getFullPathName()};
        osci::Subprocess decoder;
        if (!decoder.start(args, osci::Subprocess::Output::discard)) { return {nullptr, "Couldn't start the video decoder."}; }
        const auto started = juce::Time::getMillisecondCounterHiRes();
        while (!decoder.wait(30)) {
            if (cancelled(cancel)) { return {nullptr, "Video preparation cancelled."}; }
            if (juce::Time::getMillisecondCounterHiRes() - started > limits.decodeMilliseconds) { return {nullptr, "Video decoding timed out. Try a shorter or lower-resolution source."}; }
            if (output.getFile().getSize() > static_cast<juce::int64>((maximumFrames + 1) * frameBytes)) { return {nullptr, "Decoded video exceeds the temporary storage limit."}; }
        }
        if (cancelled(cancel)) { return {nullptr, "Video preparation cancelled."}; }
        if (!decoder.exitedCleanly()) { return {nullptr, "Couldn't decode this video. Check that it contains a supported, undamaged video stream."}; }
        const auto bytes = output.getFile().getSize();
        if (bytes <= 0 || static_cast<std::uint64_t>(bytes) % frameBytes != 0) { return {nullptr, "Video decoder returned no complete frames."}; }
        const auto frames = static_cast<std::uint64_t>(bytes) / frameBytes;
        if (frames > maximumFrames) { return {nullptr, "Video exceeds the preparation budget. Use lower detail or a shorter source."}; }
        // A video too long for its points per frame is drawn with fewer, so
        // all of it fits.
        auto fitted = settings;
        fitted.pointsPerFrame = fittedPoints(frames, settings.pointsPerFrame);
        const auto frameError = PreparedPointFrames::validate(fitted.videoFrameRate, frames, fitted.pointsPerFrame);
        if (!frameError.empty()) { return {nullptr, frameError}; }
        auto stream = output.getFile().createInputStream();
        if (!stream) { return {nullptr, "Couldn't read the decoded video frames."}; }
        const auto stride = fitted.pointsPerFrame;
        std::vector<PointSample> points(static_cast<std::size_t>(frames) * stride);
        // Frames are traced on every core, a batch read at a time.
        const auto workers = static_cast<std::size_t>(std::max(1u, std::thread::hardware_concurrency() > 1 ? std::thread::hardware_concurrency() - 1 : 1u));
        const auto batch = static_cast<std::uint64_t>(workers * 4);
        std::vector<std::uint8_t> rgba(static_cast<std::size_t>(batch * frameBytes));
        juce::SpinLock failureLock;
        std::string failure;
        for (std::uint64_t first = 0; first < frames; first += batch) {
            if (cancelled(cancel)) { return {nullptr, "Video preparation cancelled."}; }
            const auto count = std::min(batch, frames - first);
            const auto wanted = static_cast<int>(count * frameBytes);
            if (stream->read(rgba.data(), wanted) != wanted) { return {nullptr, "Decoded video frame is truncated."}; }
            std::atomic<std::uint64_t> next {0};
            const auto trace = [&] {
                for (auto index = next.fetch_add(1); index < count; index = next.fetch_add(1)) {
                    const auto* frame = rgba.data() + index * frameBytes;
                    auto beam = RasterBeamBuilder::build(frame, static_cast<std::size_t>(frameBytes), dimension, dimension, fitted, cancel);
                    if (!beam || beam.points.size() != stride) {
                        const juce::SpinLock::ScopedLockType lock(failureLock);
                        if (failure.empty()) { failure = "Video frame " + std::to_string(first + index + 1) + ": " + (beam ? std::string("traced to the wrong number of points.") : beam.error); }
                        continue;
                    }
                    std::copy(beam.points.begin(), beam.points.end(), points.begin() + static_cast<std::ptrdiff_t>((first + index) * stride));
                }
            };
            std::vector<std::thread> threads;
            const auto helpers = std::min<std::size_t>(workers, static_cast<std::size_t>(count)) - 1;
            threads.reserve(helpers);
            for (std::size_t helper = 0; helper < helpers; ++helper) { threads.emplace_back(trace); }
            trace();
            for (auto& thread : threads) { thread.join(); }
            if (cancelled(cancel)) { return {nullptr, "Video preparation cancelled."}; }
            if (!failure.empty()) { return {nullptr, failure}; }
            if (progress != nullptr) { progress->store(PreparedPointFrames::madeShare * (.2 + .8 * static_cast<double>(first + count) / static_cast<double>(frames))); }
        }
        return PreparedPointFrames::create(fitted.videoFrameRate, frames, stride, std::move(points));
    }

    // Frames at an even `rate` from the start of what is read, each fitted to
    // a square `dimension` across.
    static juce::String frameFilter(double rate, int dimension) {
        return "setpts=PTS-STARTPTS,fps=" + juce::String(rate, 8) + ":start_time=0," + fitFilter(dimension);
    }
    // How long a video says it is, in seconds, without decoding it; 0 when it
    // can't be told.
    static double duration(const juce::File& video, const juce::File& executable) {
        osci::Subprocess decoder;
        if (!executable.existsAsFile() || !decoder.start({executable.getFullPathName(), "-nostdin", "-hide_banner", "-protocol_whitelist", "file,pipe", "-i", video.getFullPathName()}, osci::Subprocess::Output::capture)) { return 0; }
        juce::MemoryBlock said;
        char buffer[4096];
        for (auto count = decoder.read(buffer, sizeof(buffer)); count > 0 && said.getSize() < 1 << 20; count = decoder.read(buffer, sizeof(buffer))) { said.append(buffer, static_cast<std::size_t>(count)); }
        decoder.wait(2000);
        const auto parts = juce::StringArray::fromTokens(said.toString().fromFirstOccurrenceOf("Duration: ", false, false).upToFirstOccurrenceOf(",", false, false), ":", "");
        return parts.size() == 3 ? parts[0].getDoubleValue() * 3600 + parts[1].getDoubleValue() * 60 + parts[2].getDoubleValue() : 0;
    }

    // The fewest points per frame a long video is drawn with.
    static constexpr std::size_t fewestPoints = 512;
    // The points per frame `frames` of video are drawn with: `wanted`, or
    // half as many again until they fit the payload limit (never under
    // fewestPoints, unless fewer were wanted).
    static std::size_t fittedPoints(std::uint64_t frames, std::size_t wanted) {
        auto points = wanted;
        const auto room = PreparedPointFrames::maximumBytes / sizeof(PointSample);
        while (points / 2 >= fewestPoints && frames * points > room) { points /= 2; }
        return points;
    }

    // The frame FFmpeg finds most typical of the video's opening seconds,
    // fitted as prepare() fits every frame: RGBA, `dimension` square. Empty
    // when it cannot be had.
    static std::vector<std::uint8_t> still(const juce::File& video, const juce::File& executable, int dimension, const std::atomic<bool>* cancel = nullptr) {
        if (!executable.existsAsFile() || !video.existsAsFile() || dimension <= 0) { return {}; }
        juce::TemporaryFile output(".rgba");
        juce::StringArray args {executable.getFullPathName(), "-nostdin", "-hide_banner", "-loglevel", "error", "-y",
            "-protocol_whitelist", "file,pipe", "-i", video.getFullPathName(), "-map", "0:v:0", "-an", "-sn", "-dn",
            "-vf", "thumbnail=60," + fitFilter(dimension), "-frames:v", "1", "-pix_fmt", "rgba", "-f", "rawvideo", output.getFile().getFullPathName()};
        osci::Subprocess decoder;
        if (!decoder.start(args, osci::Subprocess::Output::discard)) { return {}; }
        const auto started = juce::Time::getMillisecondCounterHiRes();
        while (!decoder.wait(30)) {
            if (cancelled(cancel) || juce::Time::getMillisecondCounterHiRes() - started > 20000) { return {}; }
        }
        const auto bytes = static_cast<std::size_t>(dimension) * static_cast<std::size_t>(dimension) * 4;
        juce::MemoryBlock data;
        if (!decoder.exitedCleanly() || !output.getFile().loadFileAsData(data) || data.getSize() != bytes) { return {}; }
        const auto* first = static_cast<const std::uint8_t*>(data.getData());
        return {first, first + bytes};
    }

private:
    // Display aspect ratio includes non-square source pixels. Autorotation is
    // handled by FFmpeg before filtering; pad with transparent black.
    static juce::String fitFilter(int dimension) {
        const auto size = juce::String(dimension);
        return "scale=w='if(gte(dar,1)," + size + ",max(1,trunc(" + size + "*dar)))':h='if(gte(dar,1),max(1,trunc(" + size + "/dar))," + size
            + ")':flags=area,setsar=1,format=rgba,pad=" + size + ":" + size + ":(ow-iw)/2:(oh-ih)/2:color=black@0";
    }
};
}
