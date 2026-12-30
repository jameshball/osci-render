#include <JuceHeader.h>
#include "../Source/motion/model/Document.h"
#include "../Source/motion/ui/PropertyEditing.h"

// One way to edit a property, for Properties' rows, effects' parameters and
// search alike: where an edit lands, one undo step a gesture, and what shows.
class MotionPropertyEditingTest : public juce::UnitTest {
public:
    MotionPropertyEditingTest() : juce::UnitTest("Motion property editing", "Motion") {}

    struct Fixture {
        static constexpr motion::Id clip = 20, effect = 30;
        juce::UndoManager undo;
        motion::Document document {undo};
        double playhead = 0;
        std::optional<double> selected;
        std::vector<double> seeks;
        motion::ui::PropertyEditing editing {document, [this] { return playhead; }, [this](double time) { seeks.push_back(time); }};

        Fixture() {
            motion::Project project;
            project.duration = 10;
            project.frameRate = 10;
            auto asset = std::make_shared<motion::Asset>();
            asset->id = 1;
            asset->name = "Square.svg";
            asset->extension = ".svg";
            project.assets.push_back(asset);
            motion::Track track;
            track.id = 10;
            auto made = motion::Document::makeClip(clip, *asset, 0);
            made.duration = 8;
            made.properties["position.x"].setKey({1, -1});
            made.properties["position.x"].setKey({3, 1});
            made.effects.push_back(motion::makeEffect(effect, *motion::effectDefinition("bulge")));
            track.insert(made, project.tempo());
            project.tracks.push_back(track);
            motion::Modulator lfo;
            lfo.id = 40;
            project.modulators.push_back(lfo);
            project.routes.push_back({41, 40, effect, "strength", .5, motion::ModulationMode::add});
            document.reset(project);
            editing.selectedKeyTime = [this](motion::Id) { return selected; };
        }
        const motion::Curve& curve(motion::Id id, const std::string& property) const { return *motion::findPropertyCurve(document.project(), id, property); }
    };

