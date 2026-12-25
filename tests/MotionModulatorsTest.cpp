#include <JuceHeader.h>
#include "../Source/motion/model/Document.h"
#include "../Source/motion/import/SourceDecoding.h"
#include "../Source/motion/model/PropertyTarget.h"
#include "../Source/motion/render/CompositionRenderer.h"

class MotionModulatorsTest : public juce::UnitTest {
public:
    MotionModulatorsTest() : juce::UnitTest("Motion shared modulators and links", "Motion") {}

    struct Fixture {
        juce::UndoManager undo;
        motion::Document document{undo};
        motion::Id first = 0, second = 0;
        void initialise() {
            auto asset = std::make_shared<motion::Asset>();
            asset->id = document.newId(); asset->name = "triangle.obj"; asset->extension = ".obj";
            const juce::String obj("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
            asset->data.append(obj.toRawUTF8(), obj.getNumBytesAsUTF8());
            motion::decodeAsset(*asset);
            auto a = motion::Document::makeClip(document.newId(), *asset, 0);
            a.duration = 8;
            a.properties["position.x"].setKey({0, 0, motion::Interpolation::linear});
            a.properties["position.x"].setKey({4, 2, motion::Interpolation::linear});
            auto b = motion::Document::makeClip(document.newId(), *asset, 2);
            b.duration = 6;
            b.offset = 1;
            first = a.id; second = b.id;
            motion::Track one, two;
            one.id = document.newId(); one.name = "One"; one.insert(a, motion::Tempo(120));
            two.id = document.newId(); two.name = "Two"; two.insert(b, motion::Tempo(120));
            motion::Project project;
            project.duration = 10; project.bpm = 120; project.assets = {asset}; project.tracks = {one, two};
            document.reset(std::move(project));
        }
        const motion::PreparedClip* prepared(const motion::PreparedComposition& composition, motion::Id id) const {
            for (const auto& clip : composition.clips) { if (clip.id == id) { return &clip; } }
            return nullptr;
        }
    };

