#pragma once

#include "../model/PreparedPointFrames.h"
#include "../model/RasterSettings.h"
#include "RasterBeamBuilder.h"
#include "VideoSourcePreparer.h"
#include "../../../modules/osci_file_import/third_party/chinese_postman/ParallelWork.h"
#include <JuceHeader.h>
#include <juce_core/zip/juce_zlib.h>
#include <map>
#include <mutex>
#include <set>
#include <thread>

namespace motion {
// A long video's traced frames, in a file in this computer's cache folder,
// made from the video as they are wanted: from where it is being played on,
// then what came before. The file can go at any time; it is made again. One
// program writes to it at a time: another that wants to has a copy of its own
// for as long as it runs. A frame that can't be read back is made again.
//
// The file: a header, a table of where each frame is and how long, then the
// frames, compressed, in the order they were made.
class VideoLines final : public PointFrameOrigin {
public:
    struct Request {
        // Which frames these are: the video and its trace settings, hashed.
        juce::String key;
        // The video on disk, or its bytes.
        juce::File file;
        std::shared_ptr<const juce::MemoryBlock> data;
        juce::File decoder;
        RasterSettings settings;
        std::uint64_t frames = 0;
    };
    struct Result {
        std::shared_ptr<VideoLines> lines;
        juce::String error;
    };

    // The lines for a request, shared by every source that asks for the same.
    static Result open(Request request) {
        const std::lock_guard lock(registry().mutex);
        auto& known = registry().open;
        std::erase_if(known, [](const auto& entry) { return entry.second.expired(); });
        const auto found = known.find(request.key);
        if (found != known.end()) {
            auto lines = found->second.lock();
            if (lines != nullptr) { return {std::move(lines), {}}; }
        }
        makeRoom(known);
        auto lines = std::shared_ptr<VideoLines>(new VideoLines(std::move(request)));
        const auto error = lines->begin();
        if (error.isNotEmpty()) { return {nullptr, error}; }
        known[lines->request.key] = lines;
        return {std::move(lines), {}};
    }
    // How many frames a finished or started file holds for a key, 0 for none:
    // enough to open it without FFmpeg.
    static std::uint64_t framesKept(const juce::String& key) {
        juce::FileInputStream stream(fileFor(key));
        Header header;
        return stream.openedOk() && header.read(stream) ? header.frames : 0;
    }

    ~VideoLines() override {
        stopping.store(true);
        {
            const std::lock_guard lock(decoderMutex);
            if (decoding != nullptr) { decoding->kill(); }
        }
        if (tracer.joinable()) { tracer.join(); }
        reader.reset();
        writer.reset();
        if (ownCopy) { path.deleteFile(); }
        if (!holding) { return; }
        writing.exit();
        const std::lock_guard lock(registry().mutex);
        registry().written.erase(request.key);
    }

    std::uint64_t frameCount() const { return request.frames; }
    // How much of it is made, 0 to 1.
    double made() const { return static_cast<double>(madeCount.load(std::memory_order_relaxed)) / static_cast<double>(request.frames); }
    std::string whyFailed() const override {
        const std::lock_guard lock(decoderMutex);
        return failure.isNotEmpty() ? failure.toStdString() : "Couldn't decode this video. Check that it contains a supported, undamaged video stream.";
    }

    bool read(std::size_t frame, PointSample* destination) override {
        // A video that ended sooner than it said holds its last frame.
        const auto index = std::min<std::uint64_t>(frame, last.load(std::memory_order_acquire));
        const auto offset = offsets[index].load(std::memory_order_acquire);
        if (offset == 0) { return false; }
        const auto stride = request.settings.pointsPerFrame;
        thread_local std::vector<std::uint8_t> packed, planes;
        packed.resize(sizes[index]);
        {
            const std::lock_guard lock(readMutex);
            if (reader == nullptr || !reader->setPosition(static_cast<juce::int64>(offset)) || reader->read(packed.data(), static_cast<int>(packed.size())) != static_cast<int>(packed.size())) { packed.clear(); }
        }
        if (!packed.empty() && unpack(packed, stride, planes, destination)) { return true; }
        lost(index, offset);
        return false;
    }
    void want(std::size_t frame) override {
        wanted.store(frame, std::memory_order_relaxed);
        wantedAt.store(juce::Time::getMillisecondCounter(), std::memory_order_release);
    }
    bool failed() const override { return gaveUp.load(std::memory_order_acquire); }

