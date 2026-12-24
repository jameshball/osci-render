#include <JuceHeader.h>
#include "../Source/motion/import/SourceDecoding.h"
#include "../Source/motion/import/VideoLines.h"
#include "../Source/motion/model/Document.h"
#include "../Source/motion/render/BeamRenderer.h"

// Frames kept outside memory: a window of them for the render thread, and a
// long video's in a file, made from where it is played.
class MotionPointStreamTest : public juce::UnitTest {
public:
    MotionPointStreamTest() : juce::UnitTest("Motion streamed frames", "Motion") {}

    void runTest() override {
        beginTest("The render thread gets whole frames, the last while the next isn't there, wherever it goes");
        {
            auto origin = std::make_shared<Numbered>(frames, stride);
            const auto made = motion::PreparedPointFrames::stream(30, frames, stride, origin);
            expect(static_cast<bool>(made) && made.source->isStreamed() && made.source->frameCount() == frames);
            motion::PreparedPointFrames::Copy copy;
            copy.reserve();
            juce::Random random(7);
            struct Way { const char* name; int step; int jumpEvery; };
            for (const auto way : {Way {"straight", 1, 0}, Way {"backwards", -1, 0}, Way {"four times as fast", 4, 0}, Way {"jumping", 1, 20}}) {
                std::int64_t at = 5000;
                int late = 0, torn = 0, asked = 0;
                // Let it settle where it starts.
                for (int wait = 0; wait < 200 && !made.source->copyFrame(static_cast<std::size_t>(at), 0, copy); ++wait) { juce::Thread::sleep(1); }
                for (int cycle = 0; cycle < 240; ++cycle) {
                    if (way.jumpEvery > 0 && cycle % way.jumpEvery == way.jumpEvery - 1) { at = random.nextInt(static_cast<int>(frames)); }
                    at = ((at + way.step) % static_cast<std::int64_t>(frames) + static_cast<std::int64_t>(frames)) % static_cast<std::int64_t>(frames);
                    if (made.source->copyFrame(static_cast<std::size_t>(at), 0, copy)) {
                        ++asked;
                        if (copy.frame != static_cast<std::size_t>(at)) { ++late; }
                        for (std::size_t index = 0; index < stride; ++index) {
                            if (copy.points[index].x != Numbered::value(copy.frame)) { ++torn; break; }
                        }
                    }
                    juce::Thread::sleep(2);
                }
                expectEquals(torn, 0, juce::String(way.name) + ": never part of one frame and part of another");
                expect(asked > 200, juce::String(way.name) + ": always something to draw");
                logMessage(juce::String(way.name) + ": " + juce::String(late) + " late of 240");
            }
        }

        beginTest("Frames still being made are waited for only by a thread that says so");
        {
            auto origin = std::make_shared<Numbered>(frames, stride);
            origin->made.store(10);
            const auto source = motion::PreparedPointFrames::stream(30, frames, stride, origin).source;
            expect(source->frame(9) != nullptr && source->frame(9)->x == Numbered::value(9));
            const auto lateBefore = motion::PreparedPointFrames::late();
            const auto* held = source->frame(500);
            expect(held != nullptr && held->x == Numbered::value(9), "not there yet: the last one it had");
            expect(motion::PreparedPointFrames::late() == lateBefore + 1, "and said to be late");
            expectEquals(static_cast<int>(origin->wanted.load()), 500, "but asked for");
            std::thread maker([&origin] { juce::Thread::sleep(60); origin->made.store(frames); });
            {
                const motion::PreparedPointFrames::Waiting waiting;
                const auto* late = source->frame(500);
                expect(late != nullptr && late->x == Numbered::value(500), "waited for");
            }
            maker.join();
        }

        beginTest("A beam draws two clips of one streamed source, each at its own frame");
        {
            auto origin = std::make_shared<Numbered>(frames, stride);
            auto asset = std::make_shared<motion::Asset>();
            asset->id = 1;
            asset->name = "Long.mp4";
            asset->extension = ".mp4";
            asset->source = std::make_shared<const motion::PreparedSource>(motion::PreparedPointFrames::stream(30, frames, stride, origin).source);
            motion::Project project;
            project.duration = 20;
            project.assets = {asset};
            for (motion::Id track = 0; track < 2; ++track) {
                motion::Track made;
                made.id = 10 + track;
                motion::Clip clip;
                clip.id = 20 + track;
                clip.asset = 1;
                clip.duration = 20;
                clip.offset = track == 0 ? 0 : 100;
                clip.properties = motion::defaultProperties(motion::objectPropertySpecs);
                made.clips = {clip};
                project.tracks.push_back(made);
            }
            const motion::PreparedComposition composition(project, 48000);
            const motion::PreparedPointFrames::Waiting waiting;
            motion::BeamRenderer beam;
            beam.planCycle(composition, 2, 48000);
            std::set<std::size_t> drawn;
            for (const auto& segment : beam.plannedSegments()) {
                if (segment.copy != nullptr) { drawn.insert(segment.copy->frame); }
            }
            expect(drawn == std::set<std::size_t> {60, 3060});
        }

        beginTest("Packed frames come back as they were, to a 60,000th of the picture");
        {
            juce::Random random(3);
            std::vector<motion::PointSample> points(4096), back(points.size());
            for (auto& point : points) {
                const auto lit = random.nextFloat() > .3f;
                point = {random.nextFloat() * 2 - 1, random.nextFloat() * 2 - 1, 0, lit ? random.nextFloat() : 0, lit ? 1.0f : 0, lit ? .25f : 0};
            }
            auto packed = motion::VideoLines::pack(points);
            std::vector<std::uint8_t> planes;
            expect(motion::VideoLines::unpack(packed, points.size(), planes, back.data()));
            float place = 0, colour = 0;
            for (std::size_t index = 0; index < points.size(); ++index) {
                place = std::max({place, std::abs(points[index].x - back[index].x), std::abs(points[index].y - back[index].y)});
                colour = std::max({colour, std::abs(points[index].r - back[index].r), std::abs(points[index].g - back[index].g), std::abs(points[index].b - back[index].b)});
            }
            expect(place < 1.0f / 60000 && colour < 1.0f / 500);
            packed.resize(packed.size() / 2);
            expect(!motion::VideoLines::unpack(packed, points.size(), planes, back.data()), "half a frame is none");
        }
    }

private:
    static constexpr std::size_t frames = 9000, stride = 4096;
    // Every point of a frame says which frame it is.
    struct Numbered final : motion::PointFrameOrigin {
        Numbered(std::size_t frames, std::size_t stride) : made(frames), stride(stride) {}
        static float value(std::size_t frame) { return static_cast<float>(frame) / 16384.0f; }
        bool read(std::size_t frame, motion::PointSample* destination) override {
            if (frame >= made.load()) { return false; }
            for (std::size_t index = 0; index < stride; ++index) { destination[index] = {value(frame), static_cast<float>(index % 7) / 7, 0, 1, 1, 1}; }
            return true;
        }
        void want(std::size_t frame) override { wanted.store(frame); }
        bool failed() const override { return false; }
        std::atomic<std::size_t> made, wanted {0};
        const std::size_t stride;
    };
};
static MotionPointStreamTest motionPointStreamTest;

