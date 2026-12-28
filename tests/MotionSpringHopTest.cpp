#include <JuceHeader.h>
#include "../Source/motion/model/Document.h"
#include "../Source/motion/model/KeyEasing.h"
#include "../Source/motion/model/PropertySchema.h"
#include "../Source/motion/model/SpatialMotion.h"
#include "../Source/motion/cli/Recipe.h"

// Keys that spring into place, and keys that hop to the next.
class MotionSpringHopTest : public juce::UnitTest {
public:
    MotionSpringHopTest() : juce::UnitTest("Motion springs and hops", "Motion") {}

    void runTest() override {
        using motion::Interpolation;
        using motion::Keyframe;
        const auto key = [](double time, double value, Interpolation shape) {
            Keyframe made;
            made.time = time;
            made.value = value;
            made.interpolation = shape;
            return made;
        };

        beginTest("A spring waits until its key, goes past it once by its wobble, and settles on it");
        for (const auto before : {Interpolation::hold, Interpolation::linear, Interpolation::smooth, Interpolation::cubic, Interpolation::hop}) {
            motion::Curve curve;
            curve.setKey(key(0, 10, before));
            curve.setKey(key(1, 20, Interpolation::spring));
            for (const auto time : {-1.0, 0.0, .5, .999999}) { expectEquals(curve.evaluateBase(time), 10.0); }
            expectWithinAbsoluteError(curve.evaluateBase(1), 10.0, 1.0e-9);
            const auto peak = 1 + curve.keyframes()[1].springPeak();
            expectWithinAbsoluteError(curve.evaluateBase(peak), 22.5, 1.0e-9);
            // Within 1% of the way once it's settled, though it's the last key.
            for (double time = 1.5; time < 4; time += .01) { expectWithinAbsoluteError(curve.evaluateBase(time), 20.0, .11); }
            expectEquals(curve.evaluateBase(5), 20.0);
            expect(curve.most() >= 22.5 && curve.most() < 23.1, juce::String(curve.most()));
        }

        beginTest("Without a wobble it only eases in, and the first key has nothing to spring from");
        {
            motion::Curve curve;
            curve.setKey(key(1, 5, Interpolation::spring));
            expectEquals(curve.evaluateBase(0), 5.0);
            expectEquals(curve.evaluateBase(1.1), 5.0);
            auto still = key(2, 9, Interpolation::spring);
            still.wobble = 0;
            curve.setKey(still);
            auto last = curve.evaluateBase(2);
            for (double time = 2.01; time < 4; time += .01) {
                const auto now = curve.evaluateBase(time);
                expect(now >= last && now <= 9, juce::String(now));
                last = now;
            }
        }

        beginTest("Quick springs never jump: each carries what's left of the last");
        {
            motion::Curve curve;
            curve.setKey(key(0, 0, Interpolation::hold));
            juce::Random random(4);
            for (int index = 1; index <= 40; ++index) {
                auto quick = key(index * .07, index % 2 == 0 ? -10 : 10, Interpolation::spring);
                quick.wobble = random.nextDouble() * .9;
                quick.settle = .3 + random.nextDouble();
                curve.setKey(quick);
            }
            for (const auto& at : curve.keyframes()) {
                if (at.time == 0) { continue; }
                expectWithinAbsoluteError(curve.evaluateBase(at.time - 1.0e-9), curve.evaluateBase(at.time), 1.0e-4);
            }
            // Any frame, in any order, is the same.
            const auto once = curve.evaluateBase(1.234);
            curve.evaluateBase(.2);
            expectEquals(curve.evaluateBase(1.234), once);
        }

        beginTest("A hop lands exactly on the next key, as high as its time allows");
        {
            motion::Curve curve;
            curve.setKey(key(0, 1, Interpolation::hop));
            curve.setKey(key(1, 2, Interpolation::hop));
            curve.setKey(key(3, 0, Interpolation::linear));
            expectEquals(curve.evaluateBase(0), 1.0);
            expectEquals(curve.evaluateBase(1), 2.0);
            expectEquals(curve.evaluateBase(3), 0.0);
            // Halfway: the straight line, and an eighth of gravity (9) times the time squared.
            expectWithinAbsoluteError(curve.evaluateBase(.5), 1.5 + 9.0 / 8, 1.0e-12);
            expectWithinAbsoluteError(curve.evaluateBase(2), 1 + 4 * 9.0 / 8, 1.0e-12);
            auto dip = curve.keyframes()[1];
            dip.height = -.5;
            curve.setKey(dip);
            expectWithinAbsoluteError(curve.evaluateBase(2), 1 - 2 * 9.0 / 8, 1.0e-12);
        }

        beginTest("As a Bezier a hop keeps its arc");
        {
            motion::Curve curve;
            curve.setKey(key(0, 1, Interpolation::hop));
            curve.setKey(key(1.5, 2, Interpolation::linear));
            const auto before = curve;
            expect(motion::keyedit::setInterpolation(curve, 0, Interpolation::cubic));
            for (double time = 0; time <= 1.5; time += .1) { expectWithinAbsoluteError(curve.evaluateBase(time), before.evaluateBase(time), 1.0e-9); }
        }

        beginTest("Easing a key that a spring leads to leaves the spring alone");
        {
            motion::Curve curve;
            curve.setKey(key(0, 0, Interpolation::hold));
            curve.setKey(key(1, 1, Interpolation::spring));
            curve.setKey(key(2, 2, Interpolation::linear));
            motion::easeKey(curve, 2, true, false);
            expect(curve.keyframes()[1].interpolation == Interpolation::spring);
            motion::easeKey(curve, 1, true, true);
            expect(curve.keyframes()[1].interpolation == Interpolation::cubic && curve.keyframes()[0].interpolation == Interpolation::hold);
        }

        beginTest("Along a path: sideways goes straight on while it hops, and all three spring together");
        {
            const auto axes = [&](Interpolation sideways, Interpolation upright) {
                std::array<motion::Curve, 3> made;
                const double points[3][3] {{0, 0, 0}, {1, 1, 2}, {3, 0, 1}};
                for (int index = 0; index < 3; ++index) {
                    for (int axis = 0; axis < 3; ++axis) { made[static_cast<std::size_t>(axis)].setKey(key(index, points[index][axis], axis == 1 ? upright : sideways)); }
                }
                return made;
            };
            const auto hop = axes(Interpolation::linear, Interpolation::hop);
            const auto hopping = motion::PreparedPath::prepare(hop[0], hop[1], hop[2]);
            const auto straight = axes(Interpolation::linear, Interpolation::linear);
            const auto path = motion::PreparedPath::prepare(straight[0], straight[1], straight[2]);
            for (double time = 0; time <= 2.5; time += .125) {
                expectWithinAbsoluteError(hopping->at(time).y, hop[1].evaluateBase(time), 1.0e-9);
                expectWithinAbsoluteError(hopping->at(time).x, path->at(time).x, 1.0e-9);
            }
            const auto spring = axes(Interpolation::spring, Interpolation::spring);
            const auto springing = motion::PreparedPath::prepare(spring[0], spring[1], spring[2]);
            for (double time = -.5; time <= 4; time += .06) {
                const auto at = springing->at(time);
                expectWithinAbsoluteError(at.x, spring[0].evaluateBase(time), 1.0e-9);
                expectWithinAbsoluteError(at.y, spring[1].evaluateBase(time), 1.0e-9);
                expectWithinAbsoluteError(at.z, spring[2].evaluateBase(time), 1.0e-9);
            }
        }

        beginTest("Turned by orientation, a spring about one axis is the spring its angle makes");
        {
            motion::Curve x, y, z;
            const double angles[] {0, 60, 20};
            for (int index = 0; index < 3; ++index) {
                x.setKey(key(index * .3, 0, Interpolation::spring));
                y.setKey(key(index * .3, 0, Interpolation::spring));
                z.setKey(key(index * .3, angles[index], Interpolation::spring));
            }
            const auto turning = motion::PreparedOrientation::prepare(x, y, z);
            for (double time = 0; time < 2; time += .05) {
                const auto at = turning->at(time), wanted = motion::Quaternion::fromEulerDegrees(0, 0, z.evaluateBase(time));
                expectWithinAbsoluteError(std::abs(at.dot(wanted)), 1.0, 1.0e-6);
            }
        }

        beginTest("Hop is for what goes up and down: sideways goes straight, and nothing else changes");
        {
            motion::Project project;
            motion::Group group;
            group.id = 5;
            for (const auto* name : {"position.x", "position.y", "position.z", "rotation.z"}) {
                group.properties[name].setKey(key(0, 0, Interpolation::smooth));
                group.properties[name].setKey(key(1, 1, Interpolation::smooth));
            }
            project.groups.push_back(group);
            const auto shapeOf = [&](const char* name) { return project.groups[0].properties.at(name).keyframes()[0].interpolation; };
            for (const auto* name : {"position.x", "position.y", "position.z"}) { expect(motion::setKeyInterpolation(project, 5, name, 0, Interpolation::hop)); }
            expect(!motion::setKeyInterpolation(project, 5, "rotation.z", 0, Interpolation::hop));
            expect(shapeOf("position.x") == Interpolation::linear && shapeOf("position.y") == Interpolation::hop);
            expect(shapeOf("position.z") == Interpolation::linear && shapeOf("rotation.z") == Interpolation::smooth);
            expect(motion::setKeyInterpolation(project, 5, "rotation.z", 0, Interpolation::spring));
            expectEquals(project.groups[0].properties.at("rotation.z").keyframes()[0].wobble, .25);
        }

        beginTest("Saved and opened again they are the same, and a key that can't be is left out");
        {
            juce::UndoManager undo;
            motion::Document document(undo);
            auto project = document.project();
            motion::Group group;
            group.id = 77;
            group.name = "Ball";
            for (const auto& spec : motion::objectPropertySpecs) { group.properties[std::string(spec.id)] = motion::Curve(spec.defaultValue); }
            auto spring = key(1, 30, Interpolation::spring);
            spring.wobble = .45;
            spring.settle = .7;
            auto hop = key(1, 2, Interpolation::hop);
            hop.height = 1.5;
            group.properties["rotation.z"].setKey(key(0, 0, Interpolation::hold));
            group.properties["rotation.z"].setKey(spring);
            group.properties["position.y"].setKey(hop);
            group.properties["position.y"].setKey(key(2, 0, Interpolation::linear));
            project.groups.push_back(group);
            document.reset(project);
            motion::Document opened(undo);
            expect(opened.load(document.save()).wasOk());
            expect(opened.project().groups[0].properties.at("rotation.z").sameAuthoring(group.properties.at("rotation.z")));
            expect(opened.project().groups[0].properties.at("position.y").sameAuthoring(group.properties.at("position.y")));

            motion::Curve curve;
            for (const auto change : {0, 1, 2, 3}) {
                auto wrong = spring;
                if (change == 0) { wrong.wobble = 1; }
                if (change == 1) { wrong.settle = 0; }
                if (change == 2) { wrong.height = 5; }
                if (change == 3) { wrong.wobble = std::numeric_limits<double>::quiet_NaN(); }
                try {
                    curve.setKey(wrong);
                    expect(false, "taken: " + juce::String(change));
                } catch (const std::invalid_argument&) {}
            }
        }

        beginTest("Recipes make them, and say what they can't be");
        {
            const auto build = [](const char* keys, motion::Project& project) {
                const auto json = juce::String(R"({"objects": [{"name": "Ball", "generator": "sphere", "keys": )") + keys + "}]}";
                return motion::cli::Recipe::build(juce::JSON::parse(json), juce::File::getSpecialLocation(juce::File::tempDirectory), project);
            };
            motion::Project project;
            const auto made = build(R"({"rotation.z": [[0, 0, "hold"], [1, 30, "spring", 45, 0.7]], "position.y": [[0, 0, "hop", 150], [1, 0]]})", project);
            expect(made.wasOk(), made.getErrorMessage());
            const auto& properties = project.tracks[0].clips[0].properties;
            const auto& spring = properties.at("rotation.z").keyframes()[1];
            expect(spring.interpolation == Interpolation::spring);
            expectWithinAbsoluteError(spring.wobble, .45, 1.0e-12);
            expectEquals(spring.settle, .7);
            expectEquals(properties.at("position.y").keyframes()[0].height, 1.5);
            for (const auto* wrong : {R"({"position.x": [[0, 0, "hop"], [1, 0]]})", R"({"rotation.z": [[0, 0], [1, 1, "spring", 120]]})", R"({"rotation.z": [[0, 0], [1, 1, "bouncy"]]})"}) {
                motion::Project other;
                expect(build(wrong, other).failed(), wrong);
            }
        }
    }
};

static MotionSpringHopTest motionSpringHopTest;