    // One frame's points in a few bytes each: positions as steps of a 65,000th
    // from the point before, colours of 255, each kind together, compressed.
    static std::vector<std::uint8_t> pack(const std::vector<PointSample>& points) {
        const auto count = points.size();
        std::vector<std::uint8_t> planes(count * planesPerPoint), packed(planes.size() + planes.size() / 100 + 64);
        int x = 0, y = 0;
        for (std::size_t index = 0; index < count; ++index) {
            const auto& point = points[index];
            const auto nextX = juce::roundToInt(std::clamp(point.x, -1.0f, 1.0f) * steps), nextY = juce::roundToInt(std::clamp(point.y, -1.0f, 1.0f) * steps);
            const auto dx = static_cast<std::uint16_t>(nextX - x), dy = static_cast<std::uint16_t>(nextY - y);
            x = nextX;
            y = nextY;
            const std::array<int, planesPerPoint> bytes {dx & 255, dx >> 8, dy & 255, dy >> 8, juce::roundToInt(std::clamp(point.r, 0.0f, 1.0f) * 255), juce::roundToInt(std::clamp(point.g, 0.0f, 1.0f) * 255), juce::roundToInt(std::clamp(point.b, 0.0f, 1.0f) * 255)};
            for (std::size_t plane = 0; plane < planesPerPoint; ++plane) { planes[plane * count + index] = static_cast<std::uint8_t>(bytes[plane]); }
        }
        z_stream stream {};
        if (deflateInit(&stream, 3) != Z_OK) { return {}; }
        stream.next_in = planes.data();
        stream.avail_in = static_cast<uInt>(planes.size());
        stream.next_out = packed.data();
        stream.avail_out = static_cast<uInt>(packed.size());
        const auto status = deflate(&stream, Z_FINISH);
        packed.resize(status == Z_STREAM_END ? static_cast<std::size_t>(stream.total_out) : 0);
        deflateEnd(&stream);
        return packed;
    }
    static bool unpack(std::vector<std::uint8_t>& packed, std::size_t count, std::vector<std::uint8_t>& planes, PointSample* destination) {
        planes.resize(count * planesPerPoint);
        z_stream stream {};
        if (inflateInit(&stream) != Z_OK) { return false; }
        stream.next_in = packed.data();
        stream.avail_in = static_cast<uInt>(packed.size());
        stream.next_out = planes.data();
        stream.avail_out = static_cast<uInt>(planes.size());
        const auto whole = inflate(&stream, Z_FINISH) == Z_STREAM_END && stream.avail_out == 0;
        inflateEnd(&stream);
        if (!whole) { return false; }
        std::int16_t x = 0, y = 0;
        const auto word = [&](std::size_t plane, std::size_t index) { return static_cast<std::uint16_t>(planes[plane * count + index] | planes[(plane + 1) * count + index] << 8); };
        for (std::size_t index = 0; index < count; ++index) {
            x = static_cast<std::int16_t>(x + word(0, index));
            y = static_cast<std::int16_t>(y + word(2, index));
            destination[index] = {x / steps, y / steps, 0, planes[4 * count + index] / 255.0f, planes[5 * count + index] / 255.0f, planes[6 * count + index] / 255.0f};
        }
        return true;
    }