class MotionVideoLinesTest : public juce::UnitTest {
public:
    MotionVideoLinesTest() : juce::UnitTest("Motion long video", "MotionVideo") {}

    void runTest() override {
        const auto path = juce::SystemStats::getEnvironmentVariable("MOTION_VIDEO_DECODER", "");
        if (path.isEmpty()) {
            logMessage("Long video not run: set MOTION_VIDEO_DECODER.");
            return;
        }
        const juce::File decoder(path);
        beginTest("A long video plays from disk, as finely as a short one, and again without its lines");
        juce::TemporaryFile video(".mp4");
        juce::ChildProcess make;
        expect(make.start(juce::StringArray {path, "-v", "error", "-y", "-f", "lavfi", "-i", "testsrc=size=320x240:rate=30:duration=40", "-c:v", "mpeg4", "-q:v", "3", video.getFile().getFullPathName()}) && make.waitForProcessToFinish(60000));
        motion::Asset asset;
        asset.id = 1;
        asset.name = "long.mp4";
        asset.extension = ".mp4";
        asset.linked = video.getFile();
        asset.rasterSettings.resolution = 128;
        asset.rasterSettings.pointsPerFrame = 4096;
        asset.rasterSettings.videoFrameRate = 30;
        asset.rasterSettings.threshold = .3;
        const auto started = juce::Time::getMillisecondCounterHiRes();
        const auto result = motion::decodeAsset(asset, nullptr, nullptr, decoder);
        expect(result.wasOk(), result.getErrorMessage());
        if (result.failed()) { return; }
        logMessage("Ready to play in " + juce::String(juce::Time::getMillisecondCounterHiRes() - started, 0) + " ms");
        const auto* streamed = asset.source->pointFrames();
        expect(streamed != nullptr && streamed->isStreamed() && asset.bakedData.getSize() == 0);
        expectEquals(static_cast<int>(streamed->frameCount()), 1200);
        expectEquals(static_cast<int>(streamed->pointsPerFrame()), 4096, "all its points");

        const auto whole = motion::VideoSourcePreparer::prepare(video.getFile(), decoder, asset.rasterSettings);
        expect(static_cast<bool>(whole), juce::String(whole.error));
        if (!whole) { return; }
        const motion::PreparedPointFrames::Waiting waiting;
        // The end first, then here and there: whichever part it was traced
        // in, a frame is the same one.
        for (const auto frame : {1199, 1000, 0, 5, 600, 601, 599, 300, 1150, 899}) {
            const auto* points = streamed->frame(static_cast<std::size_t>(frame));
            expect(points != nullptr, "frame " + juce::String(frame));
            if (points == nullptr) { continue; }
            const auto* same = whole.source->frame(static_cast<std::size_t>(frame));
            float apart = 0;
            for (std::size_t index = 0; index < 4096; ++index) { apart = std::max({apart, std::abs(points[index].x - same[index].x), std::abs(points[index].y - same[index].y)}); }
            expect(apart < .001f, "frame " + juce::String(frame) + " is " + juce::String(apart) + " out");
        }

        motion::Project project;
        project.duration = 40;
        project.assets = {std::make_shared<motion::Asset>(asset)};
        motion::Track track;
        track.id = 2;
        track.clips = {motion::Document::makeClip(3, asset, 0)};
        project.tracks = {track};
        juce::UndoManager undo, other;
        motion::Document document(undo), loaded(other);
        document.reset(project);
        motion::VideoSourcePreparer::usualDecoder() = decoder;
        motion::LoadNotes notes;
        const auto reopened = loaded.load(document.save(), &notes);
        expect(reopened.wasOk() && notes.empty() && loaded.project().assets.size() == 1, reopened.getErrorMessage() + notes.lines().joinIntoString("; "));
        if (loaded.project().assets.size() == 1) {
            const auto* again = loaded.project().assets.front()->source->pointFrames();
            expect(again != nullptr && again->isStreamed() && again->frame(700) != nullptr);
        }
    }
};
static MotionVideoLinesTest motionVideoLinesTest;