    void runTest() override {
        beginTest("Edits land on the playhead's frame, or on a selected key");
        {
            Fixture f;
            f.playhead = 2.04;
            const auto target = motion::findPropertyTarget(f.document.project(), Fixture::clip);
            expectWithinAbsoluteError(f.editing.editTime(*target), 2.0, 1.0e-9, "the playhead's nearest frame");
            f.selected = 3.0;
            expectWithinAbsoluteError(f.editing.editTime(*target), 3.0, 1.0e-9, "a selected key's time wins");
            f.editing.commit(Fixture::clip, {{"position.x", .5}}, "Change Position X");
            expect(f.curve(Fixture::clip, "position.x").hasKeyAt(3.0) && std::abs(f.curve(Fixture::clip, "position.x").evaluateBase(3.0) - .5) < 1.0e-9, "the selected key takes the value");
        }

        beginTest("A drag is one named undo step; returned to its start, none");
        {
            Fixture f;
            f.editing.begin(Fixture::effect, "strength");
            for (const auto value : {.2, .3, .4}) { f.editing.preview({{"strength", value}}); }
            expectWithinAbsoluteError(f.curve(Fixture::effect, "strength").base, .4, 1.0e-9, "shown as it moves");
            f.editing.end("Change Strength");
            expect(f.undo.getUndoDescription() == "Change Strength");
            f.undo.undo();
            expect(!f.undo.canUndo(), "one step for the whole drag");

            const auto initial = f.curve(Fixture::effect, "strength").base;
            f.editing.begin(Fixture::effect, "strength");
            f.editing.preview({{"strength", .9}});
            f.editing.preview({{"strength", initial}});
            f.editing.end("Change Strength");
            expect(!f.undo.canUndo(), "a drag back where it began records nothing");
        }

        beginTest("A cancelled drag puts the value back and records nothing");
        {
            Fixture f;
            const auto initial = f.curve(Fixture::effect, "strength").base;
            f.editing.begin(Fixture::effect, "strength");
            f.editing.preview({{"strength", .9}});
            f.editing.cancel();
            expectWithinAbsoluteError(f.curve(Fixture::effect, "strength").base, initial, 1.0e-9);
            expect(!f.undo.canUndo());
        }

        beginTest("Typed values take the field's unit; the same value again records nothing");
        {
            Fixture f;
            expect(f.editing.type(Fixture::clip, "opacity", "50%"), "a percentage with its sign");
            expectWithinAbsoluteError(f.curve(Fixture::clip, "opacity").base, 50.0, 1.0e-9);
            expect(f.undo.getUndoDescription() == "Change Opacity");
            f.undo.clearUndoHistory();
            expect(f.editing.type(Fixture::clip, "opacity", "50"));
            expect(!f.undo.canUndo(), "no step for an unchanged value");
            expect(!f.editing.type(Fixture::clip, "opacity", "half"), "not a value it takes");
            expect(f.editing.text(Fixture::clip, "opacity") == "50%");
            expect(f.editing.reading(Fixture::clip, "opacity", "250") == "100%", "clamped as the field clamps");
        }

        beginTest("A comma types a decimal point, unless it could part thousands");
        {
            const auto reads = [this](const char* text, double expected) {
                const auto value = motion::ui::parseNumber(text, "s");
                expect(value.has_value() && std::abs(*value - expected) < 1.0e-12, text);
            };
            reads("8,5", 8.5);
            reads("-0,25", -.25);
            reads("8,5 s", 8.5);
            reads(",5", .5);
            reads("0,500", .5);
            reads("1500,25", 1500.25);
            for (const auto* text : {"1,500", "-1,500", "23,976", "1,2,3", "1.500,5", "1,500.5", ","}) { expect(!motion::ui::parseNumber(text).has_value(), text); }
            expect(motion::DecimalComma::help("-1,500") == "Type -1500 or -1.5" && motion::DecimalComma::help("1,250 Hz") == "Type 1250 or 1.25");
            expect(motion::DecimalComma::help("1,2,3").empty() && motion::DecimalComma::help("abc").empty());
        }
        beginTest("Keys toggle at the edit time, named for one key or several");
        {
            Fixture f;
            f.playhead = 1;
            auto state = f.editing.state(Fixture::clip, {"position.x"});
            expect(state.key == motion::ui::KeyframeButton::State::keyed && !state.earlier && state.later);
            f.editing.toggleKeys(Fixture::clip, {"position.x"}, "position x");
            expect(f.undo.getUndoDescription() == "Remove position x key");
            expect(!f.curve(Fixture::clip, "position.x").hasKeyAt(1));
            f.editing.toggleKeys(Fixture::clip, {"position.x", "position.y"}, "position");
            expect(f.undo.getUndoDescription() == "Key position");
            f.editing.toggleKeys(Fixture::clip, {"position.x", "position.y"}, "position");
            expect(f.undo.getUndoDescription() == "Remove position keys");
        }

        beginTest("A row with anything animated keys together, as the Scene keys a drag");
        {
            Fixture f;
            // position.x has keys at 1 and 3; y and z have a value, no keys.
            f.playhead = 1;
            expect(f.editing.type(Fixture::clip, "position.y", ".1") && f.editing.type(Fixture::clip, "position.z", ".2"), "without a row, each value its own");
            expect(!f.curve(Fixture::clip, "position.y").animated());
            f.editing.rowOf = [](const std::string& property) {
                return property.starts_with("position.") ? std::vector<std::string> {"position.x", "position.y", "position.z"} : std::vector<std::string> {property};
            };
            f.playhead = 2;
            expect(f.editing.type(Fixture::clip, "position.y", ".25"), "a still value in an animated row");
            const auto keyedTogether = f.curve(Fixture::clip, "position.x").hasKeyAt(2) && f.curve(Fixture::clip, "position.y").hasKeyAt(2) && f.curve(Fixture::clip, "position.z").hasKeyAt(2);
            expect(keyedTogether, "keys the whole row");
            expect(f.editing.state(Fixture::clip, {"position.x", "position.y", "position.z"}).key == motion::ui::KeyframeButton::State::keyed, "the diamond full");
            expectWithinAbsoluteError(f.curve(Fixture::clip, "position.y").evaluateBase(2), .25, 1.0e-9, "at the value typed");
            expectWithinAbsoluteError(f.curve(Fixture::clip, "position.z").evaluateBase(2), .2, 1.0e-9, "the rest at the values they had");
            f.undo.undo();
            expect(!f.curve(Fixture::clip, "position.z").hasKeyAt(2) && !f.curve(Fixture::clip, "position.y").animated(), "one undo step for all of it");
            expect(f.editing.type(Fixture::clip, "opacity", "40%"));
            expect(!f.curve(Fixture::clip, "opacity").animated() && !f.curve(Fixture::clip, "position.z").hasKeyAt(2), "a still row keys nothing");
        }

        beginTest("Trimming to a shorter duration cuts what runs past, in one step, unless a track is locked");
        {
            Fixture f;
            const auto clipEnd = [&f] {
                const auto& project = f.document.project();
                const auto& clip = project.tracks[0].clips.front();
                return clip.timing(project.tempo()).end();
            };
            f.document.edit("Lock", [](motion::Project& project) { project.tracks.change(0).locked = true; });
            expect(f.document.trimTo(4, "Trim to 4s").failed() && std::abs(clipEnd() - 8) < 1.0e-9, "a locked track refuses it");
            f.document.edit("Unlock", [](motion::Project& project) { project.tracks.change(0).locked = false; });
            expect(f.document.trimTo(4, "Trim to 4s").wasOk());
            expect(std::abs(clipEnd() - 4) < 1.0e-9 && std::abs(f.document.project().duration - 4) < 1.0e-9, "cut at the end, the composition that long");
            expect(f.undo.getUndoDescription() == "Trim to 4s");
            f.undo.undo();
            expect(std::abs(clipEnd() - 8) < 1.0e-9 && std::abs(f.document.project().duration - 10) < 1.0e-9, "one step");
            f.document.edit("Move", [](motion::Project& project) {
                auto& clip = project.tracks.change(0).clips.front();
                auto timing = clip.timing(project.tempo());
                timing.moveTo(5);
                clip.setTiming(timing, project.tempo());
            });
            expect(f.document.trimTo(4, "Trim to 4s").wasOk() && f.document.project().tracks[0].clips.empty(), "a clip starting after the end goes");
        }

        beginTest("A shorter composition trims the clips that filled it, and only those, without asking");
        {
            Fixture f;
            expect(!f.document.onlyFillingClipsPast(4), "a clip ending short of the end runs past on its own");
            expect(f.document.onlyFillingClipsPast(9), "nothing runs past");
            f.document.edit("Fill", [](motion::Project& project) {
                auto& clip = project.tracks.change(0).clips.front();
                auto timing = clip.timing(project.tempo());
                timing.setDuration(project.duration - timing.start);
                clip.setTiming(timing, project.tempo());
            });
            expect(f.document.onlyFillingClipsPast(4), "one that ran to the end filled it");
            f.document.edit("Lock", [](motion::Project& project) { project.tracks.change(0).locked = true; });
            expect(!f.document.onlyFillingClipsPast(4), "not on a locked track");
            f.document.edit("Unlock", [](motion::Project& project) { project.tracks.change(0).locked = false; });
            const auto start = f.document.project().tracks[0].clips.front().timing(f.document.project().tempo()).start;
            expect(!f.document.onlyFillingClipsPast(start), "not one that would go entirely");
        }

        beginTest("The end of the composition stops at its last clip, and takes one that fills it along");
        {
            Fixture f;
            auto project = f.document.project();
            const auto last = project.tracks[0].clips.front().timing(project.tempo());
            expect(std::abs(motion::Document::soonestEnd(project) - last.end()) < 1.0e-9, "the clip's end");
            auto fills = last;
            fills.setDuration(project.duration - fills.start);
            project.tracks.change(0).clips.front().setTiming(fills, project.tempo());
            const auto soonest = motion::Document::soonestEnd(project);
            expect(std::abs(soonest - fills.start - 1.0 / project.frameRate) < 1.0e-9, "a frame of the one that fills it");
            expect(motion::Document::endAt(project, soonest).wasOk() && project.tracks[0].clips.size() == 1, "which stays");
            project = f.document.project();
            project.tracks.change(0).clips.front().setTiming(fills, project.tempo());
            project.tracks.change(0).locked = true;
            expect(std::abs(motion::Document::soonestEnd(project) - project.duration) < 1.0e-9, "not from a locked track");
        }

        beginTest("A longer composition takes still clips that ran to its end along, and nothing else, in one step");
        {
            // Each clip on a track of its own, from 2 s to the end at 10 s unless `last` says otherwise.
            struct Filled {
                juce::UndoManager undo;
                motion::Document document {undo};
                motion::Project project;
                motion::Id next = 100;
                Filled() {
                    project.duration = 10;
                    addSource(1, ".svg", 1);
                    addSource(2, ".mp4", 30);
                    addSource(3, ".gif", 4);
                    addSource(4, motion::timedtext::extension, 1);
                    addSource(5, ".svg", 1, true);
                    addSource(7, ".lua", 1);
                    addGenerator(8, "pointLight");
                    addGenerator(9, "particles");
                    auto song = std::make_shared<motion::Asset>();
                    song->id = 6;
                    song->extension = ".wav";
                    song->audio = motion::PreparedAudio::create(8000, 1, 80000, [](float* const* channels, std::size_t, std::size_t, std::size_t frames) {
                        std::fill_n(channels[0], frames, 0.0f);
                        return true;
                    }).audio;
                    project.assets.push_back(song);
                }
                static std::shared_ptr<const motion::PreparedSource> drawings(int count) {
                    std::vector<std::shared_ptr<const motion::PreparedDrawing>> frames;
                    for (int frame = 0; frame < count; ++frame) {
                        std::vector<std::unique_ptr<osci::Shape>> lines;
                        lines.push_back(std::make_unique<osci::Line>(-.5, 0, .5, 0));
                        frames.push_back(std::make_shared<motion::PreparedDrawing>(std::move(lines)));
                    }
                    return std::make_shared<motion::PreparedSource>(std::move(frames), 30.0);
                }
                void addSource(motion::Id id, const juce::String& extension, int frames, bool live = false) {
                    auto asset = std::make_shared<motion::Asset>();
                    asset->id = id;
                    asset->extension = extension;
                    asset->source = drawings(frames);
                    if (live) { asset->liveIdentity = std::make_shared<const motion::LiveSourceIdentity>(); }
                    project.assets.push_back(asset);
                }
                void addGenerator(motion::Id id, const juce::String& kind) {
                    auto asset = std::make_shared<motion::Asset>();
                    asset->id = id;
                    asset->extension = juce::String(motion::generatorExtension.data(), motion::generatorExtension.size());
                    asset->data.append(kind.toRawUTF8(), kind.getNumBytesAsUTF8());
                    asset->source = drawings(1);
                    project.assets.push_back(asset);
                }
                motion::Id add(motion::Id asset, double last = 10, const std::function<void(motion::Clip&)>& change = {}, motion::TrackKind kind = motion::TrackKind::visual) {
                    motion::Track track;
                    track.id = next++;
                    track.kind = kind;
                    motion::Clip clip;
                    clip.id = next++;
                    clip.asset = asset;
                    clip.start = 2;
                    clip.duration = last - 2;
                    clip.properties = kind == motion::TrackKind::audio ? motion::defaultProperties(motion::audioPropertySpecs) : motion::defaultProperties(motion::objectPropertySpecs);
                    if (change) { change(clip); }
                    track.clips.push_back(clip);
                    project.tracks.push_back(track);
                    return clip.id;
                }
                double end(motion::Id id) const { return motion::findClip(document.project(), id)->timing(document.project().tempo()).end(); }
                bool endsAt(motion::Id id, double time) const { return std::abs(end(id) - time) < 1.0e-9; }
            };
            Filled f;
            const auto still = f.add(1), light = f.add(8), musical = f.add(1, 10, [&f](auto& clip) { clip.anchorToBeats(f.project.tempo()); });
            const auto comesIn = f.add(1, 10, [](auto& clip) { clip.fadeIn.length = 1; });
            const auto effect = f.add(1, 10, [](auto& clip) { clip.effects.push_back(motion::makeEffect(90, *motion::effectDefinition("bulge"))); });
            // Everything else stays: what falls short, moves, plays, or goes to nothing at its end.
            std::vector<std::pair<motion::Id, juce::String>> stay {
                {f.add(1, 10, [](auto& clip) { clip.properties["position.x"].setKey({1, 0}); }), "keyed"},
                {f.add(1, 10, [](auto& clip) { clip.effects.push_back(motion::makeEffect(91, *motion::effectDefinition("bulge"))); clip.effects.back().properties["strength"].setKey({1, 0}); }), "an effect keyed"},
                {f.add(1, 10, [](auto& clip) { clip.effects.push_back(motion::makeEffect(92, *motion::effectDefinition("bulge"))); }), "an effect driven"},
                {f.add(1, 10, [](auto& clip) { clip.effects.push_back(motion::makeEffect(93, *motion::effectDefinition("glitch"))); }), "a glitch"},
                {f.add(1, 10, [still](auto& clip) { clip.properties["position.x"].link = motion::PropertyLink {still, "position.y"}; }), "linked"},
                {f.add(1, 10, [](auto& clip) { clip.fadeOut.length = 1; }), "goes out at its end"},
                {f.add(2), "a video"}, {f.add(3), "an animated picture"}, {f.add(4), "lyrics"}, {f.add(5), "a live source"}, {f.add(7), "a script"}, {f.add(9), "particles"},
                {f.add(6, 10, {}, motion::TrackKind::audio), "a song"},
            };
            const auto short1 = f.add(1, 9.9);
            const auto locked = f.add(1);
            f.project.tracks.change(f.project.tracks.size() - 1).locked = true;
            motion::Modulator lfo;
            lfo.id = 95;
            f.project.modulators.push_back(lfo);
            f.project.routes.push_back({96, 95, 92, "strength", .5, motion::ModulationMode::add});
            motion::CompositionDefinition inside;
            inside.id = 97;
            inside.duration = 8;
            f.project.definitions.push_back(std::make_shared<const motion::CompositionDefinition>(inside));
            const auto nested = f.add(0, 10, [](auto& clip) { clip.composition = 97; });
            // Two that blend, both to the end: the second lasts, and the blend stays as it was.
            const auto second = f.add(1, 10, [](auto& clip) { clip.start = 8; clip.duration = 2; });
            auto first = f.project.tracks[f.project.tracks.size() - 1].clips.front();
            first.id = f.next++;
            first.start = 2;
            first.duration = 8;
            auto& blended = f.project.tracks.change(f.project.tracks.size() - 1).clips;
            blended.insert(blended.begin(), first);
            f.document.reset(f.project);
            const auto grown = [&](double to) {
                for (const auto id : {still, light, musical, comesIn, effect, second}) { expect(f.endsAt(id, to), "ends at " + juce::String(f.end(id))); }
                for (const auto& [id, what] : stay) { expect(f.endsAt(id, 10), what + " stays"); }
                expect(f.endsAt(short1, 9.9) && f.endsAt(locked, 10) && f.endsAt(nested, 10) && f.endsAt(first.id, 10), "short of the end, locked, another composition, and one blending into the next stay");
                expect(std::abs(f.document.project().duration - to) < 1.0e-9);
                expect(std::abs(motion::findClip(f.document.project(), still)->start - 2) < 1.0e-9, "from where it began");
            };
            // Typed in Properties.
            expect(f.document.trimTo(16, "Change composition duration").wasOk());
            grown(16);
            f.undo.undo();
            grown(10);
            expect(!f.undo.canUndo(), "one step");
            // Dragged on the timeline: out, further, and back, which leaves no trace of how far it went.
            motion::ui::PreviewGesture drag(f.document);
            drag.begin();
            for (const auto to : {14.0, 20.0, 12.0}) {
                auto candidate = drag.start();
                expect(motion::Document::endAt(candidate, to).wasOk());
                drag.show(std::move(candidate));
                grown(to);
            }
            drag.commit("Change composition duration");
            grown(12);
            f.undo.undo();
            grown(10);
            expect(!f.undo.canUndo(), "one step for the drag");
            // Shorter again takes them back with it.
            expect(f.document.trimTo(16, "Longer").wasOk() && f.document.trimTo(12, "Shorter").wasOk());
            grown(12);
        }

        beginTest("Stepping between keys skips the one at the edit time");
        {
            Fixture f;
            f.playhead = 1;
            f.editing.jump(Fixture::clip, {"position.x"}, true);
            f.editing.jump(Fixture::clip, {"position.x"}, false);
            expect(f.seeks.size() == 1 && std::abs(f.seeks.front() - 3) < 1.0e-9, "on to the next; nothing before the first");
            f.playhead = 2;
            auto state = f.editing.state(Fixture::clip, {"position.x"});
            expect(state.key == motion::ui::KeyframeButton::State::animated && state.earlier && state.later, "between keys");
        }

        beginTest("Driven: by a route or a link");
        {
            Fixture f;
            expect(f.editing.state(Fixture::effect, {"strength"}).driven, "routed");
            expect(!f.editing.state(Fixture::clip, {"position.y"}).driven);
            f.document.edit("Link", [](motion::Project& project) {
                motion::findPropertyCurve(project, Fixture::clip, "position.y")->link = motion::PropertyLink {Fixture::clip, "position.x"};
            });
            expect(f.editing.state(Fixture::clip, {"position.x", "position.y"}).driven, "linked");
        }

        beginTest("Reset and locked targets");
        {
            Fixture f;
            f.document.resetProperties(Fixture::clip, {{"position.x", 0.0}}, "position x");
            expect(f.undo.getUndoDescription() == "Reset position x");
            expect(!f.curve(Fixture::clip, "position.x").animated());
            f.document.edit("Lock", [](motion::Project& project) { project.tracks.change(0).locked = true; });
            f.undo.clearUndoHistory();
            expect(!f.editing.type(Fixture::clip, "opacity", "20"), "a locked track takes no typed value");
            f.editing.begin(Fixture::clip, "opacity");
            f.editing.preview({{"opacity", 20}});
            f.editing.end("Change Opacity");
            f.editing.toggleKeys(Fixture::clip, {"opacity"}, "opacity");
            expect(!f.undo.canUndo(), "nor drags nor keys");
            expect(f.editing.state(Fixture::clip, {"opacity"}).locked);
        }
    }
};

static MotionPropertyEditingTest motionPropertyEditingTest;