    static juce::File folder() {
#if JUCE_MAC
        const auto caches = juce::File::getSpecialLocation(juce::File::userHomeDirectory).getChildFile("Library/Caches");
#elif JUCE_WINDOWS
        const auto caches = juce::File::getSpecialLocation(juce::File::windowsLocalAppData);
#else
        const auto caches = juce::File::getSpecialLocation(juce::File::userHomeDirectory).getChildFile(".cache");
#endif
        return caches.getChildFile("osci-motion").getChildFile("Video lines");
    }
    // As much disk as they may take together; the longest unused go first.
    static constexpr juce::int64 mostBytes = 5ll * 1024 * 1024 * 1024;

private:
    static constexpr float steps = 32767.0f;
    static constexpr std::size_t planesPerPoint = 7;
    static constexpr std::size_t entryBytes = 12;

    struct Header {
        std::uint64_t frames = 0;
        std::uint32_t stride = 0;
        double rate = 0;
        static constexpr int bytes = 36;
        static constexpr int magic = 0x4c56534f, version = 1;
        bool read(juce::InputStream& stream) {
            if (stream.readInt() != magic || stream.readInt() != version) { return false; }
            frames = static_cast<std::uint64_t>(stream.readInt64());
            stride = static_cast<std::uint32_t>(stream.readInt());
            rate = stream.readDouble();
            stream.readInt64();
            return frames > 0 && frames <= PreparedPointFrames::mostStreamed && !stream.isExhausted();
        }
        void write(juce::OutputStream& stream) const {
            stream.writeInt(magic);
            stream.writeInt(version);
            stream.writeInt64(static_cast<juce::int64>(frames));
            stream.writeInt(static_cast<int>(stride));
            stream.writeDouble(rate);
            stream.writeInt64(0);
        }
    };

    explicit VideoLines(Request wantedRequest) : request(std::move(wantedRequest)), offsets(request.frames), timesLost(request.frames), sizes(request.frames, 0), last(request.frames - 1), writing("osci-motion lines " + request.key) {}

    // A frame that didn't come back as it was written: it is made again, unless
    // that goes on happening.
    void lost(std::uint64_t index, std::uint64_t offset) {
        auto was = offset;
        if (!offsets[index].compare_exchange_strong(was, 0)) { return; }
        madeCount.fetch_sub(1, std::memory_order_relaxed);
        if (tracing && timesLost[index].fetch_add(1) < mostLost) { return; }
        giveUp(tracing ? "This computer's disk keeps losing the video's lines."
            : holding || ownCopy ? "Some of the video's lines are damaged, and making them again needs FFmpeg." : "Some of the video's lines are damaged. Close any other osci-motion and open the project again.");
    }
    void giveUp(const juce::String& why) {
        const std::lock_guard lock(decoderMutex);
        failure = why;
        gaveUp.store(true, std::memory_order_release);
    }

    static juce::File fileFor(const juce::String& key) { return folder().getChildFile(key + ".lines"); }

