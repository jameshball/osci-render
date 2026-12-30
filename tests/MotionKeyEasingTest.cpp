#include <JuceHeader.h>
#include "../Source/motion/model/Document.h"
#include "../Source/motion/model/KeyEasing.h"
#include "../Source/motion/model/KeyEdit.h"
#include "../Source/motion/ui/PreviewGesture.h"

class MotionKeyEasingTest : public juce::UnitTest {
public:
    MotionKeyEasingTest() : juce::UnitTest("Motion key easing", "Motion") {}

    static motion::Curve threeKeys(motion::Interpolation first, motion::Interpolation middle) {
        motion::Curve curve;
        curve.setKey({0, 0, first});
        curve.setKey({1, 1, middle});
        curve.setKey({2, 0, motion::Interpolation::linear});
        return curve;
    }

    void runTest() override {
        beginTest("Easy ease stops the key with a third of each segment as influence");
        {
            auto curve = threeKeys(motion::Interpolation::linear, motion::Interpolation::linear);
            expect(motion::easeKey(curve, 1, true, true));
            const auto& keys = curve.keyframes();
            expect(keys[0].interpolation == motion::Interpolation::cubic && keys[1].interpolation == motion::Interpolation::cubic);
            expectEquals(keys[1].incomingSlope, 0.0);
            expectEquals(keys[1].outgoingSlope, 0.0);
            expectWithinAbsoluteError(keys[1].incomingInfluence, 1.0 / 3.0, 1e-12);
            // The linear neighbours keep their straight departure and arrival.
            expectWithinAbsoluteError(keys[0].outgoingSlope, 1.0, 1e-12);
            expectWithinAbsoluteError(keys[2].incomingSlope, -1.0, 1e-12);
            // Speed is zero at the key, so values flatten towards it.
            expect(curve.evaluate(0.95) > 0.98, "the curve settles into the key");
            expect(!motion::easeKey(curve, 1, true, true), "easing again changes nothing");
        }
        beginTest("Ease in and ease out touch one side; a hold still holds");
        {
            auto curve = threeKeys(motion::Interpolation::hold, motion::Interpolation::smooth);
            expect(motion::easeKey(curve, 1, true, false) == false, "a hold into the key keeps holding");
            expect(curve.keyframes()[0].interpolation == motion::Interpolation::hold);
            expect(motion::easeKey(curve, 1, false, true));
            expect(curve.keyframes()[0].interpolation == motion::Interpolation::hold);
            expect(curve.keyframes()[1].interpolation == motion::Interpolation::cubic);
            expectEquals(curve.keyframes()[1].outgoingSlope, 0.0);
            expect(!motion::easeKey(curve, 5, true, true), "a missing key is refused");
            expect(motion::easeKey(curve, 2, true, true) && motion::isEased(curve.keyframes()[2]), "the last key is marked eased too");
        }
        beginTest("Keys a clip and its effects have at one time move together, in one step");
        {
            constexpr motion::Id clipId = 20, effectId = 30, otherId = 21;
            juce::UndoManager undo;
            motion::Document document {undo};
            motion::Project project;
            project.duration = 20;
            motion::Track track;
            track.id = 10;
            motion::Clip clip;
            clip.id = clipId;
            clip.asset = 1;
            // Half as fast from 4 s: content 1 s in is 6 s on the timeline.
            clip.start = 4;
            clip.duration = 8;
            clip.rate = .5;
            clip.properties = motion::defaultProperties(motion::objectPropertySpecs);
            for (const auto* axis : {"position.x", "position.y"}) {
                for (const auto time : {0.0, 1.0, 3.0}) { clip.properties[axis].setKey({time, time}); }
            }
            clip.properties["opacity"].setKey({1.5, 50});
            clip.effects.push_back(motion::makeEffect(effectId, *motion::effectDefinition("bulge")));
            clip.effects.back().properties["strength"].setKey({1, .5});
            track.clips.push_back(clip);
            auto other = clip;
            other.id = otherId;
            other.start = 12;
            other.effects.clear();
            track.clips.push_back(other);
            project.tracks.push_back(track);
            document.reset(project);
            const auto at = [&](motion::Id owner, const char* property, double time) { return motion::findPropertyCurve(document.project(), owner, property)->hasKeyAt(time); };

            const auto timing = clip.timing(project.tempo());
            const auto keys = motion::clipKeysBetween(clip, timing, 6, 6);
            expectEquals(static_cast<int>(keys.size()), 3, "both axes' and the effect's");
            expect(std::all_of(keys.begin(), keys.end(), [](const auto& key) { return std::abs(key.time - 1) < 1.0e-9; }));
            const auto close = motion::clipKeysBetween(clip, timing, 6, 7);
            expect(close.size() == 4 && close.back().property == "opacity", "and what is close by, earliest first");

            motion::ui::PreviewGesture drag(document);
            drag.begin();
            for (const auto delta : {.5, 1.0, 2.0}) {
                auto updated = drag.start();
                expect(motion::moveKeys(updated, keys, delta));
                drag.show(std::move(updated));
            }
            drag.commit("Move keys");
            expect(at(clipId, "position.x", 2) && at(clipId, "position.y", 2) && at(effectId, "strength", 2), "2 s later on the timeline, 1 s in the clip");
            expect(!at(clipId, "position.x", 1) && at(clipId, "position.x", 0) && at(clipId, "position.x", 3) && at(clipId, "opacity", 1.5), "the others where they were");
            expect(at(otherId, "position.x", 1), "and another clip's");
            const auto* moved = motion::findClip(document.project(), clipId);
            expect(moved->sameTiming(clip), "the clip itself stays");
            expect(undo.getUndoDescription() == "Move keys");
            undo.undo();
            expect(at(clipId, "position.x", 1) && at(clipId, "position.y", 1) && at(effectId, "strength", 1));
            expect(!undo.canUndo(), "one step for the whole drag");

            auto updated = document.project();
            expect(!motion::moveKeys(updated, keys, 4), "not onto keys that stay");
            document.edit("Lock", [](motion::Project& value) { value.tracks.change(0).locked = true; });
            updated = document.project();
            expect(!motion::moveKeys(updated, keys, 1) && motion::findPropertyCurve(updated, clipId, "position.x")->hasKeyAt(1), "nor on a locked track");
        }
    }
};

static MotionKeyEasingTest motionKeyEasingTest;
