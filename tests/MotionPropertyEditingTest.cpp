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
