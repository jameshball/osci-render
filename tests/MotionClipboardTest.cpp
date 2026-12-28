#include <JuceHeader.h>
#include "../Source/motion/model/Document.h"
#include "../Source/motion/import/SourceDecoding.h"
#include "../Source/motion/live/SoundSource.h"
#include "../Source/motion/model/PropertyTarget.h"

class MotionClipboardTest : public juce::UnitTest {
public:
    MotionClipboardTest() : juce::UnitTest("Motion clipboard commands", "Motion") {}

    struct Fixture {
        juce::UndoManager undo;
        motion::Document document{undo};
        motion::Id first = 0, second = 0, track = 0;
        void initialise() {
            auto asset = std::make_shared<motion::Asset>();
            asset->id = document.newId(); asset->name = "triangle.obj"; asset->extension = ".obj";
            const juce::String obj("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
            asset->data.append(obj.toRawUTF8(), obj.getNumBytesAsUTF8());
            motion::decodeAsset(*asset);
            auto a = motion::Document::makeClip(document.newId(), *asset, 0);
            a.duration = 2;
            a.properties["position.x"].setKey({0, 0, motion::Interpolation::linear});
            a.properties["position.x"].setKey({1, 1, motion::Interpolation::cubic, 0, 2, .3, .6});
            auto b = motion::Document::makeClip(document.newId(), *asset, 4);
            b.duration = 2;
            first = a.id; second = b.id;
            motion::Track row;
            row.id = track = document.newId(); row.name = "Row";
            row.insert(a, motion::Tempo(120)); row.insert(b, motion::Tempo(120));
            motion::Project project;
            project.duration = 10; project.assets = {asset}; project.tracks = {row};
            document.reset(std::move(project));
        }
        std::vector<motion::Document::CopiedClip> copy(std::initializer_list<motion::Id> ids) const {
            std::vector<motion::Document::CopiedClip> result;
            for (const auto& row : document.project().tracks) {
                for (const auto& clip : row.clips) {
                    if (std::find(ids.begin(), ids.end(), clip.id) != ids.end()) { result.push_back({row.id, row.kind, row.name, clip}); }
                }
            }
            return result;
        }
        const motion::Clip* clip(motion::Id id) const {
            for (const auto& row : document.project().tracks) {
                for (const auto& item : row.clips) { if (item.id == id) { return &item; } }
            }
            return nullptr;
        }
    };