    // Takes up the file left from before, or starts one.
    juce::String begin() {
        const auto shared = fileFor(request.key);
        path = shared;
        if (!folder().createDirectory().wasOk()) { return "Couldn't make a folder for the video's lines."; }
        // The last of these to write to it may still be closing it.
        holding = !registry().written.contains(request.key) && writing.enter(0);
        if (holding) {
            registry().written.insert(request.key);
        } else {
            // Another osci-motion has it. Finished, it is only read; otherwise
            // this one goes on from a copy.
            if (resume(shared) && madeCount.load() == request.frames) { return openReader(); }
            forget();
            ownCopy = true;
            path = shared.getSiblingFile(request.key + "-" + juce::Uuid().toString() + ".lines");
            shared.copyFileTo(path);
        }
        const auto& file = path;
        if (!resume(file)) {
            forget();
            file.deleteFile();
            juce::FileOutputStream fresh(file);
            if (!fresh.openedOk()) { return "Couldn't make a file for the video's lines. Check that this computer's disk has room."; }
            Header {request.frames, static_cast<std::uint32_t>(request.settings.pointsPerFrame), request.settings.videoFrameRate}.write(fresh);
            const juce::HeapBlock<char> blank(1 << 16, true);
            for (auto left = request.frames * entryBytes; left > 0;) {
                const auto size = std::min<std::uint64_t>(left, 1 << 16);
                if (!fresh.write(blank, static_cast<std::size_t>(size))) { return "This computer's disk is full, so the video can't be prepared."; }
                left -= size;
            }
        }
        file.setLastModificationTime(juce::Time::getCurrentTime());
        writer = std::make_unique<juce::FileOutputStream>(file, 1 << 16);
        if (!writer->openedOk()) { return "Couldn't open the video's lines."; }
        // Frames go on from here: the file may be deleted while it is open, so
        // where it ends isn't asked of its path again.
        end = file.getSize();
        const auto opened = openReader();
        if (opened.isNotEmpty()) { return opened; }
        const auto decodes = request.decoder.existsAsFile();
        if (madeCount.load() < request.frames && !decodes) { return "Video decoding requires FFmpeg. Install it and prepare the source again."; }
        if (decodes) {
            tracing = true;
            tracer = std::thread([this] { trace(); });
        }
        return {};
    }
    juce::String openReader() {
        reader = std::make_unique<juce::FileInputStream>(path);
        return reader->openedOk() ? juce::String() : juce::String("Couldn't open the video's lines.");
    }
    void forget() {
        for (auto& offset : offsets) { offset.store(0, std::memory_order_relaxed); }
        madeCount.store(0);
    }
    bool resume(const juce::File& file) {
        juce::FileInputStream stream(file);
        Header header;
        if (!stream.openedOk() || !header.read(stream) || header.frames != request.frames || header.stride != request.settings.pointsPerFrame || header.rate != request.settings.videoFrameRate) { return false; }
        const auto length = stream.getTotalLength();
        std::uint64_t count = 0;
        for (std::uint64_t index = 0; index < request.frames; ++index) {
            const auto offset = static_cast<std::uint64_t>(stream.readInt64());
            const auto size = static_cast<std::uint32_t>(stream.readInt());
            if (offset == 0) { continue; }
            // Written after its frame, so one that reaches past the end was
            // cut off with it.
            if (static_cast<juce::int64>(offset + size) > length) { continue; }
            sizes[index] = size;
            offsets[index].store(offset, std::memory_order_relaxed);
            ++count;
        }
        madeCount.store(count);
        return true;
    }

    bool asked() const { return juce::Time::getMillisecondCounter() - wantedAt.load(std::memory_order_acquire) < 4000; }
    bool have(std::uint64_t frame) const { return offsets[frame].load(std::memory_order_relaxed) != 0; }
    // The next frame to make from: where it is wanted, on to the end, then
    // from the start. The number of frames when all are made.
    std::uint64_t nextToMake() const {
        const auto end = last.load() + 1;
        const auto from = std::min<std::uint64_t>(wanted.load(std::memory_order_relaxed), end - 1);
        for (auto frame = from; frame < end; ++frame) { if (!have(frame)) { return frame; } }
        for (std::uint64_t frame = 0; frame < from; ++frame) { if (!have(frame)) { return frame; } }
        return end;
    }