    void runTest() override {
        beginTest("One oscillator drives several properties on one project clock");
        {
            Fixture f; f.initialise();
            motion::Modulator lfo;
            lfo.name = "Wobble";
            lfo.shape.waveform = motion::ModulationWaveform::saw;
            lfo.shape.rateHz = 0.5;
            motion::Id lfoId = 0, route = 0;
            expect(f.document.addModulator(lfo, lfoId).wasOk());
            expect(f.document.addRoute({0, lfoId, f.first, "position.y", 2, motion::ModulationMode::add}, route).wasOk());
            expect(f.document.addRoute({0, lfoId, f.second, "position.y", -1, motion::ModulationMode::add}, route).wasOk());
            motion::PreparedComposition composition(f.document.project(), 48000, nullptr, motion::CompositionPurpose::editorGeometry);
            expect(composition.preparationError.isEmpty());
            const auto* a = f.prepared(composition, f.first);
            const auto* b = f.prepared(composition, f.second);
            expect(a != nullptr && b != nullptr);
            // At project time 3 s the saw is 2 * (1.5 mod 1) - 1 = 0.
            // Clip b starts at 2 s with offset 1, so its local time is 2.
            expectWithinAbsoluteError(a->curves[1].evaluate(a->localTime(3.0)), 0.0, 1.0e-9);
            expectWithinAbsoluteError(a->curves[1].evaluate(a->localTime(3.5)), 2 * (2 * 0.75 - 1), 1.0e-9);
            expectWithinAbsoluteError(b->curves[1].evaluate(b->localTime(3.5)), -(2 * 0.75 - 1), 1.0e-9);
            expect(f.document.removeModulator(lfoId).wasOk());
            expect(f.document.project().routes.empty());
        }
        beginTest("Links replace keys with a scaled, delayed copy of another property");
        {
            Fixture f; f.initialise();
            expect(f.document.setLink(f.second, "position.y", motion::PropertyLink {f.first, "position.x", 2, 1, 0.5}).wasOk());
            motion::PreparedComposition composition(f.document.project(), 48000, nullptr, motion::CompositionPurpose::editorGeometry);
            const auto* b = f.prepared(composition, f.second);
            // At project 3 s the source is read at 2.5 s: x = 1.25, so y = 3.5.
            expectWithinAbsoluteError(b->curves[1].evaluate(b->localTime(3.0)), 3.5, 1.0e-9);
            expect(f.document.setLink(f.first, "position.x", motion::PropertyLink {f.second, "position.y", 1, 0, 0}).failed());
            expect(f.document.setLink(f.second, "position.y", std::nullopt).wasOk());
            expect(!f.document.project().tracks[1].clips[0].properties.at("position.y").link.has_value());
        }
        beginTest("Modulators, routes and links survive save and reload");
        {
            Fixture f; f.initialise();
            motion::Modulator random;
            random.name = "Drift";
            random.shape.waveform = motion::ModulationWaveform::noiseSmooth;
            random.shape.tempoSync = true;
            random.shape.beatsPerCycle = 3;
            random.shape.seed = 77;
            motion::Id id = 0, route = 0;
            expect(f.document.addModulator(random, id).wasOk());
            expect(f.document.addRoute({0, id, f.first, "rotation.z", 45.5, motion::ModulationMode::multiply}, route).wasOk());
            expect(f.document.setLink(f.second, "colour.hue", motion::PropertyLink {f.first, "position.x", 0.25, 0.1, -0.2}).wasOk());
            const auto xml = f.document.save();
            motion::Project loaded;
            const auto result = motion::Document::prepareLoad(xml, loaded);
            expect(result.wasOk(), result.getErrorMessage());
            expect(loaded.modulators == f.document.project().modulators);
            expect(loaded.routes == f.document.project().routes);
            const auto* link = motion::findPropertyCurve(loaded, f.second, "colour.hue");
            expect(link != nullptr && link->link == f.document.project().tracks[1].clips[0].properties.at("colour.hue").link);
        }
        beginTest("A soundtrack modulator's band survives save and reload, and All is the default");
        {
            Fixture f; f.initialise();
            motion::Modulator kick, whole;
            kick.name = "Kick";
            kick.shape.waveform = motion::ModulationWaveform::soundtrack;
            kick.shape.band = motion::ModulationBand::bass;
            whole.name = "Whole";
            whole.shape.waveform = motion::ModulationWaveform::soundtrack;
            motion::Id first = 0, second = 0;
            expect(f.document.addModulator(kick, first).wasOk());
            expect(f.document.addModulator(whole, second).wasOk());
            const auto xml = f.document.save();
            motion::Project loaded;
            const auto result = motion::Document::prepareLoad(xml, loaded);
            expect(result.wasOk(), result.getErrorMessage());
            expect(loaded.modulators == f.document.project().modulators);
            expect(loaded.modulators.size() == 2 && loaded.modulators[0].shape.band == motion::ModulationBand::bass && loaded.modulators[1].shape.band == motion::ModulationBand::all);
            // All, the default, isn't written, so files without bands read as before.
            const auto text = xml.toString();
            expect(text.contains("band=\"1\"") && !text.contains("band=\"0\""));
            auto invalid = kick;
            invalid.shape.band = static_cast<motion::ModulationBand>(9);
            expect(!invalid.valid());
        }
        beginTest("Deleting a clip prunes the routes and links that referred to it");
        {
            Fixture f; f.initialise();
            motion::Modulator lfo;
            motion::Id id = 0, route = 0;
            expect(f.document.addModulator(lfo, id).wasOk());
            expect(f.document.addRoute({0, id, f.first, "position.y", 1, motion::ModulationMode::add}, route).wasOk());
            expect(f.document.setLink(f.second, "position.y", motion::PropertyLink {f.first, "position.x", 1, 0, 0}).wasOk());
            expect(f.document.removeClips({f.first}).wasOk());
            expect(f.document.project().routes.empty());
            expect(!f.document.project().tracks[1].clips[0].properties.at("position.y").link.has_value());
            motion::Project loaded;
            expect(motion::Document::prepareLoad(f.document.save(), loaded).wasOk());
            expect(f.undo.undo());
            expectEquals(static_cast<int>(f.document.project().routes.size()), 1);
        }
        beginTest("Duplicates keep routes; compositions take their clips' routes and modulators");
        {
            Fixture f; f.initialise();
            motion::Modulator lfo;
            motion::Id id = 0, route = 0;
            expect(f.document.addModulator(lfo, id).wasOk());
            expect(f.document.addRoute({0, id, f.first, "position.y", 1, motion::ModulationMode::add}, route).wasOk());
            std::vector<motion::Id> duplicates;
            expect(f.document.duplicateClips({f.first}, duplicates).wasOk());
            expectEquals(static_cast<int>(f.document.project().routes.size()), 2);
            expect(f.document.project().routes[1].target == duplicates[0] && f.document.project().routes[1].modulator == id);
            motion::Id instance = 0;
            expect(f.document.createComposition({f.first}, "Moved", instance).wasOk());
            const auto& project = f.document.project();
            expectEquals(static_cast<int>(project.routes.size()), 1);
            expect(project.routes[0].target == duplicates[0]);
            const auto& definition = *project.definitions.back();
            expectEquals(static_cast<int>(definition.modulators.size()), 1);
            expectEquals(static_cast<int>(definition.routes.size()), 1);
            expect(definition.modulators[0].id != id && definition.routes[0].modulator == definition.modulators[0].id && definition.routes[0].target == f.first);
            motion::Project loaded;
            const auto result = motion::Document::prepareLoad(f.document.save(), loaded);
            expect(result.wasOk(), result.getErrorMessage());
            motion::Id unique = 0;
            expect(f.document.makeCompositionUnique(instance, unique).wasOk());
            const auto& fork = *f.document.project().definitions.back();
            expectEquals(static_cast<int>(fork.routes.size()), 1);
            expect(fork.routes[0].target != f.first && fork.routes[0].modulator == fork.modulators[0].id);
            expect(motion::findPropertyCurve(fork, fork.routes[0].target, "position.y") != nullptr);
        }
        beginTest("A Music modulator listens to one track by itself, muted or not, and to everything once it's gone");
        {
            Fixture f; f.initialise();
            // Drums from 1 to 2 s, then a voice from 3 to 4 s.
            motion::Id drums = 0, voice = 0, id = 0, route = 0;
            f.document.edit("Add sounds", [&](motion::Project& project) {
                for (const auto& [name, at, track] : {std::tuple {"Drums", 1.0, &drums}, std::tuple {"Voice", 3.0, &voice}}) {
                    auto sound = std::make_shared<motion::Asset>();
                    sound->id = f.document.newId(); sound->name = name; sound->extension = ".wav";
                    std::vector<float> samples(10 * 24000);
                    for (auto index = static_cast<std::size_t>(at * 24000); index < static_cast<std::size_t>((at + 1) * 24000); ++index) { samples[index] = .5f * static_cast<float>(std::sin(static_cast<double>(index) * .06)); }
                    const std::array<std::span<const float>, 1> channels {samples};
                    sound->audio = motion::PreparedAudio::fromPlanar(24000, channels).audio;
                    motion::Track heard;
                    heard.id = f.document.newId(); heard.name = name; heard.kind = motion::TrackKind::audio;
                    heard.clips.push_back(motion::Document::makeClip(f.document.newId(), *sound, 0, 10));
                    *track = heard.id;
                    project.assets.push_back(sound);
                    project.tracks.push_back(heard);
                }
            });
            motion::Modulator music;
            music.name = "Music";
            music.shape.waveform = motion::ModulationWaveform::soundtrack;
            expect(f.document.addModulator(music, id).wasOk());
            expect(f.document.addRoute({0, id, f.first, "position.y", 1, motion::ModulationMode::add}, route).wasOk());
            // How far it is moved in the middle of the drums, and of the voice.
            const auto moved = [&](const motion::Project& project) {
                const motion::PreparedComposition composition(project, 48000);
                const auto* clip = f.prepared(composition, f.first);
                return clip == nullptr ? std::pair(-1.0, -1.0) : std::pair(clip->curves[1].evaluate(clip->localTime(1.5)), clip->curves[1].evaluate(clip->localTime(3.5)));
            };
            const auto listen = [&](motion::Id track) { f.document.edit("Listen", [track](motion::Project& project) { project.modulators[0].shape.track = track; }); };
            const auto check = [&](bool onDrums, bool onVoice, const juce::String& what) {
                const auto [first, second] = moved(f.document.project());
                expect((first > .5) == onDrums && (second > .5) == onVoice, what + ": " + juce::String(first) + ", " + juce::String(second));
            };
            check(true, true, "everything");
            listen(drums);
            check(true, false, "the drums");
            listen(voice);
            check(false, true, "the voice");
            f.document.edit("Mute", [](motion::Project& project) { project.tracks.changeEach([](const auto& track) { return track.name == "Voice"; }, [](auto& track) { track.muted = true; }); });
            check(false, true, "the voice, muted");
            listen(0);
            check(true, false, "everything that isn't muted");
            f.document.edit("Solo", [](motion::Project& project) { project.tracks.changeEach([](const auto& track) { return track.name == "Drums" || track.name == "One"; }, [](auto& track) { track.solo = true; }); });
            listen(voice);
            check(false, true, "the voice, with the drums soloed");

            const auto tracks = motion::audioTracks(f.document.project());
            expect(tracks == std::vector<std::pair<motion::Id, std::string>> {{drums, "Drums"}, {voice, "Voice"}});
            motion::Project opened;
            expect(motion::Document::prepareLoad(f.document.save(), opened).wasOk() && opened.modulators == f.document.project().modulators && opened.modulators[0].shape.track == voice);

            // Gone, it hears everything; undone, the track is back and so is this.
            f.document.edit("Delete track", [voice](motion::Project& project) { project.tracks.eraseIf([voice](const auto& track) { return track.id == voice; }); });
            expect(f.document.project().modulators[0].shape.track == 0);
            check(true, false, "everything left");
            expect(f.undo.undo() && f.document.project().modulators[0].shape.track == voice);
            // One saved with a track that isn't there.
            auto xml = f.document.save();
            xml.getChildByName("modulator")->setAttribute("track", "987654");
            expect(motion::Document::prepareLoad(xml, opened).wasOk() && opened.modulators[0].shape.track == 0);

            // Moved inside a composition, the track is still the one it hears.
            motion::Id sound = 0, instance = 0;
            for (const auto& track : f.document.project().tracks) { if (track.id == voice) { sound = track.clips[0].id; } }
            f.document.edit("No solo", [](motion::Project& project) { project.tracks.changeEach([](const auto& track) { return track.solo || track.muted; }, [](auto& track) { track.solo = track.muted = false; }); });
            const auto made = f.document.createComposition({sound}, "Words", instance);
            expect(made.wasOk(), made.getErrorMessage());
            const auto inside = motion::audioTracks(f.document.project());
            expect(inside.size() == 2 && inside[1].second == "Words: Voice" && f.document.project().modulators[0].shape.track == inside[1].first);
            check(false, true, "the voice, in a composition");
        }
        beginTest("Audio properties refuse routes and links; duplicates keep internal links");
        {
            Fixture f; f.initialise();
            motion::Id id = 0, route = 0;
            motion::Modulator lfo;
            expect(f.document.addModulator(lfo, id).wasOk());
            f.document.edit("Self link", [&](motion::Project& project) {
                project.tracks.change(0).clips[0].properties["position.y"].link = motion::PropertyLink {f.first, "position.x", 1, 0, 0};
            });
            std::vector<motion::Id> duplicates;
            expect(f.document.duplicateClips({f.first}, duplicates).wasOk());
            const auto* copied = motion::findPropertyCurve(f.document.project(), duplicates[0], "position.y");
            expect(copied != nullptr && copied->link.has_value() && copied->link->source == duplicates[0], "the copy follows its own X");
            motion::Id created = 0;
            expect(f.document.addRoutedModulator(lfo, {0, 0, f.second, "position.y", 1, motion::ModulationMode::add}, created).wasOk());
            expectEquals(static_cast<int>(f.document.project().modulators.size()), 2);
            expect(f.undo.getUndoDescription() == "Route new modulator");
            expect(f.document.addRoutedModulator(lfo, {0, 0, 424242, "position.y", 1, motion::ModulationMode::add}, created).failed());
            expectEquals(static_cast<int>(f.document.project().modulators.size()), 2);
            juce::ignoreUnused(route);
        }
        beginTest("Loading rejects cyclic links and dangling routes");
        {
            Fixture f; f.initialise();
            auto xml = f.document.save();
            auto* clip = xml.getChildByName("track")->getChildByName("clip");
            for (auto* property : clip->getChildWithTagNameIterator("property")) {
                if (property->getStringAttribute("name") == "position.x") {
                    auto* link = property->createNewChildElement("link");
                    link->setAttribute("source", juce::String(f.first));
                    link->setAttribute("property", "position.x");
                }
            }
            motion::Project loaded;
            motion::LoadNotes notes;
            expect(motion::Document::prepareLoad(xml, loaded, nullptr, &notes).wasOk() && !notes.empty(), "a link in a loop is left out");
            auto dangling = f.document.save();
            auto* route = dangling.createNewChildElement("route");
            route->setAttribute("id", "9999"); route->setAttribute("modulator", "9998");
            route->setAttribute("target", juce::String(f.first)); route->setAttribute("property", "position.x");
            route->setAttribute("amount", "1"); route->setAttribute("mode", 0);
            motion::LoadNotes danglingNotes;
            expect(motion::Document::prepareLoad(dangling, loaded, nullptr, &danglingNotes).wasOk() && !danglingNotes.empty(), "a route from a missing modulator is left out");
            expect(std::none_of(loaded.routes.begin(), loaded.routes.end(), [](const auto& each) { return each.id == 9999; }));
        }
    }
};

static MotionModulatorsTest motionModulatorsTest;
