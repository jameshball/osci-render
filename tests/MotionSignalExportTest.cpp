#include <JuceHeader.h>
#include "../Source/motion/export/Stretches.h"
#include "../Source/motion/render/SampleClock.h"
#include "../Source/motion/export/SignalExporter.h"
#include "../Source/motion/render/BeamRenderer.h"
#include "../Source/motion/BeamOutput.h"
#include <thread>

class MotionSignalExportTest : public juce::UnitTest {
public:
    MotionSignalExportTest() : juce::UnitTest("Motion offline XYRGB signal export", "Motion") {}

    void runTest() override {
        juce::TemporaryFile directory(".motion-signal-export-tests");
        const auto created = directory.getFile().createDirectory();
        beginTest("A time a hair short of a frame is that frame, and any other stays as it is");
        {
            using motion::Stretches;
            expectEquals(Stretches::frameStart(1.9833, 60), 119.0 / 60);
            expectEquals(Stretches::frameStart(Stretches::lastFrame(1.999999, 60), 60), 119.0 / 60);
            expectEquals(Stretches::frameStart(1.99, 60), 1.99);
            expectEquals(Stretches::frameStart(0, 0), 0.0);
        }

        beginTest("The playhead moves at the playback speed, loops and ends at any speed, and plays on past a loop it started after");
        {
            const auto run = [](double speed, std::int64_t from, int samples, std::int64_t loopStart, std::int64_t loopEnd, std::int64_t duration) {
                double carry = 0;
                auto sample = from;
                int jumps = 0;
                for (int i = 0; i < samples; ++i) {
                    const auto step = motion::advancePlayhead(sample, speed, carry, loopStart, loopEnd, duration);
                    sample = step.sample;
                    jumps += step.jumped ? 1 : 0;
                }
                return std::pair {sample, jumps};
            };
            expectEquals(run(1.0, 0, 1000, 0, 0, 100000).first, static_cast<std::int64_t>(1000));
            expectEquals(run(2.0, 0, 1000, 0, 0, 100000).first, static_cast<std::int64_t>(2000));
            expectEquals(run(4.0, 0, 1000, 0, 0, 100000).first, static_cast<std::int64_t>(4000));
            expectEquals(run(0.5, 0, 1000, 0, 0, 100000).first, static_cast<std::int64_t>(500));
            expectEquals(run(0.25, 0, 1000, 0, 0, 100000).first, static_cast<std::int64_t>(250));
            // A loop from 100 to 200 at 4x (steps of 4 from 0 land on 200) and at 2x from an odd start (never on 200).
            const auto looped = run(4.0, 0, 60, 100, 200, 100000);
            expect(looped.first >= 100 && looped.first < 200 && looped.second == 1, "4x wraps at the loop's end once");
            const auto odd = run(2.0, 101, 60, 100, 200, 100000);
            expect(odd.first >= 100 && odd.first < 200 && odd.second == 1, "a step over the loop's end still wraps");
            // Started past the loop: on to the end, then 0.
            const auto past = run(2.0, 300, 50, 100, 200, 400);
            expectEquals(past.first, static_cast<std::int64_t>(0));
            expectEquals(past.second, 1);
        }

        beginTest("Backwards, the playhead moves back at the speed, wraps at the loop's start to its end, and at 0 to the end");
        {
            const auto run = [](double speed, std::int64_t from, int samples, std::int64_t loopStart, std::int64_t loopEnd, std::int64_t duration) {
                double carry = 0;
                auto sample = from;
                int jumps = 0;
                for (int i = 0; i < samples; ++i) {
                    const auto step = motion::advancePlayhead(sample, speed, carry, loopStart, loopEnd, duration);
                    sample = step.sample;
                    jumps += step.jumped ? 1 : 0;
                }
                return std::pair {sample, jumps};
            };
            expectEquals(run(-1.0, 5000, 1000, 0, 0, 100000).first, static_cast<std::int64_t>(4000));
            expectEquals(run(-2.0, 5000, 1000, 0, 0, 100000).first, static_cast<std::int64_t>(3000));
            expectEquals(run(-0.25, 5000, 1000, 0, 0, 100000).first, static_cast<std::int64_t>(4750));
            const auto looped = run(-4.0, 199, 30, 100, 200, 100000);
            expect(looped.first >= 100 && looped.first < 200 && looped.second == 1, "the loop's start wraps to its end once");
            const auto start = run(-1.0, 10, 20, 0, 0, 400);
            expect(start.first > 380 && start.second == 1, "passing 0 goes on from the end");
            // Started before the loop: back to 0, then the end.
            const auto before = run(-1.0, 50, 60, 100, 200, 400);
            expect(before.first > 380 && before.second == 1);
        }

        beginTest("The exporter writes exact-length five-channel floating-point XYRGB samples");
        expect(created.wasOk(), created.getErrorMessage());
        if (created.failed()) {
            return;
        }
        constexpr double sampleRate = 48000;
        constexpr int frames = 8193;
        auto project = makeProject((frames - 0.4) / sampleRate);
        std::atomic<bool> cancel { false };
        std::atomic<double> progress { 0.0 };
        const auto firstFile = directory.getFile().getChildFile("first.wav");
        const auto exported = motion::SignalExporter::write(project, firstFile, sampleRate, cancel, &progress);
        expect(exported.wasOk(), exported.getErrorMessage());
        if (exported.failed()) {
            return;
        }
        expectEquals(progress.load(), 1.0);
        auto reader = read(firstFile);
        expect(reader != nullptr);
        if (reader == nullptr) {
            return;
        }
        expectEquals(static_cast<int>(reader->numChannels), 5);
        expectEquals(static_cast<int>(reader->bitsPerSample), 32);
        expect(reader->usesFloatingPointData);
        expectEquals(reader->sampleRate, sampleRate);
        expectEquals(reader->lengthInSamples, static_cast<juce::int64>(frames));
        juce::AudioBuffer<float> samples(5, frames);
        expect(reader->read(samples.getArrayOfWritePointers(), 5, 0, frames));
        // The open line (2,-3)->(3,-2) is drawn out and back through dark travel.
        // Every lit sample lies on the line in the authored colour; every sample
        // matches the beam renderer, and each lit run begins and ends at the line.
        const motion::PreparedComposition line(project, sampleRate);
        motion::BeamRenderer beam;
        int lit = 0, offLine = 0, mismatched = 0;
        for (int index = 0; index < frames; ++index) {
            const auto point = beam.sample(line, index / sampleRate, index, sampleRate, true, 1);
            const auto x = samples.getSample(0, index), y = samples.getSample(1, index);
            if (x != point.x || y != point.y || samples.getSample(2, index) != point.r) { ++mismatched; }
            if (samples.getSample(2, index) == 0) { continue; }
            ++lit;
            if (std::abs((y - x) + 5.0f) > 1e-5f || x < 2 - 1e-5f || x > 3 + 1e-5f) { ++offLine; }
            expectWithinAbsoluteError(samples.getSample(2, index), 0.2f, 1e-6f);
            expectWithinAbsoluteError(samples.getSample(3, index), 0.4f, 1e-6f);
            expectWithinAbsoluteError(samples.getSample(4, index), 0.8f, 1e-6f);
        }
        expectEquals(mismatched, 0);
        expectEquals(offLine, 0);
        expect(lit > frames / 2, "Most of each cycle draws the line: " + juce::String(lit));
        reader.reset();

        beginTest("Repeated exports of the same snapshot are byte-for-byte deterministic");
        const auto secondFile = directory.getFile().getChildFile("second.wav");
        motion::PreparedComposition prepared(project);
        const auto repeated = motion::SignalExporter::write(prepared, secondFile, sampleRate, cancel);
        expect(repeated.wasOk(), repeated.getErrorMessage());
        juce::MemoryBlock firstBytes, secondBytes;
        expect(firstFile.loadFileAsData(firstBytes));
        expect(secondFile.loadFileAsData(secondBytes));
        expect(firstBytes == secondBytes);

        beginTest("Wrapping a visual in a neutral reusable instance preserves every exported sample");
        auto nestedProject = project;
        auto definition = std::make_shared<motion::CompositionDefinition>();
        definition->id = 900; definition->duration = project.duration;
        definition->tracks = project.tracks;
        nestedProject.definitions = {definition};
        motion::Clip instance; instance.id = 901; instance.composition = 900; instance.duration = project.duration;
        motion::Track instanceTrack; instanceTrack.id = 902; instanceTrack.clips = {instance};
        nestedProject.tracks = {instanceTrack};
        const auto nestedFile = directory.getFile().getChildFile("nested.wav");
        const motion::PreparedComposition nested(nestedProject);
        expect(nested.preparationError.isEmpty(), nested.preparationError);
        const auto nestedExport = motion::SignalExporter::write(nested, nestedFile, sampleRate, cancel);
        expect(nestedExport.wasOk(), nestedExport.getErrorMessage());
        juce::MemoryBlock nestedBytes;
        expect(nestedFile.loadFileAsData(nestedBytes));
        expect(nestedBytes == firstBytes, "Nested stage preparation must preserve source signal and traversal blanking");
        expect(nestedFile.deleteFile());

        beginTest("Subsampled point-source travel is blanked in live composition sampling and XYRGB export");
        std::vector<motion::PointSample> points(4096, {0.25f, -0.25f, 0, 1, 1, 1});
        points[103].r = points[103].g = points[103].b = 0;
        const auto pointFrames = motion::PreparedPointFrames::create(60, 1, 4096, std::move(points));
        expect(static_cast<bool>(pointFrames), juce::String(pointFrames.error));
        if (pointFrames) {
            auto guardedProject = makeProject(1.0 / 60);
            auto pointAsset = std::make_shared<motion::Asset>(*guardedProject.assets.front());
            pointAsset->source = std::make_shared<motion::PreparedSource>(pointFrames.source);
            guardedProject.assets.front() = pointAsset;
            motion::PreparedComposition guarded(guardedProject);
            // Raw samples at 20/800 and 21/800 miss source sample 103.
            // Both neighbours must be dark, while distant drawing stays lit.
            expect(guarded.sample(0, 20.0 / 800).r > 0);
            for (const int index : {20, 21}) {
                const auto point = guarded.sample(0, index / 800.0, 1.0 / 800);
                expectEquals(point.r, 0.0f);
                expectEquals(point.g, 0.0f);
                expectEquals(point.b, 0.0f);
                expectEquals(point.x, 0.25f);
            }
            const auto guardFile = directory.getFile().getChildFile("guard.wav");
            const auto guardExport = motion::SignalExporter::write(guarded, guardFile, sampleRate, cancel);
            expect(guardExport.wasOk(), guardExport.getErrorMessage());
            auto guardReader = read(guardFile);
            expect(guardReader != nullptr);
            if (guardReader != nullptr) {
                juce::AudioBuffer<float> guardSamples(5, 800);
                expect(guardReader->read(guardSamples.getArrayOfWritePointers(), 5, 0, 800));
                for (const int index : {20, 21}) {
                    for (int channel = 2; channel < 5; ++channel) { expectEquals(guardSamples.getSample(channel, index), 0.0f); }
                }
                expectWithinAbsoluteError(guardSamples.getSample(2, 100), 0.2f, 0.000001f);
            }
            guardReader.reset();
            expect(guardFile.deleteFile());
            // A second visible track halves each object's phase allocation.
            auto secondTrack = guardedProject.tracks.front();
            secondTrack.id = 4;
            secondTrack.clips.front().id = 5;
            guardedProject.tracks.push_back(std::move(secondTrack));
            motion::PreparedComposition shared(guardedProject);
            expectEquals(shared.sample(0, 10.0 / 800, 1.0 / 800).r, 0.0f);
            expectEquals(shared.sample(0, 11.0 / 800, 1.0 / 800).r, 0.0f);
        }

        beginTest("Cancellation before export preserves an existing destination");
        cancel.store(true);
        const auto cancelled = motion::SignalExporter::write(project, firstFile, sampleRate, cancel, &progress);
        expect(cancelled.failed());
        expectEquals(progress.load(), 0.0);
        expectUnchanged(firstFile, firstBytes);

        beginTest("Cancellation after writing begins preserves the existing destination");
        cancel.store(false);
        progress.store(0.0);
        std::atomic<bool> finished { false };
        project.duration = 600;
        std::thread cancelAfterFirstBlock([&] {
            while (!finished.load(std::memory_order_acquire)) {
                if (progress.load(std::memory_order_relaxed) > 0.0) {
                    cancel.store(true, std::memory_order_relaxed);
                    return;
                }
                std::this_thread::yield();
            }
        });
        const auto interrupted = motion::SignalExporter::write(project, firstFile, sampleRate, cancel, &progress);
        finished.store(true, std::memory_order_release);
        cancelAfterFirstBlock.join();
        expect(interrupted.failed());
        expect(progress.load() < 1.0);
        expectUnchanged(firstFile, firstBytes);

        beginTest("Invalid timing fails before replacing a destination");
        cancel.store(false);
        project.duration = 1;
        for (const auto rate : { 0.0, -48000.0, 48000.5, std::numeric_limits<double>::infinity() }) {
            const auto invalid = motion::SignalExporter::write(project, firstFile, rate, cancel);
            expect(invalid.failed());
            expectUnchanged(firstFile, firstBytes);
        }
        for (const auto duration : { 0.0, -1.0, 1.0e-10, std::numeric_limits<double>::quiet_NaN() }) {
            project.duration = duration;
            const auto invalid = motion::SignalExporter::write(project, firstFile, sampleRate, cancel);
            expect(invalid.failed());
            expectUnchanged(firstFile, firstBytes);
        }
        expectEquals(directory.getFile().findChildFiles(juce::File::findFiles, false).size(), 2);

        beginTest("XY, XYZ and inverted-Z exports are the XYRGB export's beam, with its brightness on Z");
        {
            const std::pair<motion::OutputMode, int> formats[] {{motion::OutputMode::xy, 2}, {motion::OutputMode::xyz, 3}, {motion::OutputMode::xyzInverted, 3}};
            for (const auto& [mode, channels] : formats) {
                const auto file = directory.getFile().getChildFile("format-" + juce::String(static_cast<int>(mode)) + ".wav");
                const auto written = motion::SignalExporter::write(makeProject((frames - 0.4) / sampleRate), file, sampleRate, cancel, nullptr, motion::squareScope(), nullptr, mode);
                expect(written.wasOk(), written.getErrorMessage());
                auto formatReader = read(file);
                expect(formatReader != nullptr);
                if (formatReader == nullptr) {
                    continue;
                }
                expectEquals(static_cast<int>(formatReader->numChannels), channels);
                expectEquals(formatReader->lengthInSamples, static_cast<juce::int64>(frames));
                juce::AudioBuffer<float> format(channels, frames);
                expect(formatReader->read(format.getArrayOfWritePointers(), channels, 0, frames));
                int differing = 0, lit = 0;
                for (int index = 0; index < frames; ++index) {
                    if (format.getSample(0, index) != samples.getSample(0, index) || format.getSample(1, index) != samples.getSample(1, index)) { ++differing; }
                    if (channels == 3) {
                        // The line is drawn in (.2, .4, .8): lit at .8, dark at 0.
                        const auto bright = samples.getSample(2, index) == 0 ? 0.0f : 0.8f;
                        const auto z = mode == motion::OutputMode::xyzInverted ? 1 - bright : bright;
                        if (std::abs(format.getSample(2, index) - z) > 1e-6f) { ++differing; }
                        lit += bright > 0;
                    }
                }
                expectEquals(differing, 0);
                if (channels == 3) {
                    expect(lit > 0 && lit < frames, "Expected both lit and dark samples on Z.");
                }
            }
            const auto audio = motion::SignalExporter::write(makeProject(1), directory.getFile().getChildFile("audio.wav"), sampleRate, cancel, nullptr, motion::squareScope(), nullptr, motion::OutputMode::soundtrack);
            expect(audio.failed());
            for (const auto mode : {motion::OutputMode::xy, motion::OutputMode::xyz, motion::OutputMode::xyzInverted}) {
                directory.getFile().getChildFile("format-" + juce::String(static_cast<int>(mode)) + ".wav").deleteFile();
            }
        }

        beginTest("The audio tracks and each scope signal play on outputs of their own, and a smaller device keeps what it can");
        {
            using Mode = motion::OutputMode;
            using Routing = motion::OutputRouting;
            using Signal = motion::BeamSignal;
            const auto both = Routing::inOrder(0, Mode::xy, 2);
            expect(both.fits(4) && !both.fits(3) && both.channels() == 4);
            expect(Routing::inOrder(0, Mode::xy, 1).overlaps(), "they can't share an output");
            // What fits stays; signals move to free outputs; the audio gives way
            // when there is no room for both; too wide plays X and Y.
            expect(motion::fitRouting(both, 16) == both);
            expect(motion::fitRouting(Routing::inOrder(0, Mode::xy, 6), 4) == both);
            expect(motion::fitRouting(both, 2) == Routing::inOrder(Routing::off, Mode::xy, 0));
            const auto narrowed = motion::fitRouting(Routing::inOrder(Routing::off, Mode::xyrgb, 0), 3);
            expect(narrowed.beam == Mode::xy && narrowed.outputOf(Signal::x) == 0 && narrowed.outputOf(Signal::y) == 1);
            expect(motion::fitRouting(Routing::inOrder(4, Mode::soundtrack, 0), 2) == Routing {});
            const auto moved = motion::fitRouting(Routing::inOrder(4, Mode::xy, 0), 4);
            expect(moved.sound == 2 && moved.outputOf(Signal::x) == 0, "only what had no output moves");
            expect(!motion::fitRouting(both, 1).soundOn() && !motion::fitRouting(both, 1).beamOn());

            // X and Y on 3 and 4 with brightness on 1: the audio, short of a pair, stops.
            auto wanted = motion::withForm(both, Mode::xyz, 4);
            expect(wanted.outputOf(Signal::x) == 2 && wanted.outputOf(Signal::y) == 3 && wanted.outputOf(Signal::z) == 0 && !wanted.soundOn());
            expect(motion::withForm(both, Mode::xyz, 6).outputOf(Signal::z) == 4, "a free output comes before the audio's");
            expect(motion::withForm(both, Mode::xyrgb, 4) == both, "too few outputs changes nothing");
            // Off and on again returns to where it was.
            expect(motion::withForm(motion::withForm(wanted, Mode::soundtrack, 4), Mode::xyz, 4) == wanted);
            // A taken output swaps the two; the audio's makes it move.
            const auto swapped = motion::withOutput(wanted, Signal::z, 3, 4);
            expect(swapped.outputOf(Signal::z) == 3 && swapped.outputOf(Signal::y) == 0 && swapped.outputOf(Signal::x) == 2);
            const auto pushed = motion::withOutput(both, Signal::x, 0, 6);
            expect(pushed.outputOf(Signal::x) == 0 && pushed.sound == 4);
            // The audio on the scope's pair: it moves, narrows, or stops.
            expect(motion::withSound(both, 2, 4).outputOf(Signal::x) == 0 && motion::withSound(both, 2, 4).sound == 2);
            expect(motion::withSound(wanted, 0, 4).beam == Mode::xy && motion::withSound(wanted, 0, 4).fits(4));
            expect(!motion::withSound(Routing::inOrder(Routing::off, Mode::xy, 0), 0, 2).beamOn());

            wanted.flipped = {true, false, true, false, false, true};
            wanted.brightnessDelay = -37;
            wanted.silentWhenPaused = true;
            expect(Routing::unpack(wanted.pack()) == wanted && Routing::unpack(both.pack()) == both);
            auto furthest = Routing::inOrder(28, Mode::xyrgb, 26);
            furthest.brightnessDelay = Routing::longestDelay;
            expect(Routing::unpack(furthest.pack()) == furthest);
            expect(Routing::unpack(~std::uint64_t {0}).brightnessDelay <= Routing::longestDelay, "a damaged word is still a routing");
        }

        beginTest("A routing saved before each signal had an output plays as it did");
        {
            using Mode = motion::OutputMode;
            using Routing = motion::OutputRouting;
            using Signal = motion::BeamSignal;
            const auto word = [](int sound, Mode mode, int first, std::uint32_t flags) { return static_cast<std::uint32_t>(sound + 1) | static_cast<std::uint32_t>(mode) << 8 | static_cast<std::uint32_t>(first + 1) << 16 | flags << 24; };
            expect(Routing::fromOldWord(word(0, Mode::xy, 2, 0)) == Routing::inOrder(0, Mode::xy, 2));
            expect(!Routing::fromOldWord(0).has_value());
            // Inverted Z is Z inverted. Swapped: the first output played Y,
            // turned over by the first output's flip.
            const auto old = Routing::fromOldWord(word(Routing::off, Mode::xyzInverted, 0, 1 | 4));
            expect(old.has_value() && old->beam == Mode::xyz && old->flipped[motion::indexOf(Signal::z)]);
            expect(old->outputOf(Signal::x) == 1 && old->outputOf(Signal::y) == 0);
            expect(old->flipped[motion::indexOf(Signal::y)] && !old->flipped[motion::indexOf(Signal::x)]);
            // Counted only the outputs ticked: 3 and 4 alone were its first two.
            juce::BigInteger ticked;
            ticked.setRange(2, 2, true);
            expect(Routing {}.onActive(ticked).sound == 2);
            expect(Routing::inOrder(Routing::off, Mode::xy, 0).onActive(ticked).outputOf(Signal::y) == 3);
            ticked.setRange(0, 4, true);
            expect(Routing::inOrder(0, Mode::xy, 2).onActive(ticked) == Routing::inOrder(0, Mode::xy, 2));
        }

        beginTest("Signals play on any output, each turned over on its own, the rest left as they were");
        {
            using Signal = motion::BeamSignal;
            juce::AudioBuffer<float> beam(6, 1), output(4, 1);
            const float values[6] = {.5f, -.25f, .9f, .2f, .6f, .1f};
            for (int channel = 0; channel < 6; ++channel) { beam.setSample(channel, 0, values[channel]); }
            output.clear();
            output.setSample(1, 0, .7f);
            auto routing = motion::OutputRouting::inOrder(motion::OutputRouting::off, motion::OutputMode::xyz, 0);
            routing.outputs = {2, 3, 0, -1, -1, -1};
            routing.flipped[motion::indexOf(Signal::y)] = true;
            expect(motion::routeBeam(routing, beam, output, 1));
            expectEquals(output.getSample(0, 0), .6f);
            expectEquals(output.getSample(1, 0), .7f);
            expectEquals(output.getSample(2, 0), .5f);
            expectEquals(output.getSample(3, 0), .25f);
            juce::AudioBuffer<float> colour(5, 1);
            auto rgb = motion::OutputRouting::inOrder(motion::OutputRouting::off, motion::OutputMode::xyrgb, 0);
            rgb.flipped[motion::indexOf(Signal::r)] = true;
            expect(motion::routeBeam(rgb, beam, colour, 1));
            expectWithinAbsoluteError(colour.getSample(2, 0), .8f, 1.0e-6f);
            expectEquals(colour.getSample(3, 0), .6f);
            juce::AudioBuffer<float> tooFew(3, 1);
            expect(!motion::routeBeam(routing, beam, tooFew, 1), "no room past the last output");
        }

        beginTest("Brightness plays later or earlier than X and Y, finer than a sample and across blocks");
        {
            constexpr double rate = 192000;
            constexpr int frames = 1000, blockSize = 64;
            juce::AudioBuffer<float> beam(6, frames);
            beam.clear();
            for (int i = 0; i < frames; ++i) {
                beam.setSample(0, i, static_cast<float>(i) / frames);
                for (int channel = 3; channel < 6; ++channel) { beam.setSample(channel, i, static_cast<float>(i) / frames); }
            }
            const auto played = [&](int microseconds, bool inverted) {
                auto routing = motion::OutputRouting::inOrder(motion::OutputRouting::off, motion::OutputMode::xyz, 0);
                routing.brightnessDelay = microseconds;
                routing.flipped[2] = inverted;
                motion::BeamDelay delay;
                delay.prepare(rate);
                juce::AudioBuffer<float> whole(3, frames);
                for (int start = 0; start < frames; start += blockSize) {
                    const auto count = std::min(blockSize, frames - start);
                    juce::AudioBuffer<float> in(beam.getArrayOfWritePointers(), 6, start, count), out(whole.getArrayOfWritePointers(), 3, start, count);
                    expect(motion::routeBeam(routing, in, out, count, &delay));
                }
                return whole;
            };
            for (const auto microseconds : {0, 40, -40, 500, -500}) {
                const auto whole = played(microseconds, false);
                const auto lag = static_cast<float>(std::abs(microseconds) * rate * 1.0e-6 / frames);
                for (const auto i : {400, 511, 999}) {
                    const auto now = static_cast<float>(i) / frames;
                    expectWithinAbsoluteError(whole.getSample(0, i), microseconds < 0 ? now - lag : now, 1.0e-5f);
                    expectWithinAbsoluteError(whole.getSample(2, i), microseconds > 0 ? now - lag : now, 1.0e-5f);
                }
            }
            // Before anything has been held, dark: full voltage where inverted.
            expectEquals(played(500, true).getSample(2, 0), 1.0f);
        }

        beginTest("A scope's Z input gets the beam's brightness: its brightest colour, inverted on request");
        {
            using Routing = motion::OutputRouting;
            const auto zRouting = [](bool inverted) {
                auto routing = Routing::inOrder(Routing::off, motion::OutputMode::xyz, 0);
                routing.flipped[motion::indexOf(motion::BeamSignal::z)] = inverted;
                return routing;
            };
            // x, y, z, r, g, b: lit warm, half lit blue, dark, too bright, not a number.
            juce::AudioBuffer<float> beam(6, 5);
            const float values[6][5] = {{.1f, .2f, .3f, .4f, .5f}, {-.1f, -.2f, -.3f, -.4f, -.5f}, {1, 1, 1, 1, 1},
                {1, 0, 0, 3, std::numeric_limits<float>::quiet_NaN()}, {.78f, .1f, 0, 2, std::numeric_limits<float>::quiet_NaN()}, {.4f, .5f, 0, 1, std::numeric_limits<float>::quiet_NaN()}};
            for (int channel = 0; channel < 6; ++channel) {
                beam.copyFrom(channel, 0, values[channel], 5);
            }
            const float bright[5] = {1, .5f, 0, 1, 0};
            for (const auto inverted : {false, true}) {
                juce::AudioBuffer<float> output(3, 5);
                output.clear();
                expect(motion::routeBeam(zRouting(inverted), beam, output, 5));
                for (int i = 0; i < 5; ++i) {
                    expectEquals(output.getSample(0, i), values[0][i]);
                    expectEquals(output.getSample(1, i), values[1][i]);
                    expectWithinAbsoluteError(output.getSample(2, i), inverted ? 1 - bright[i] : bright[i], 1.0e-6f);
                }
            }
            // XYRGB plays the colours as they are; too few channels or audio plays none of the beam.
            juce::AudioBuffer<float> five(5, 5);
            expect(motion::routeBeam(Routing::inOrder(Routing::off, motion::OutputMode::xyrgb, 0), beam, five, 5));
            expectEquals(five.getSample(2, 0), 1.0f);
            expectEquals(five.getSample(3, 0), .78f);
            expectEquals(five.getSample(4, 0), .4f);
            juce::AudioBuffer<float> stereo(2, 5);
            stereo.clear();
            expect(!motion::routeBeam(zRouting(false), beam, stereo, 5));
            expect(!motion::routeBeam(Routing {}, beam, five, 5));
            expect(motion::routeBeam(Routing::inOrder(Routing::off, motion::OutputMode::xy, 0), beam, stereo, 5));
            expectEquals(stereo.getSample(0, 4), .5f);
            // Muted, the beam rests dark: no voltage on a Z input, full voltage on an inverted one.
            for (const auto inverted : {false, true}) {
                juce::AudioBuffer<float> muted(3, 5);
                expect(motion::routeBeam(zRouting(inverted), beam, muted, 5));
                motion::blankBeam(zRouting(inverted), muted, 5);
                for (int i = 0; i < 5; ++i) {
                    expectEquals(muted.getSample(0, i), 0.0f);
                    expectEquals(muted.getSample(1, i), 0.0f);
                    expectEquals(muted.getSample(2, i), inverted ? 1.0f : 0.0f);
                }
            }
            // Paused, the beam plays on unless it's to be silent then; muted, never.
            auto pausing = zRouting(false);
            expect(pausing.beamHeard(false, true) && pausing.beamHeard(false, false) && !pausing.beamHeard(true, true));
            pausing.silentWhenPaused = true;
            expect(pausing.beamHeard(false, true) && !pausing.beamHeard(false, false) && !pausing.beamHeard(true, true));
            expect(!Routing {}.beamHeard(false, true));
        }
    }

private:
    static motion::Project makeProject(double duration) {
        auto asset = std::make_shared<motion::Asset>();
        asset->id = 1;
        asset->name = "Export line";
        std::vector<std::unique_ptr<osci::Shape>> shapes;
        shapes.push_back(std::make_unique<osci::Line>(osci::Point(2, -3, 0, 1, 1, 1), osci::Point(3, -2, 0, 1, 1, 1)));
        asset->source = std::make_shared<motion::PreparedSource>(std::vector<std::shared_ptr<const motion::PreparedDrawing>> {std::make_shared<motion::PreparedDrawing>(std::move(shapes))}, 30.0);
        motion::Clip clip;
        clip.id = 2;
        clip.asset = asset->id;
        clip.duration = 1.0;
        const auto colour = motion::rgbToHsb({0.2, 0.4, 0.8});
        clip.properties["colour.hue"] = motion::Curve(colour.hue);
        clip.properties["colour.saturation"] = motion::Curve(colour.saturation);
        clip.properties["colour.brightness"] = motion::Curve(colour.brightness);
        motion::Track track;
        track.id = 3;
        track.insert(std::move(clip), motion::Tempo(120));
        motion::Project project;
        project.duration = duration;
        project.assets.push_back(std::move(asset));
        project.tracks.push_back(std::move(track));
        return project;
    }

    static std::unique_ptr<juce::AudioFormatReader> read(const juce::File& file) {
        auto input = file.createInputStream();
        if (input == nullptr) {
            return {};
        }
        juce::WavAudioFormat format;
        return std::unique_ptr<juce::AudioFormatReader>(format.createReaderFor(input.release(), true));
    }

    void expectUnchanged(const juce::File& file, const juce::MemoryBlock& expected) {
        juce::MemoryBlock actual;
        expect(file.loadFileAsData(actual));
        expect(actual == expected, "Export replaced the existing destination after cancellation or failure.");
    }
};
static MotionSignalExportTest motionSignalExportTest;
