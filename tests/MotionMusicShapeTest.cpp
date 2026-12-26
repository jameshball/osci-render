#include <JuceHeader.h>
#include "../Source/motion/import/SourceDecoding.h"
#include "../Source/motion/model/Document.h"
#include "../Source/motion/render/CompositionRenderer.h"
#include "../Source/motion/render/HiddenLineBaker.h"
#include "../Source/motion/export/SignalExporter.h"

// Bars and Landscape: shapes that stand as high as the soundtrack is loud.
class MotionMusicShapeTest : public juce::UnitTest {
public:
    MotionMusicShapeTest() : juce::UnitTest("Motion music shapes", "Motion") {}

    void runTest() override {
        namespace music = motion::music;
        constexpr auto rate = 24000.0;
        const auto tone = [](double frequency, double time) { return static_cast<float>(.5 * std::sin(2 * std::numbers::pi * frequency * time)); };

        beginTest("A note lifts its own bar, at once, and it falls away");
        {
            // Low for a second, then silence, then high.
            const auto project = made("bars", 4, [&](double time) { return time >= 1 && time < 2 ? tone(100, time) : time >= 3 ? tone(3000, time) : 0.0f; });
            const motion::PreparedComposition prepared(project);
            const auto heights = [&](double time) {
                std::vector<double> found;
                for (const auto& clip : prepared.clips) {
                    const auto& place = clip.music->at(time);
                    if (place.shown && found.size() < 12) { found.push_back(place.size.y); }
                }
                return found;
            };
            expectEquals(static_cast<int>(prepared.clips.size()), 48);
            const auto tallest = [&](double time) {
                const auto all = heights(time);
                return static_cast<int>(std::max_element(all.begin(), all.end()) - all.begin());
            };
            const auto pitchOf = [](double frequency) { return juce::roundToInt(11 * std::log(frequency / music::Heights::lowest) / std::log(music::Heights::highest / music::Heights::lowest)); };
            expectEquals(tallest(1.5), pitchOf(100));
            expect(std::abs(tallest(3.5) - pitchOf(3000)) <= 1, juce::String(tallest(3.5)));
            const auto low = static_cast<std::size_t>(pitchOf(100));
            const auto standing = heights(1.5)[low];
            expect(standing > .5 && heights(.95)[low] == music::leastHeight, "none before it");
            expect(heights(1.04)[low] > standing * .8, "up at once: " + juce::String(heights(1.04)[low]));
            expect(heights(2.12)[low] < standing * .8 && heights(2.12)[low] > standing * .2 && heights(2.9)[low] < standing * .05, "and away");
            // The row behind is what this one was.
            const auto& behind = prepared.clips[12 + low].music->at(1.5 + music::rowDelay);
            expectWithinAbsoluteError(behind.size.y, standing, 1.0e-9);
            // The same however its time is come to.
            const motion::PreparedComposition again(project);
            for (const auto time : {3.5, 1.2, 2.05}) { expect(again.clips[low].music->at(time).size.y == prepared.clips[low].music->at(time).size.y); }
        }

        beginTest("Without a song they lie flat, and are still there");
        {
            auto project = made("bars", 4, [](double) { return 0.0f; });
            for (int silent = 0; silent < 2; ++silent) {
                const motion::PreparedComposition prepared(project);
                expect(std::all_of(prepared.clips.begin(), prepared.clips.end(), [](const auto& clip) { return clip.visible(2) && clip.music->at(2).size.y == music::leastHeight; }));
                if (silent == 0) { project.tracks.erase(project.tracks.begin() + 1); }
            }
        }

        beginTest("Another Fall stands in until its own is worked out, and a count is made room for however it moves");
        {
            auto project = made("bars", 4, [&](double time) { return std::fmod(time, .5) < .1 ? tone(100, time) : 0.0f; });
            const motion::PreparedComposition played(project);
            auto& clip = project.tracks.changeById(2)->clips[0];
            clip.properties["generator.fall"] = motion::Curve(.7);
            const auto scene = [&] { return motion::PreparedComposition(project, 48000, nullptr, motion::CompositionPurpose::editorGeometry); };
            {
                const auto shown = scene();
                expect(shown.clips[0].music->whole().standsIn && shown.clips[0].music->whole().heights == played.clips[0].music->whole().heights, "not flat meanwhile");
            }
            const motion::PreparedComposition again(project);
            {
                const auto shown = scene();
                expect(!shown.clips[0].music->whole().standsIn && shown.clips[0].music->whole().heights == again.clips[0].music->whole().heights);
            }
            // A quick peak in the count between two keys.
            motion::Curve count(4);
            count.setKey({1, 4, motion::Interpolation::linear});
            count.setKey({1.01, 20, motion::Interpolation::linear});
            count.setKey({1.02, 4, motion::Interpolation::linear});
            clip.properties["generator.bars"] = count;
            expectEquals(static_cast<int>(motion::PreparedComposition(project).clips.size()), 80);
        }

        beginTest("A row bends into a ring that closes, with its middle where it was");
        {
            auto project = made("bars", 2, [&](double time) { return tone(100, time); });
            auto& clip = project.tracks.changeById(2)->clips[0];
            clip.properties["generator.rows"] = motion::Curve(1);
            for (const auto bend : {0.0, .01, 90.0, -90.0, 360.0}) {
                clip.properties["generator.bend"] = motion::Curve(bend);
                const motion::PreparedComposition prepared(project);
                std::vector<motion::Vec3> middles;
                for (const auto& part : prepared.clips) {
                    if (part.music->at(1).shown) { middles.push_back(part.music->at(1).at); }
                }
                expectEquals(static_cast<int>(middles.size()), 12);
                double closest = 100, furthest = -100;
                for (std::size_t index = 0; index < middles.size(); ++index) {
                    closest = std::min(closest, middles[index].z);
                    furthest = std::max(furthest, middles[index].z);
                    // As far apart as they were: nearly, along a chord.
                    if (index > 0) { expectWithinAbsoluteError((middles[index] - middles[index - 1]).length(), 1.7 / 12, .003); }
                }
                expectWithinAbsoluteError((closest + furthest) / 2, 0.0, .03, juce::String(bend));
                if (bend == 360) { expectWithinAbsoluteError((middles.front() - middles.back()).length(), 1.7 / 12, .003, "it closes"); }
                if (bend == .01) { expect(furthest - closest < 1.0e-3, "no jump as it starts to"); }
            }
        }

        beginTest("A landscape rolls away, each ridge as it was heard, and hides those behind");
        {
            const auto project = made("landscape", 4, [&](double time) { return std::fmod(time, .5) < .08 ? tone(80, time) : 0.0f; });
            const motion::PreparedComposition prepared(project);
            expectEquals(static_cast<int>(prepared.clips.size()), 31);
            const auto shown = std::count_if(prepared.clips.begin(), prepared.clips.end(), [](const auto& clip) { return clip.visible(3); });
            expect(shown == 30, juce::String(static_cast<int>(shown)));
            // One ridge a twelfth of a second later: the next clip along draws it, further back.
            const auto& now = prepared.clips[5].music->at(3.01);
            const auto heard = now.heard, back = now.back;
            const auto& later = prepared.clips[6].music->at(3.01 + 1.0 / 12);
            expect(std::abs(later.heard - heard) < 1.0e-9 && later.back > back);
            motion::hidden::Workspace workspace;
            const auto frame = motion::hidden::cull(prepared, 3.01, workspace, nullptr, nullptr);
            expect(frame != nullptr);
            if (frame != nullptr) {
                double drawn = 0, whole = 0;
                for (std::size_t index = 0; index < prepared.clips.size(); ++index) {
                    const auto* entry = frame->entry(index);
                    if (!prepared.clips[index].visible(3.01)) { continue; }
                    whole += 1;
                    drawn += entry != nullptr ? entry->drawing->length() : 1.0;
                }
                expect(drawn > whole * .2 && drawn < whole * .95, juce::String(drawn) + " of " + juce::String(whole));
            }
        }

        beginTest("Baked frames keep to their memory, nearest the playhead, and more bake as it moves");
        {
            const auto project = made("bars", 20, [&](double time) { return std::fmod(time, .5) < .1 ? tone(100, time) + tone(2000, time) / 3 : 0.0f; });
            const motion::PreparedComposition prepared(project);
            auto& bake = *prepared.hiddenLines;
            bake.budget = std::size_t {6} << 20;
            motion::hidden::Baker baker;
            const auto settle = [&] {
                for (int waits = 0; waits < 6000 && !baker.idle(); ++waits) { juce::Thread::sleep(10); }
            };
            const auto baked = [&](double time) { return bake.at(time) != nullptr; };
            baker.start(prepared.hiddenLines, 48000, 0);
            settle();
            expect(bake.full() && !bake.complete() && !bake.wantsMore());
            expect(baked(0) && baked(.5) && !baked(19));
            expect(bake.bytes() > std::size_t {4} << 20 && bake.bytes() < std::size_t {7} << 20, juce::String(static_cast<juce::int64>(bake.bytes())));
            const auto* held = bake.readFrame(0);
            bake.focusOn(bake.frameOf(15));
            expect(bake.wantsMore());
            baker.start(prepared.hiddenLines, 48000, bake.frameOf(15));
            settle();
            expect(baked(15) && baked(15.5), "what plays next");
            juce::Thread::sleep(2100);
            bake.focusOn(bake.frameOf(8));
            baker.start(prepared.hiddenLines, 48000, bake.frameOf(8));
            settle();
            expect(baked(8) && !baked(0), "what was left behind goes");
            expect(held != nullptr && held->drawings.size() > 0 && held->drawings.front().clip < prepared.clips.size(), "but not one still being drawn");
            // An edit that changes nothing drawn takes over what is baked, though that fills it.
            const motion::PreparedComposition edited(project);
            edited.hiddenLines->budget = bake.budget;
            const auto* was = bake.at(8);
            edited.hiddenLines->inherit(bake);
            baker.start(edited.hiddenLines, 48000, bake.frameOf(8));
            settle();
            expect(was != nullptr && edited.hiddenLines->at(8) == was);
            // With no room at all, what is looked at is still baked.
            const motion::PreparedComposition tight(project);
            tight.hiddenLines->budget = 1;
            baker.start(tight.hiddenLines, 48000, tight.hiddenLines->frameOf(3));
            settle();
            expect(tight.hiddenLines->at(3) != nullptr && !tight.hiddenLines->wantsMore());
        }

        beginTest("A long export, a stretch at a time, is the same as one worked out whole");
        {
            const auto project = made("bars", 70, [&](double time) { return std::fmod(time, .5) < .1 ? tone(100, time) + tone(2000, time) / 3 : 0.0f; });
            const std::atomic<bool> cancel {false};
            const auto written = [&](bool whole) {
                const motion::PreparedComposition prepared(project, 6000);
                expect(motion::hidden::Baker::Ahead::inStretches(*prepared.hiddenLines));
                if (whole) { motion::hidden::Baker::bakeAll(*prepared.hiddenLines, 6000, cancel); }
                const juce::TemporaryFile file(".wav");
                expect(motion::SignalExporter::write(prepared, file.getFile(), 6000, cancel).wasOk());
                juce::MemoryBlock data;
                file.getFile().loadFileAsData(data);
                return data;
            };
            const auto stretches = written(false), whole = written(true);
            expect(stretches.getSize() > 1000000 && stretches == whole);
        }

        beginTest("A long song is listened to once, and is small");
        {
            // Two minutes of the same half second.
            constexpr double seconds = 120;
            const auto started = juce::Time::getMillisecondCounterHiRes();
            const auto spectrum = std::make_shared<const motion::sound::Spectrum>(motion::sound::spectrumOf(static_cast<std::size_t>(seconds * rate), [&](std::size_t index) {
                const auto time = std::fmod(static_cast<double>(index) / rate, .5);
                return time < .1 ? static_cast<float>(1 - time * 10) * ((index * 2654435761u >> 16 & 1) != 0 ? .5f : -.5f) : 0.0f;
            }, nullptr, juce::SystemStats::getNumCpus()));
            const auto listened = juce::Time::getMillisecondCounterHiRes();
            const auto& specs = motion::generator_specs::bars;
            const motion::ClipTiming clock(0, seconds);
            const auto heights = music::heightsOf(spectrum, motion::Curve(.16), specs.back(), clock, true);
            const auto worked = juce::Time::getMillisecondCounterHiRes();
            expect(music::heightsOf(spectrum, motion::Curve(.16), specs.back(), clock, false) == heights, "kept");
            const auto megabytes = static_cast<double>(spectrum->levels.size() * 2 + spectrum->sizes.size() * 12 + heights->levels.size() * 2) / 1.0e6;
            logMessage("Two minutes: heard in " + juce::String((listened - started) / 1000, 1) + " s, worked out in " + juce::String((worked - listened) / 1000, 1) + " s, " + juce::String(megabytes, 0) + " MB");
            expect(megabytes * 3600 / seconds < 160, "an hour of it");
            expect(heights->at(100.03, .5) > .5 && heights->at(100.45, .5) < heights->at(100.03, .5));
            expect(heights->at(-1, .5) == 0 && heights->at(seconds + 1, .5) == 0);
        }
    }

private:
    template <typename Sound>
    static motion::Project made(const juce::String& kind, double seconds, Sound&& sound) {
        motion::Project project;
        project.duration = seconds;
        auto shape = std::make_shared<motion::Asset>();
        shape->id = 1;
        shape->name = kind;
        shape->extension = ".generator";
        shape->data.append(kind.toRawUTF8(), kind.getNumBytesAsUTF8());
        motion::decodeAsset(*shape);
        auto song = std::make_shared<motion::Asset>();
        song->id = 10;
        song->name = "Song";
        song->extension = ".wav";
        std::vector<float> samples(static_cast<std::size_t>(seconds * 24000));
        for (std::size_t index = 0; index < samples.size(); ++index) { samples[index] = sound(static_cast<double>(index) / 24000); }
        const std::array<std::span<const float>, 1> channels {samples};
        song->audio = motion::PreparedAudio::fromPlanar(24000, channels).audio;
        project.assets = {shape, song};
        motion::Track track;
        track.id = 2;
        track.clips.push_back(motion::Document::makeClip(3, *shape, 0, seconds));
        project.tracks.push_back(track);
        motion::Track heard;
        heard.id = 4;
        heard.kind = motion::TrackKind::audio;
        heard.clips.push_back(motion::Document::makeClip(5, *song, 0, seconds));
        project.tracks.push_back(heard);
        return project;
    }
};

static MotionMusicShapeTest motionMusicShapeTest;