    void trace() {
        try {
            traceWanted();
        } catch (const std::exception&) {
            giveUp("There isn't enough memory to prepare the video.");
        }
    }
    void traceWanted() {
        std::unique_ptr<juce::TemporaryFile> input;
        int failures = 0;
        while (!stopping.load() && failures < 3) {
            // Only while something is drawing it.
            if (!asked()) {
                juce::Thread::sleep(20);
                continue;
            }
            const auto from = nextToMake();
            // All made: here still in case one is lost.
            if (from > last.load()) {
                juce::Thread::sleep(100);
                continue;
            }
            if (input == nullptr) { input = videoFile(); }
            failures = traceFrom(input->getFile().exists() ? input->getFile() : request.file, from) ? 0 : failures + 1;
        }
        if (failures < 3) { return; }
        if (request.data == nullptr && !request.file.existsAsFile()) {
            giveUp(request.file.getFileName() + " isn't where it was, and some of its frames haven't been made on this computer yet.");
        } else {
            gaveUp.store(true, std::memory_order_release);
        }
    }
    // The video's bytes as a file for FFmpeg, for as long as it is read.
    std::unique_ptr<juce::TemporaryFile> videoFile() const {
        auto copy = std::make_unique<juce::TemporaryFile>(".mov");
        if (request.data != nullptr) { copy->getFile().replaceWithData(request.data->getData(), request.data->getSize()); }
        return copy;
    }

    // Traces frames from `from` on until one is made already, the end, or
    // others are wanted sooner. False if nothing came of it.
    bool traceFrom(const juce::File& video, std::uint64_t from) {
        const auto& settings = request.settings;
        const auto dimension = settings.resolution;
        const auto frameBytes = static_cast<std::size_t>(dimension) * static_cast<std::size_t>(dimension) * 4;
        juce::StringArray args {request.decoder.getFullPathName(), "-nostdin", "-hide_banner", "-loglevel", "quiet"};
        if (from > 0) { args.addArray({"-ss", juce::String(static_cast<double>(from) / settings.videoFrameRate, 6)}); }
        args.addArray({"-protocol_whitelist", "file,pipe", "-i", video.getFullPathName(), "-map", "0:v:0", "-an", "-sn", "-dn",
            "-vf", VideoSourcePreparer::frameFilter(settings.videoFrameRate, dimension), "-pix_fmt", "rgba", "-f", "rawvideo", "-"});
        osci::Subprocess decoder;
        {
            const std::lock_guard lock(decoderMutex);
            if (stopping.load() || !decoder.start(args, osci::Subprocess::Output::capture)) { return false; }
            decoding = &decoder;
        }
        const juce::ScopeGuard done {[&] {
            const std::lock_guard lock(decoderMutex);
            decoding = nullptr;
            decoder.kill();
        }};
        const auto cores = std::max(2u, std::thread::hardware_concurrency());
        const auto workers = static_cast<std::size_t>(cores - 1);
        std::vector<std::uint8_t> rgba(workers * 2 * frameBytes);
        auto frame = from;
        bool any = false;
        while (!stopping.load()) {
            std::size_t bytes = 0;
            while (bytes < rgba.size()) {
                const auto count = decoder.read(rgba.data() + bytes, static_cast<int>(std::min<std::size_t>(rgba.size() - bytes, 1 << 20)));
                if (count <= 0) { break; }
                bytes += static_cast<std::size_t>(count);
            }
            const auto count = std::min<std::uint64_t>(bytes / frameBytes, last.load() + 1 - frame);
            if (!keep(rgba.data(), frameBytes, frame, static_cast<std::size_t>(count), workers)) { return any; }
            any = any || count > 0;
            frame += count;
            if (bytes < rgba.size()) {
                // The end, sooner than the video said if anything is left.
                if (frame <= last.load() && decoder.wait(2000) && decoder.exitedCleanly() && frame > 0) { last.store(frame - 1, std::memory_order_release); }
                return any || frame > last.load();
            }
            if (frame > last.load() || have(frame) || !asked()) { return true; }
            const auto next = wanted.load(std::memory_order_relaxed);
            const auto soon = next >= frame && next < frame + workers * 8;
            if (next <= last.load() && !have(next) && !soon) { return true; }
        }
        return any;
    }
    // Traces `count` frames on every core and writes them down.
    bool keep(const std::uint8_t* rgba, std::size_t frameBytes, std::uint64_t first, std::size_t count, std::size_t workers) {
        std::vector<std::vector<std::uint8_t>> packed(count);
        ParallelWork(static_cast<int>(workers)).forEach(count, [&](std::size_t index) {
            if (stopping.load() || have(first + index)) { return; }
            const auto beam = RasterBeamBuilder::build(rgba + index * frameBytes, frameBytes, request.settings.resolution, request.settings.resolution, request.settings);
            if (beam && beam.points.size() == request.settings.pointsPerFrame) { packed[index] = pack(beam.points); }
        });
        for (std::size_t index = 0; index < count && !stopping.load(); ++index) {
            if (packed[index].empty()) { continue; }
            const auto offset = static_cast<std::uint64_t>(end);
            if (!writer->setPosition(end) || !writer->write(packed[index].data(), packed[index].size())) { return full(); }
            end += static_cast<juce::int64>(packed[index].size());
            writer->flush();
            if (writer->getStatus().failed()) { return full(); }
            writer->setPosition(static_cast<juce::int64>(Header::bytes + (first + index) * entryBytes));
            if (!writer->writeInt64(static_cast<juce::int64>(offset)) || !writer->writeInt(static_cast<int>(packed[index].size()))) { return full(); }
            writer->flush();
            if (writer->getStatus().failed()) { return full(); }
            sizes[first + index] = static_cast<std::uint32_t>(packed[index].size());
            offsets[first + index].store(offset, std::memory_order_release);
            madeCount.fetch_add(1, std::memory_order_relaxed);
        }
        return true;
    }
    bool full() {
        giveUp("This computer's disk is full, so the rest of the video can't be prepared.");
        stopping.store(true);
        return false;
    }