    void runTest() override {
        beginTest("Pasting into free space reuses the original track with fresh identities");
        {
            Fixture f; f.initialise();
            std::vector<motion::Id> pasted;
            expect(f.document.pasteClips(f.copy({f.first}), 7, pasted).wasOk());
            expectEquals(static_cast<int>(pasted.size()), 1);
            const auto* copy = f.clip(pasted[0]);
            expect(copy != nullptr && copy->start == 7 && copy->id != f.first);
            expectEquals(static_cast<int>(f.document.project().tracks.size()), 1);
            if (copy != nullptr) { expectEquals(copy->properties.at("position.x").evaluate(.5), f.clip(f.first)->properties.at("position.x").evaluate(.5)); }
            expect(f.undo.getUndoDescription() == "Paste triangle.obj");
            expect(f.undo.undo());
            expectEquals(static_cast<int>(f.document.project().tracks[0].clips.size()), 2);
        }
        beginTest("Several clips retime together in one undo step, checked after all move");
        {
            Fixture f; f.initialise();
            const motion::Tempo tempo(120);
            auto a = f.clip(f.first)->timing(tempo);
            auto b = f.clip(f.second)->timing(tempo);
            a.moveTo(3);
            b.moveTo(7);
            a.setDuration(4);
            // Changing the first clip alone would cover the second one.
            expect(f.document.setClipTiming(f.first, a).failed());
            expect(f.document.setClipTimings({{f.first, a}, {f.second, b}}).wasOk());
            expectEquals(f.clip(f.first)->start, 3.0);
            expectEquals(f.clip(f.second)->start, 7.0);
            expect(f.undo.getUndoDescription() == "Change clip timing");
            expect(f.undo.undo());
            expectEquals(f.clip(f.first)->start, 0.0);
            expectEquals(f.clip(f.second)->start, 4.0);
            a.setDuration(4);
            b.moveTo(4);
            const auto description = f.undo.getUndoDescription();
            expect(f.document.setClipTimings({{f.first, a}, {f.second, b}}).failed(), "Results that cover a clip are rejected");
            expectEquals(f.clip(f.first)->start, 0.0);
            expect(f.undo.getUndoDescription() == description, "A rejected batch adds no undo step");
        }
        beginTest("A clip's timing stays within what a composition may be: ending within 24 hours, at most 1000 times as fast");
        {
            Fixture f; f.initialise();
            const motion::Tempo tempo(120);
            const auto original = f.clip(f.second)->timing(tempo);
            const auto rejected = [&](auto change) {
                auto timing = original;
                change(timing);
                return f.document.setClipTiming(f.second, timing).failed() && f.document.setClipTimings({{f.second, timing}}).failed();
            };
            expect(rejected([](motion::ClipTiming& t) { t.setDuration(1.0e308); }), "an endless clip");
            expect(rejected([](motion::ClipTiming& t) { t.moveTo(999999999999.0); }), "a clip starting ages from now");
            expect(rejected([](motion::ClipTiming& t) { t.offset = 1.0e308; }), "an offset past any source");
            expect(rejected([](motion::ClipTiming& t) { t.rate = 1.0e308; }), "an absurd speed");
            auto fine = original;
            fine.rate = 1000;
            fine.setDuration(60);
            expect(f.document.setClipTiming(f.second, fine).wasOk(), "a long, fast clip within the limits");
        }
        beginTest("Nudged clips move together, presses in a row one undo step, never covering another or before the start");
        {
            Fixture f; f.initialise();
            const auto description = f.undo.getUndoDescription();
            expect(f.document.nudgeClips({f.first}, -.1).failed(), "Nothing moves before the start");
            expect(f.undo.getUndoDescription() == description);
            expect(f.document.nudgeClips({f.first, f.second}, .5).wasOk());
            expect(f.document.nudgeClips({f.first, f.second}, .5).wasOk());
            expectEquals(f.clip(f.first)->start, 1.0);
            expectEquals(f.clip(f.second)->start, 5.0);
            expect(f.undo.getUndoDescription() == "Nudge 2 clips");
            expect(f.document.nudgeClips({f.first}, 4).failed(), "A clip can't cover another");
            expectEquals(f.clip(f.first)->start, 1.0);
            expect(f.undo.undo());
            expectEquals(f.clip(f.first)->start, 0.0);
            expectEquals(f.clip(f.second)->start, 4.0);
        }
        beginTest("Live sources clips draw hold export up, are left out of the rest, and their capture draws in their place");
        {
            Fixture f; f.initialise();
            motion::Id live = 0;
            expect(f.document.addBlenderSource("Wave", {51650, true}, live).wasOk());
            expect(f.document.liveSourcesInUse().empty(), "A live source no clip draws holds nothing up");
            auto project = f.document.mainProject();
            const auto wave = motion::findAsset(project.assets, live);
            motion::Track row;
            row.id = f.document.newId(); row.name = "Live";
            const auto clip = motion::Document::makeClip(f.document.newId(), *wave, 0);
            row.insert(clip, motion::Tempo(120));
            project.tracks.push_back(row);
            f.document.reset(std::move(project));
            expect(f.document.liveSourcesInUse().size() == 1);
            const auto rest = motion::Document::withoutLiveSources(f.document.mainProject());
            expect(rest.tracks[1].clips.empty() && rest.tracks[0].clips.size() == 2, "Only the live source's clips are left out");
            const auto triangle = f.clip(f.first)->asset;
            expect(f.document.drawSourceInstead(live, triangle).wasOk());
            expect(f.document.liveSourcesInUse().empty());
            const auto* replaced = f.clip(clip.id);
            expect(replaced != nullptr && replaced->asset == triangle && replaced->name == "triangle.obj", "The clip draws the capture, renamed after it");
            expect(f.undo.undo());
            expect(f.document.liveSourcesInUse().size() == 1);
        }
        beginTest("A recording that went on past the end of the composition can have room made for it");
        {
            Fixture f; f.initialise();
            motion::Id live = 0;
            expect(f.document.addLiveSound(motion::livesound::encode({"Desk", "desk"}), "Live sound", live).wasOk());
            auto project = f.document.mainProject();
            project.duration = 8;
            motion::Track row;
            row.id = f.document.newId(); row.name = "Live"; row.kind = motion::TrackKind::audio;
            auto clip = motion::Document::makeClip(f.document.newId(), *motion::findAsset(project.assets, live), 0);
            clip.start = 2;
            clip.duration = 6;
            row.insert(clip, motion::Tempo(120));
            project.tracks.push_back(row);
            const auto silence = [](double seconds) {
                return motion::PreparedAudio::create(8000, 1, static_cast<std::uint64_t>(seconds * 8000), [](float* const* channels, std::size_t count, std::size_t, std::size_t frames) {
                    for (std::size_t channel = 0; channel < count; ++channel) { std::fill_n(channels[channel], frames, 0.0f); }
                    return true;
                }).audio;
            };
            auto recording = std::make_shared<motion::Asset>();
            recording->id = f.document.newId();
            recording->name = "Take";
            recording->extension = ".wav";
            recording->audio = silence(20);
            auto brief = std::make_shared<motion::Asset>(*recording);
            brief->id = f.document.newId();
            brief->audio = silence(5);
            project.assets.push_back(recording);
            project.assets.push_back(brief);
            f.document.reset(std::move(project));
            const auto first = f.clip(f.first)->end(), last = f.clip(f.second)->end();
            expect(!f.document.longerThanItsClip(live, brief->id).has_value());
            const auto longer = f.document.longerThanItsClip(live, recording->id);
            expect(longer.has_value());
            expectWithinAbsoluteError(longer.value_or(0), 22.0, .01);
            expect(f.document.drawSourceInstead(live, recording->id, true).wasOk());
            expectWithinAbsoluteError(f.document.project().duration, 22.0, .01);
            expectWithinAbsoluteError(f.clip(clip.id)->end(), 22.0, .01);
            expectEquals(f.clip(f.first)->end(), first, "what ended before stays as it was");
            expect(std::abs(last - 8) > .01 || std::abs(f.clip(f.second)->end() - 22) < .01, "and what lasted to the end still does");
            expect(f.undo.undo());
            expectEquals(f.document.project().duration, 8.0, "in one step");
            expect(f.document.drawSourceInstead(live, recording->id).wasOk());
            expectEquals(f.document.project().duration, 8.0);
            // Recorded together, all of them are used in one step, with room
            // for the longest.
            expect(f.undo.undo());
            const auto other = f.clip(f.first)->asset;
            auto picture = std::make_shared<motion::Asset>(*motion::findAsset(f.document.mainProject().assets, other));
            picture->id = f.document.newId();
            f.document.edit("Add", [&](motion::Project& changed) { changed.assets.push_back(picture); });
            expect(!f.document.drawSourcesInstead({{live, recording->id}, {other, recording->id}}).wasOk(), "a sound can't stand in for a picture");
            expect(f.clip(clip.id)->asset == live, "and then neither is used");
            expect(f.document.drawSourcesInstead({{live, recording->id}, {other, picture->id}}, true).wasOk());
            expect(f.clip(clip.id)->asset == recording->id && f.clip(f.first)->asset == picture->id);
            expectWithinAbsoluteError(f.document.project().duration, 22.0, .01);
            expect(f.undo.undo());
            expect(f.clip(clip.id)->asset == live && f.clip(f.first)->asset == other);
            expectEquals(f.document.project().duration, 8.0);
        }
        beginTest("Pasting onto occupied time creates one overflow track below the original");
        {
            Fixture f; f.initialise();
            std::vector<motion::Id> pasted;
            expect(f.document.pasteClips(f.copy({f.first, f.second}), 1, pasted).wasOk());
            const auto& tracks = f.document.project().tracks;
            expectEquals(static_cast<int>(tracks.size()), 2);
            expect(tracks[1].clips.size() == 2 && tracks[1].name == "Row", "Both copies share one overflow track");
            expectEquals(f.clip(pasted[1])->start - f.clip(pasted[0])->start, 4.0, "Relative timing is kept");
            expect(f.undo.undo());
            expectEquals(static_cast<int>(f.document.project().tracks.size()), 1);
        }
        beginTest("Keys paste with relative timing, interpolation and handles onto another clip");
        {
            Fixture f; f.initialise();
            const auto& keys = f.clip(f.first)->properties.at("position.x").keyframes();
            std::vector<motion::Document::CopiedKey> copied {{"position.x", 0, keys[0]}, {"position.x", 1, keys[1]}};
            expect(f.document.pasteKeys(f.second, copied, 4.5).wasOk());
            const auto& pasted = f.clip(f.second)->properties.at("position.x").keyframes();
            expectEquals(static_cast<int>(pasted.size()), 2);
            if (pasted.size() == 2) {
                expectWithinAbsoluteError(pasted[0].time, .5, 1e-12);
                expectWithinAbsoluteError(pasted[1].time, 1.5, 1e-12);
                expect(pasted[1].interpolation == motion::Interpolation::cubic && pasted[1].outgoingSlope == 2 && pasted[1].outgoingInfluence == .6);
            }
            expect(f.undo.getUndoDescription() == "Paste keys");
            expect(f.undo.undo());
            expect(!f.clip(f.second)->properties.at("position.x").animated());
        }
        beginTest("Musical tempo changes keep markers, cuts and project-time keys on their beats");
        for (const bool musical : {true, false}) {
            Fixture f; f.initialise();
            motion::Camera camera; camera.id = f.document.newId();
            camera.properties["position.x"].setKey({2, 0, motion::Interpolation::cubic, 0, 1});
            camera.properties["position.x"].setKey({4, 2, motion::Interpolation::linear});
            f.document.edit("Setup", [&](motion::Project& project) {
                project.timeDisplay = musical ? motion::TimeDisplay::beats : motion::TimeDisplay::seconds;
                project.cameras = {camera};
                project.cameraCuts = {{f.document.newId(), camera.id, 2, 2}};
                project.markers = {{f.document.newId(), 3, "Drop"}};
            });
            expect(f.document.changeTempo(240).wasOk());
            const auto& project = f.document.project();
            const auto scale = musical ? .5 : 1.0;
            expectWithinAbsoluteError(project.markers[0].time, 3 * scale, 1e-12);
            expectWithinAbsoluteError(project.cameraCuts[0].start, 2 * scale, 1e-12);
            expect(project.cameraCuts[0].end() <= 4 * scale + 1e-12);
            const auto& keys = project.cameras[0].properties.at("position.x").keyframes();
            expectWithinAbsoluteError(keys[1].time, 4 * scale, 1e-12);
            expectWithinAbsoluteError(keys[0].outgoingSlope, 1 / scale, 1e-12, "Slopes steepen with the shorter span");
            juce::UndoManager reopenedUndo;
            motion::Document reopened(reopenedUndo);
            expect(reopened.load(f.document.save()).wasOk(), "A tempo change always saves a loadable project");
            expect(f.undo.undo());
            expectWithinAbsoluteError(f.document.project().markers[0].time, 3.0, 1e-12);
        }
        beginTest("Slowing a musical project keeps late markers inside the longer composition");
        {
            Fixture f; f.initialise();
            f.document.edit("Setup", [&](motion::Project& project) {
                project.timeDisplay = motion::TimeDisplay::beats;
                project.markers = {{f.document.newId(), 9.5, "Late"}};
            });
            expect(f.document.changeTempo(60).wasOk());
            expect(f.document.project().markers[0].time <= f.document.project().duration);
            juce::UndoManager reopenedUndo;
            motion::Document reopened(reopenedUndo);
            expect(reopened.load(f.document.save()).wasOk());
        }

        beginTest("Sources rename and only unused sources can be removed, in one undo step");
        {
            Fixture f; f.initialise();
            auto spare = std::make_shared<motion::Asset>(*f.document.project().assets[0]);
            spare->id = f.document.newId(); spare->name = "spare.obj";
            const auto used = f.document.project().assets[0]->id;
            f.document.edit("Add spare", [spare](motion::Project& project) { project.assets.push_back(spare); });
            expect(f.document.assetUses(used) == 2 && f.document.assetUses(spare->id) == 0);
            expect(f.document.renameAsset(spare->id, "  Spare shape  ").wasOk());
            expect(f.document.project().assets[1]->name == "Spare shape");
            expect(f.document.renameAsset(spare->id, "").failed());
            int removed = 0;
            expect(f.document.removeUnusedAssets({used}, removed).failed() && removed == 0, "A used source is kept");
            expect(f.document.removeUnusedAssets({}, removed).wasOk() && removed == 1);
            expectEquals(static_cast<int>(f.document.project().assets.size()), 1);
            expect(f.undo.getUndoDescription() == "Remove source");
            expect(f.undo.undo());
            expectEquals(static_cast<int>(f.document.project().assets.size()), 2);
        }

        beginTest("Removing a used source removes its clips with it, in one undo step");
        {
            Fixture f; f.initialise();
            const auto used = f.document.project().assets[0]->id;
            const auto name = f.document.project().assets[0]->name;
            expect(f.document.assetUses(used) == 2);
            int clips = 0;
            expect(f.document.removeSource(used, clips).wasOk());
            expectEquals(clips, 2);
            expect(f.document.project().assets.empty() && f.document.assetUses(used) == 0);
            expect(f.undo.getUndoDescription() == "Remove " + name);
            expect(f.undo.undo());
            expect(f.document.assetUses(used) == 2 && f.document.project().assets.size() == 1, "Undo brings back the source and its clips");
            f.document.edit("Lock", [](motion::Project& project) { project.tracks.change(0).locked = true; });
            expect(f.document.removeSource(used, clips).failed() && f.document.assetUses(used) == 2, "A locked track keeps the source and its clips");
        }

        beginTest("Undo and redo are told apart from new edits, so a notice about an edit can go");
        {
            Fixture f; f.initialise();
            int steps = 0;
            f.document.onHistoryStep = [&steps] { ++steps; };
            f.document.edit("Rename", [](motion::Project& project) { project.name = "Renamed"; });
            expectEquals(steps, 0, "a new edit is no history step");
            expect(f.undo.undo());
            expectEquals(steps, 1);
            expect(f.undo.redo());
            expectEquals(steps, 2);
            f.document.onHistoryStep = nullptr;
        }

        beginTest("Locked tracks reject pasted keys without an undo step");
        {
            Fixture f; f.initialise();
            f.document.edit("Lock", [](motion::Project& project) { project.tracks.change(0).locked = true; });
            const auto description = f.undo.getUndoDescription();
            const auto& keys = f.clip(f.first)->properties.at("position.x").keyframes();
            expect(f.document.pasteKeys(f.second, {{"position.x", 0, keys[0]}}, 4).failed());
            expect(f.undo.getUndoDescription() == description);
        }
        beginTest("A new modulation moves a property by a quarter of its range, or a quarter unit when it has none");
        {
            Fixture f; f.initialise();
            const auto& project = f.document.project();
            expectWithinAbsoluteError(motion::Document::routeAmount(project, f.first, "rings", {}), 25.0, 1.0e-9);
            expectWithinAbsoluteError(motion::Document::routeAmount(project, f.first, "opacity", {}), 25.0, 1.0e-9);
            expectWithinAbsoluteError(motion::Document::routeAmount(project, f.first, "position.x", {}), 0.25, 1.0e-9);
            expectWithinAbsoluteError(motion::Document::routeAmount(project, f.first, "scale.y", {}), 0.25, 1.0e-9);
            expectWithinAbsoluteError(motion::Document::routeAmount(project, f.first, "rotation.z", {}), 45.0, 1.0e-9);
            expectWithinAbsoluteError(motion::Document::routeAmount(project, f.first, "colour.hue", {}), 45.0, 1.0e-9);
            expectWithinAbsoluteError(motion::Document::routeAmount(project, f.first, "colour.brightness", {}), 25.0, 1.0e-9);
        }
        beginTest("A property's keyframes go in one step, holding its value at the playhead, and come back on undo");
        {
            Fixture f; f.initialise();
            f.document.edit("Key", [&](motion::Project& project) {
                auto* curve = motion::findPropertyCurve(project, f.first, "position.x");
                curve->setKey({0.0, 0.0, motion::Interpolation::linear});
                curve->setKey({1.0, 2.0, motion::Interpolation::linear});
            });
            const auto clip = f.clip(f.first);
            const auto at = clip->start + 0.5;
            expect(f.document.removeKeyframes(f.first, {"position.x", "position.y"}, at, "position").wasOk());
            const auto* curve = motion::findPropertyCurve(f.document.project(), f.first, "position.x");
            expect(curve != nullptr && !curve->animated());
            if (curve != nullptr) { expectWithinAbsoluteError(curve->base, 1.0, 1.0e-6); }
            expect(f.undo.getUndoDescription() == "Remove position keyframes");
            expect(f.document.removeKeyframes(f.first, {"position.x"}, at, "position").failed(), "nothing left to remove");
            expect(f.undo.undo());
            curve = motion::findPropertyCurve(f.document.project(), f.first, "position.x");
            expect(curve != nullptr && curve->keyframes().size() == 2);
        }
        beginTest("Undo history is bounded by memory while keeping recent steps");
        {
            juce::UndoManager undo(300, 3);
            motion::Document document(undo);
            motion::Project project;
            motion::Camera camera;
            camera.id = document.newId();
            project.cameras = {camera};
            document.reset(project);
            // Each step adds 2000 keys (~100 KiB per snapshot pair).
            for (int step = 0; step < 20; ++step) {
                document.edit("Add keys", [step](motion::Project& updated) {
                    auto& curve = updated.cameras[0].properties["position.x"];
                    for (int key = 0; key < 2000; ++key) { curve.setKey({step * 10000.0 + key, 1.0, motion::Interpolation::linear}); }
                });
            }
            int kept = 0;
            while (undo.canUndo() && kept < 50) { undo.undo(); ++kept; }
            expect(kept >= 3 && kept < 20, "kept " + juce::String(kept) + " of 20 steps");
        }
        beginTest("Replacing a source swaps its media under the same identity");
        {
            Fixture f; f.initialise();
            const auto original = f.document.project().assets[0];
            auto square = std::make_shared<motion::Asset>();
            square->id = original->id; square->name = "square.svg"; square->extension = ".svg";
            const juce::String svg("<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 10 10'><rect x='1' y='1' width='8' height='8' fill='none' stroke='black'/></svg>");
            square->data.append(svg.toRawUTF8(), svg.getNumBytesAsUTF8());
            expect(motion::decodeAsset(*square).wasOk());
            expect(f.document.replaceAsset(original->id, square).wasOk());
            expect(f.document.project().assets[0]->name == "square.svg");
            expect(f.clip(f.first) != nullptr && f.clip(f.first)->asset == original->id, "clips keep their source identity");
            expect(f.undo.getUndoDescription() == "Replace source");
            expect(f.undo.undo());
            expect(f.document.project().assets[0] == original);
        }
        beginTest("Clip steps name the clip they were done to, or how many");
        {
            Fixture f; f.initialise();
            motion::Id copy = 0;
            expect(f.document.duplicateClip(f.second, copy).wasOk());
            expect(f.undo.getUndoDescription() == "Duplicate triangle.obj");
            expect(f.document.removeClips({f.first}).wasOk());
            expect(f.undo.getUndoDescription() == "Delete triangle.obj", "named from before the clip went");
            expect(f.document.removeClips({f.second, copy}, true).wasOk());
            expect(f.undo.getUndoDescription() == "Ripple delete 2 clips");
            expect(motion::clipStep("Move", {std::string()}) == "Move clip", "an unnamed clip is a clip");
        }
    }
};
static MotionClipboardTest motionClipboardTest;
