#include <JuceHeader.h>
#include "../Source/motion/model/Document.h"
#include "../Source/motion/import/SourceDecoding.h"
#include "../Source/motion/import/LuaSliderBakes.h"
#include "../Source/motion/render/CompositionRenderer.h"
#include "motion/TestProjects.h"

class MotionLuaSlidersTest : public juce::UnitTest {
public:
    MotionLuaSlidersTest() : juce::UnitTest("Motion Lua sliders", "MotionBake") {}

    void runTest() override {
        juce::MessageManager::getInstance();
        beginTest("Clips without slider curves need no bake");
        juce::UndoManager undo;
        motion::Document document(undo);
        auto asset = std::make_shared<motion::Asset>();
        asset->id = document.newId(); asset->name = "radius.lua"; asset->extension = ".lua";
        const juce::String script("return {slider_a * math.cos(phase), slider_a * math.sin(phase)}");
        asset->data.append(script.toRawUTF8(), script.getNumBytesAsUTF8());
        asset->bakeSettings.duration = 1; asset->bakeSettings.frameRate = 10; asset->bakeSettings.pointsPerFrame = 32;
        const auto decoded = motion::decodeAsset(*asset);
        expect(decoded.wasOk(), decoded.getErrorMessage());
        auto clip = motion::Document::makeClip(document.newId(), *asset, 0);
        clip.duration = 2;
        motion::Track track;
        track.id = document.newId(); track.name = "Lua"; track.insert(clip, motion::Tempo(120));
        motion::Project project;
        project.duration = 4; project.assets = {asset}; project.tracks = {track};
        document.reset(project);

        expect(!motion::LuaSliderBakes::planFor(*asset, clip, motion::Composition {}).has_value());

        beginTest("Animated sliders bake per clip over its content and install as a cache");
        document.edit("Animate slider", [&](motion::Project& updated) {
            auto& curve = updated.tracks.change(0).clips[0].properties["slider.a"];
            curve.setKey({0, 0, motion::Interpolation::linear});
            curve.setKey({2, 1, motion::Interpolation::linear});
        });
        const auto& animated = document.project().tracks[0].clips[0];
        const auto plan = motion::LuaSliderBakes::planFor(*asset, animated, motion::Composition {});
        expect(plan.has_value() && plan->settings.duration == 2.0, "the bake covers the clip's two seconds of content");
        motion::LuaSliderBakes bakes(document);
        bakes.update();
        for (int attempt = 0; attempt < 400 && document.project().tracks[0].clips[0].luaBake == nullptr; ++attempt) {
            juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
        }
        const auto& baked = document.project().tracks[0].clips[0];
        expect(baked.luaBake != nullptr && baked.luaBake->key == plan->key);
        expect(undo.getUndoDescription() == "Animate slider", "installing a bake adds no undo step");
        if (baked.luaBake != nullptr) {
            const auto& source = *baked.luaBake->source;
            expectEquals(static_cast<int>(source.frameCount()), 20);
            // Radius follows the slider: 0 at the start, about 0.95 in the last frame.
            const auto radius = [&](double seconds) { const auto point = source.sample(seconds, 0); return std::hypot(point.x, point.y); };
            expectWithinAbsoluteError(radius(0), 0.0f, 1.0e-6f);
            expectWithinAbsoluteError(radius(1.95), 0.95f, 1.0e-4f);
            motion::PreparedComposition composition(document.project(), 48000, nullptr, motion::CompositionPurpose::editorGeometry);
            expect(composition.clips.size() == 1 && composition.clips[0].source == baked.luaBake->source, "the renderer plays the clip's own bake");
        }

        beginTest("Installing a bake is not an edit; undo keeps the bake that still matches");
        {
            const auto revision = document.revision();
            const auto current = document.project().tracks[0].clips[0].luaBake;
            expect(current != nullptr);
            document.setLuaBake(document.project().tracks[0].clips[0].id, current);
            expectEquals(static_cast<int>(document.revision()), static_cast<int>(revision));
            document.edit("Unrelated", [](motion::Project& updated) { updated.duration = 5; });
            expect(undo.undo());
            expect(document.project().tracks[0].clips[0].luaBake == current, "undo carries the installed bake forward");
        }
        beginTest("Bakes save with the project and load without running the script");
        motion::Project loaded;
        const auto result = motion::Document::prepareLoad(document.save(), loaded);
        expect(result.wasOk(), result.getErrorMessage());
        expect(loaded.tracks[0].clips[0].luaBake != nullptr && loaded.tracks[0].clips[0].luaBake->key == plan->key);

        beginTest("Drawn offline, every Lua clip's sliders bake at once");
        {
            auto offline = document.project();
            offline.tracks.change(0).clips[0].luaBake.reset();
            const auto baked = motion::LuaSliderBakes::bakeAll(offline, nullptr);
            expect(baked.wasOk(), baked.getErrorMessage());
            expect(offline.tracks[0].clips[0].luaBake != nullptr && offline.tracks[0].clips[0].luaBake->key == plan->key, "the same bake the app makes");
        }

        beginTest("Frames too big to save are drawn all the same, and baked again once opened");
        {
            juce::String error;
            const auto big = motion::LuaSliderBakes::bakeNow(*plan, nullptr, error, 64);
            expect(big != nullptr && error.isEmpty() && big->archive.isEmpty(), error);
            if (big != nullptr) {
                const auto point = big->source->sample(1.95, 0);
                expectWithinAbsoluteError(std::hypot(point.x, point.y), 0.95f, 1.0e-4f, "the slider moves in them");
                const auto id = document.project().tracks[0].clips[0].id;
                const auto kept = document.project().tracks[0].clips[0].luaBake;
                document.setLuaBake(id, big);
                motion::Project opened;
                expect(motion::Document::prepareLoad(document.save(), opened).wasOk());
                expect(opened.tracks[0].clips[0].luaBake == nullptr);
                expect(motion::LuaSliderBakes::bakeAll(opened, nullptr).wasOk());
                expect(opened.tracks[0].clips[0].luaBake != nullptr && opened.tracks[0].clips[0].luaBake->key == plan->key);
                document.setLuaBake(id, kept);
            }
        }

        beginTest("Sliders that can't be baked say why until they can, unless their track is muted");
        {
            juce::UndoManager brokenUndo;
            motion::Document broken(brokenUndo);
            auto failing = std::make_shared<motion::Asset>(*asset);
            failing->id = broken.newId(); failing->name = "far.lua"; failing->bakedData.reset();
            const juce::String reaching("if slider_a > 0.5 then error('too far') end return {slider_a, 0}");
            failing->data.replaceAll(reaching.toRawUTF8(), reaching.getNumBytesAsUTF8());
            const auto made = motion::decodeAsset(*failing);
            expect(made.wasOk(), made.getErrorMessage());
            auto one = motion::Document::makeClip(broken.newId(), *failing, 0);
            one.duration = 1; one.properties["slider.a"].base = 1;
            motion::Track lua;
            lua.id = broken.newId(); lua.name = "Lua"; lua.insert(one, motion::Tempo(120));
            motion::Project start;
            start.duration = 1; start.assets = {failing}; start.tracks = {lua};
            broken.reset(start);
            motion::LuaSliderBakes baking(broken);
            const auto finish = [&baking] {
                baking.update();
                for (int attempt = 0; attempt < 400 && baking.busy(); ++attempt) { juce::MessageManager::getInstance()->runDispatchLoopUntil(10); }
            };
            finish();
            expect(!baking.busy() && baking.failure().contains("far.lua") && baking.failure().contains("too far"), baking.failure());
            finish();
            expect(baking.failure().isNotEmpty(), "still so when asked again");
            auto offline = broken.project();
            expect(motion::LuaSliderBakes::bakeAll(offline, nullptr).failed());
            broken.edit("Mute", [](motion::Project& updated) { updated.tracks.change(0).muted = true; });
            finish();
            expect(baking.failure().isEmpty(), "a muted clip isn't drawn");
            offline = broken.project();
            expect(motion::LuaSliderBakes::bakeAll(offline, nullptr).wasOk());
            broken.edit("Nearer", [](motion::Project& updated) {
                updated.tracks.change(0).muted = false;
                updated.tracks.change(0).clips[0].properties["slider.a"].base = 0.25;
            });
            finish();
            expect(baking.failure().isEmpty() && broken.project().tracks[0].clips[0].luaBake != nullptr, baking.failure());
        }

        beginTest("A stale saved bake is dropped at load");
        {
            auto xml = document.save();
            for (auto* property : xml.getChildByName("track")->getChildByName("clip")->getChildWithTagNameIterator("property")) {
                if (property->getStringAttribute("name") == "slider.a") { property->getChildByName("key")->setAttribute("value", "0.25"); }
            }
            motion::Project stale;
            expect(motion::Document::prepareLoad(xml, stale).wasOk());
            expect(stale.tracks[0].clips[0].luaBake == nullptr);
        }
        beginTest("Editing a slider makes the bake stale; removing the sliders clears it");
        document.edit("Change slider", [&](motion::Project& updated) { updated.tracks.change(0).clips[0].properties["slider.a"].setKeyValue(2, 0.5); });
        const auto changed = motion::LuaSliderBakes::planFor(*asset, document.project().tracks[0].clips[0], motion::Composition {});
        expect(changed.has_value() && changed->key != plan->key);
        document.edit("Remove slider", [&](motion::Project& updated) { updated.tracks.change(0).clips[0].properties.erase("slider.a"); });
        bakes.update();
        expect(document.project().tracks[0].clips[0].luaBake == nullptr);

        beginTest("Routed modulators and links reach slider bakes and their key");
        {
            document.edit("Route an LFO", [&](motion::Project& updated) {
                updated.tracks.change(0).clips[0].properties["slider.a"].base = 0.25;
                motion::Modulator lfo;
                lfo.id = 7001; lfo.name = "LFO"; lfo.shape.waveform = motion::ModulationWaveform::square; lfo.shape.rateHz = 1;
                updated.modulators.push_back(lfo);
                motion::ModulationRoute route;
                route.id = 7002; route.modulator = lfo.id; route.target = updated.tracks[0].clips[0].id; route.property = "slider.a"; route.amount = 0.5;
                updated.routes.push_back(route);
            });
            const auto& routed = document.project().tracks[0].clips[0];
            const auto plain = motion::LuaSliderBakes::planFor(*asset, routed, motion::Composition {});
            const auto driven = motion::LuaSliderBakes::planFor(*asset, routed, document.project());
            expect(plain.has_value() && driven.has_value() && plain->key != driven->key, "a route changes what the bake must contain");
            if (driven.has_value()) {
                // A square LFO swings the slider by the route's amount around its base.
                const auto& slider = driven->sliders.at("slider.a");
                expect(std::abs(slider.evaluate(0.1) - slider.evaluate(0.6)) > 0.5, "the routed LFO moves the slider");
            }
            document.edit("Deepen route", [](motion::Project& updated) { updated.routes[0].amount = 0.25; });
            const auto deeper = motion::LuaSliderBakes::planFor(*asset, document.project().tracks[0].clips[0], document.project());
            expect(deeper.has_value() && driven.has_value() && deeper->key != driven->key, "editing the route re-bakes");
            motion::Project reopened;
            expect(motion::Document::prepareLoad(document.save(), reopened).wasOk());
            const auto again = motion::LuaSliderBakes::planFor(*reopened.assets[0], reopened.tracks[0].clips[0], reopened);
            expect(again.has_value() && deeper.has_value() && again->key == deeper->key, "a saved routed bake still matches after loading");
            // Baked with its route, it saves and loads without baking again.
            bakes.update();
            for (int attempt = 0; attempt < 400; ++attempt) {
                const auto& current = document.project().tracks[0].clips[0].luaBake;
                if (current != nullptr && deeper.has_value() && current->key == deeper->key) { break; }
                juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
            }
            motion::Project withBake;
            expect(motion::Document::prepareLoad(document.save(), withBake).wasOk());
            expect(withBake.tracks[0].clips[0].luaBake != nullptr && deeper.has_value() && withBake.tracks[0].clips[0].luaBake->key == deeper->key, "a routed slider bake survives saving and loading");
            document.edit("Move clip", [](motion::Project& updated) { updated.tracks.change(0).clips[0].start = 1; });
            const auto moved = motion::LuaSliderBakes::planFor(*asset, document.project().tracks[0].clips[0], document.project());
            expect(moved.has_value() && deeper.has_value() && moved->key != deeper->key, "moving a routed clip re-bakes");
            expect(document.changeTempo(90).wasOk());
            const auto retimed = motion::LuaSliderBakes::planFor(*asset, document.project().tracks[0].clips[0], document.project());
            expect(retimed.has_value() && moved.has_value() && retimed->key != moved->key, "a tempo change re-bakes routed sliders");
        }
        beginTest("Music drives a slider as it drives anything else, and is heard again when it changes");
        {
            // Kicks at 1 and 2 seconds, in a song that starts half a second in.
            std::vector<float> samples(24000 * 3);
            motion::test::addKick(samples, .5);
            motion::test::addKick(samples, 1.5);
            const auto song = motion::test::songAsset(501, samples);
            const auto made = [&](motion::Modulation shape) {
                motion::Project music;
                music.duration = 4;
                music.assets = {asset, song};
                auto moving = motion::Document::makeClip(511, *asset, 0);
                moving.duration = 4;
                moving.properties["slider.a"] = motion::Curve(.1);
                motion::Track lua;
                lua.id = 510;
                lua.insert(moving, motion::Tempo(120));
                auto sounding = motion::test::trackOf(520, 521, *song, 3);
                sounding.clips[0].start = .5;
                music.tracks = {lua, sounding};
                shape.waveform = motion::ModulationWaveform::soundtrack;
                music.modulators.push_back({530, "Kick", shape});
                motion::ModulationRoute route;
                route.id = 531; route.modulator = 530; route.target = 511; route.property = "slider.a"; route.amount = .8;
                music.routes.push_back(route);
                return music;
            };
            const auto radius = [](const motion::Clip& drawn, double seconds) { const auto point = drawn.luaBake->source->sample(seconds, 0); return static_cast<double>(std::hypot(point.x, point.y)); };
            motion::Modulation hits;
            hits.follows = motion::MusicFollows::hits;
            hits.band = motion::ModulationBand::bass;
            hits.fall = .5;
            auto drawn = made(hits);
            expect(motion::LuaSliderBakes::bakeAll(drawn, nullptr).wasOk());
            const auto& moving = drawn.tracks[0].clips[0];
            expect(moving.luaBake != nullptr);
            if (moving.luaBake != nullptr) {
                expectWithinAbsoluteError(radius(moving, .75), .1, .01, "still before the first");
                expect(radius(moving, 1.05) > .5 && radius(moving, 2.05) > .5, "out at each kick, where the song is");
                expectWithinAbsoluteError(radius(moving, 1.85), .1, .01, "and back between them");
                expect(moving.luaBake->archive.isEmpty(), "heard again when it's opened, so not saved");
            }
            // It lands on the hit with a rise, and other shapes are baked anew.
            auto rising = hits;
            rising.rise = .4;
            auto early = made(rising);
            expect(motion::LuaSliderBakes::bakeAll(early, nullptr).wasOk());
            expect(radius(early.tracks[0].clips[0], .85) > .3 && early.tracks[0].clips[0].luaBake->key != moving.luaBake->key);
            motion::Modulation loud;
            auto level = made(loud);
            expect(motion::LuaSliderBakes::bakeAll(level, nullptr).wasOk());
            expect(radius(level.tracks[0].clips[0], 1.05) > radius(level.tracks[0].clips[0], .75) + .2, "its loudness too");
            // Another key once the song sounds different, the same while it doesn't.
            const auto keyOf = [](const motion::Project& project) {
                motion::LuaSliderBakes::Music heard(project);
                return motion::LuaSliderBakes::planFor(*project.assets[0], project.tracks[0].clips[0], project, &heard)->key;
            };
            auto later = drawn;
            later.tracks.change(1).clips[0].start = .75;
            auto quiet = drawn;
            quiet.tracks.change(1).clips[0].properties["gain"] = motion::Curve(-6);
            auto renamed = drawn;
            renamed.tracks.change(1).name = "Song, renamed";
            expect(keyOf(drawn) == moving.luaBake->key && keyOf(renamed) == keyOf(drawn) && keyOf(later) != keyOf(drawn) && keyOf(quiet) != keyOf(drawn));
            // Inside another composition placed a second in, it still moves with
            // the song as the song plays there.
            auto nested = made(hits);
            auto inner = std::make_shared<motion::CompositionDefinition>();
            inner->id = 540;
            inner->name = "Inner";
            inner->duration = 3;
            inner->tracks = {nested.tracks[0]};
            inner->modulators = nested.modulators;
            inner->routes = nested.routes;
            nested.modulators.clear();
            nested.routes.clear();
            nested.definitions.push_back(inner);
            motion::Clip placed;
            placed.id = 551;
            placed.composition = 540;
            placed.start = 1;
            placed.duration = 3;
            motion::Track holds;
            holds.id = 550;
            holds.clips.push_back(placed);
            nested.tracks = {holds, nested.tracks[1]};
            expect(motion::LuaSliderBakes::bakeAll(nested, nullptr).wasOk());
            const auto& within = nested.definitions[0]->tracks[0].clips[0];
            expect(within.luaBake != nullptr && radius(within, .05) > .5 && radius(within, 1.05) > .5 && radius(within, .85) < .15);
            // The app does the same behind the editor, and settles.
            juce::UndoManager musicUndo;
            motion::Document playing(musicUndo);
            playing.reset(made(hits));
            motion::LuaSliderBakes behind(playing);
            behind.update();
            for (int attempt = 0; attempt < 600 && behind.busy(); ++attempt) { juce::MessageManager::getInstance()->runDispatchLoopUntil(10); }
            const auto& shown = playing.project().tracks[0].clips[0];
            expect(shown.luaBake != nullptr && radius(shown, 1.05) > .5);
            behind.update();
            expect(!behind.busy(), "nothing has changed, so nothing bakes again");
        }

        beginTest("Replacing a Lua source with another kind removes its sliders");
        document.edit("Slider again", [&](motion::Project& updated) { updated.tracks.change(0).clips[0].properties["slider.b"].base = 0.5; });
        auto shape = std::make_shared<motion::Asset>();
        shape->id = asset->id; shape->name = "tri.obj"; shape->extension = ".obj";
        const juce::String obj("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
        shape->data.append(obj.toRawUTF8(), obj.getNumBytesAsUTF8());
        expect(motion::decodeAsset(*shape).wasOk());
        expect(document.replaceAsset(asset->id, shape).wasOk());
        expect(!document.project().tracks[0].clips[0].properties.contains("slider.b"));
        motion::Project reloaded;
        expect(motion::Document::prepareLoad(document.save(), reloaded).wasOk(), "the project still loads");

        beginTest("Replacing a generator from inside a composition updates the main timeline's clips too");
        {
            juce::UndoManager nestedUndo;
            motion::Document nested(nestedUndo);
            auto generator = std::make_shared<motion::Asset>();
            generator->id = 7; generator->name = "Rectangle"; generator->extension = ".generator";
            generator->data.append("rectangle", 9);
            expect(motion::decodeAsset(*generator).wasOk());
            motion::Project project;
            project.assets.push_back(generator);
            auto definition = std::make_shared<motion::CompositionDefinition>();
            definition->id = 100; definition->name = "Nested";
            project.definitions.push_back(definition);
            motion::Track track; track.id = 10;
            expect(track.insert(motion::Document::makeClip(11, *generator, 0), project.tempo()));
            project.tracks.push_back(track);
            nested.reset(project);
            expect(nested.project().tracks[0].clips[0].properties.contains("generator.width"), "a generator's clip has its parameters");
            expect(nested.enterComposition(100).wasOk());
            auto shape = std::make_shared<motion::Asset>();
            shape->id = 7; shape->name = "tri.obj"; shape->extension = ".obj";
            const juce::String triangle("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
            shape->data.append(triangle.toRawUTF8(), triangle.getNumBytesAsUTF8());
            expect(motion::decodeAsset(*shape).wasOk());
            expect(nested.replaceAsset(7, shape).wasOk());
            const auto& main = nested.mainProject().tracks[0].clips[0];
            expect(!main.properties.contains("generator.width"), "the main timeline's clip loses the generator's parameters");
            expect(main.properties.contains("position.x"), "and keeps its own");
            motion::Project reloaded;
            expect(motion::Document::prepareLoad(nested.save(), reloaded).wasOk(), "the project still loads");
        }

        beginTest("Text animations share settled frames and refuse over-long timing");
        {
            auto text = std::make_shared<motion::Asset>();
            text->id = 900; text->name = "hi.txt"; text->extension = ".txt";
            const juce::String hello("HELLO");
            text->data.append(hello.toRawUTF8(), hello.getNumBytesAsUTF8());
            text->textSettings.animation = motion::TextSettings::Animation::rise;
            text->textSettings.characterDelay = 0.1; text->textSettings.characterDuration = 0.2; text->textSettings.hold = 1;
            expect(motion::decodeAsset(*text).wasOk());
            const auto& source = *text->source;
            expectEquals(static_cast<int>(source.frameCount()), 96); // (0.4 + 0.2 + 1) s at 60 fps
            expect(source.drawingAt(40) == source.drawingAt(47), "hold frames share one drawing");
            expect(source.drawingAt(0) != source.drawingAt(10));
            text->textSettings.hold = 30; text->textSettings.characterDelay = 30;
            expect(motion::decodeAsset(*text).failed(), "over 60 seconds is refused, not truncated");
        }
    }
};

static MotionLuaSlidersTest motionLuaSlidersTest;