    struct Registry {
        // One that couldn't be begun is closed while others wait to open.
        std::recursive_mutex mutex;
        std::map<juce::String, std::weak_ptr<VideoLines>> open;
        // Those whose shared file this program is writing to.
        std::set<juce::String> written;
    };
    static Registry& registry() {
        static Registry shared;
        return shared;
    }
    // Deletes the longest unused files until the rest are within the limit.
    static void makeRoom(const std::map<juce::String, std::weak_ptr<VideoLines>>& open) {
        auto files = folder().findChildFiles(juce::File::findFiles, false, "*.lines");
        std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.getLastModificationTime() > b.getLastModificationTime(); });
        juce::int64 total = 0;
        const auto yesterday = juce::Time::getCurrentTime() - juce::RelativeTime::days(1);
        for (const auto& file : files) {
            // A copy of its own that a program didn't live to take away.
            if (file.getFileNameWithoutExtension().containsChar('-') && file.getLastModificationTime() < yesterday) {
                file.deleteFile();
                continue;
            }
            total += file.getSize();
            if (total > mostBytes && open.find(file.getFileNameWithoutExtension()) == open.end()) { file.deleteFile(); }
        }
    }

    const Request request;
    // Where each frame is in the file, 0 until it is made; sizes are set first.
    std::vector<std::atomic<std::uint64_t>> offsets;
    // How often each didn't read back; past this many, the disk is at fault.
    static constexpr int mostLost = 3;
    std::vector<std::atomic<std::uint8_t>> timesLost;
    std::vector<std::uint32_t> sizes;
    std::atomic<std::uint64_t> last, wanted {0}, madeCount {0};
    std::atomic<std::uint32_t> wantedAt {0};
    std::atomic<bool> stopping {false}, gaveUp {false};
    // Held by the program that writes to the shared file, until it closes it.
    juce::InterProcessLock writing;
    juce::File path;
    bool holding = false, ownCopy = false, tracing = false;
    // The tracer's alone, once it starts.
    juce::int64 end = 0;
    std::mutex readMutex;
    std::unique_ptr<juce::FileInputStream> reader;
    std::unique_ptr<juce::FileOutputStream> writer;
    mutable std::mutex decoderMutex;
    osci::Subprocess* decoding = nullptr;
    juce::String failure;
    std::thread tracer;
};
}
