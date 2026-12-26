#include <JuceHeader.h>
#include "../Source/motion/model/Document.h"
#include "../Source/motion/render/CompositionRenderer.h"
#include "../Source/motion/render/HiddenLineFingerprint.h"
#include "../Source/motion/cli/Recipe.h"

// Jelly: what's soft answers how it moves.
class MotionJellyTest : public juce::UnitTest {
public:
    MotionJellyTest() : juce::UnitTest("Motion jelly", "Motion") {}

    // How much room what's drawn takes up at a time.
    static motion::jelly::Extent room(const motion::PreparedComposition& composition, double time) {
        motion::jelly::Extent extent;
        for (const auto& clip : composition.clips) {
            if (!clip.active(time)) { continue; }
            for (int step = 0; step < 720; ++step) {
                const auto point = clip.sample(time, step / 720.0);
                extent.include({point.x, point.y, point.z});
            }
        }
        return extent;
    }
    static double wide(const motion::jelly::Extent& extent) { return extent.high.x - extent.low.x; }

    motion::Project made(const juce::String& json) {
        motion::Project project;
        const auto result = motion::cli::Recipe::build(juce::JSON::parse(json), juce::File::getSpecialLocation(juce::File::tempDirectory), project);
        expect(result.wasOk(), result.getErrorMessage());
        return project;
    }
    // A box that falls at .5 s, hops to 1.5 s and stays; `object` and `group` add to it.
    static juce::String hopping(const juce::String& object, const juce::String& more = {}) {
        return R"({"duration": 6, "objects": [{"name": "Box", "generator": "box", "properties": {"generator.width": 1, "generator.height": 1, "generator.depth": 1, "rotation.x": 0, "rotation.y": 0, "rotation.z": 0}, "keys": {"position.y": [[0, 1.5, "linear"], [0.5, 0, "hop"], [1.5, 0, "linear"]]})" + object + "}]" + more + "}";
    }

    void runTest() override {
        const juce::String jelly = R"(, "effects": [{"type": "jelly"}])";

        beginTest("It's flattened and spread by a landing, stretches back up, and settles as it was");
        {
            const motion::PreparedComposition plain(made(hopping({}))), soft(made(hopping(jelly)));
            const auto before = room(soft, .4), landed = room(soft, .55), still = room(soft, 5), usual = room(plain, 5);
            expectWithinAbsoluteError(usual.height(), 1.0, .001);
            expect(landed.height() < .7 && wide(landed) > 1.12, "flat and wide: " + juce::String(landed.height()) + " by " + juce::String(wide(landed)));
            expect(before.height() > 1.02, "taller as it falls: " + juce::String(before.height()));
            double tallest = 0;
            for (double time = .55; time < .75; time += .01) { tallest = std::max(tallest, room(soft, time).height()); }
            expect(tallest > 1.15, "it stretches back up: " + juce::String(tallest));
            expectWithinAbsoluteError(still.height(), 1.0, .005);
            expectWithinAbsoluteError(wide(still), wide(usual), .005);
            // Its foot stays on the ground while it's flat, though it has begun to hop.
            expect(room(soft, .56).low.y < room(plain, .56).low.y - .1 && room(soft, .56).low.y > -.6, "its foot waits");
            expectWithinAbsoluteError(room(soft, 1).low.y, room(plain, 1).low.y, .1);
        }

        beginTest("What stays put stays as it is, and so does what has no Strength");
        {
            const auto still = made(R"({"duration": 4, "objects": [{"name": "Box", "generator": "box", "effects": [{"type": "jelly"}]}]})");
            const motion::PreparedComposition composition(still), none(made(hopping(R"(, "effects": [{"type": "jelly", "properties": {"strength": 0}}])"))), plain(made(hopping({})));
            expect(composition.clips.front().effects.front().body == nullptr, "it never bends what never moves");
            for (const auto time : {.52, .8, 1.55}) { expect(nearly(none, plain, time, 1.0e-6), juce::String(time)); }
        }

        beginTest("A moment is the same whatever was drawn before it, and in a copy of the project");
        {
            const auto project = made(hopping(jelly, {}));
            const motion::PreparedComposition once(project), again(project);
            for (double time = 0; time < 3; time += .05) { room(again, time); }
            for (const auto time : {2.1, .55, 1.6, .5, 1.52}) { expect(nearly(once, again, time, 0), juce::String(time)); }
        }

        beginTest("Its frames are told apart by how it moved, not only by where it is");
        {
            const motion::PreparedComposition soft(made(hopping(jelly)));
            const auto shape = [&](double time) { return soft.clips.front().effects.front().jellyAt(time); };
            // It has stopped by 1.5 s: placed alike ever after, and still wobbling.
            expect(shape(1.55).tall[5] != shape(1.6).tall[5]);
        }

        beginTest("On its track, or on a group holding only it, it's as it is on the object");
        {
            const auto project = made(hopping(jelly));
            auto tracked = project;
            auto& track = tracked.tracks.change(0);
            track.effects = track.clips[0].effects;
            track.clips[0].effects.clear();
            const auto grouped = made(R"({"duration": 6, "groups": [{"name": "Holder", "effects": [{"type": "jelly"}], "keys": {"position.y": [[0, 1.5, "linear"], [0.5, 0, "hop"], [1.5, 0, "linear"]]}}],
                "objects": [{"name": "Box", "generator": "box", "group": "Holder", "properties": {"generator.width": 1, "generator.height": 1, "generator.depth": 1, "rotation.x": 0, "rotation.y": 0, "rotation.z": 0}}]})");
            const auto held = made(R"({"duration": 6, "groups": [{"name": "Holder", "keys": {"position.y": [[0, 1.5, "linear"], [0.5, 0, "hop"], [1.5, 0, "linear"]]}}],
                "objects": [{"name": "Box", "generator": "box", "group": "Holder", "properties": {"generator.width": 1, "generator.height": 1, "generator.depth": 1, "rotation.x": 0, "rotation.y": 0, "rotation.z": 0}, "effects": [{"type": "jelly"}]}]})");
            const motion::PreparedComposition own(project), onTrack(tracked), onGroup(grouped), inGroup(held);
            for (const auto time : {.4, .52, .55, .7, 1.0, 1.55, 2.0}) {
                expect(nearly(own, onTrack, time, 1.0e-4), "track " + juce::String(time));
                expect(nearly(own, onGroup, time, 1.0e-4), "group " + juce::String(time));
                expect(nearly(own, inGroup, time, 1.0e-4), "in a group " + juce::String(time));
            }
        }

        beginTest("A group is one object, from its foot to its top");
        {
            const juce::String two = R"("objects": [{"name": "Low", "generator": "box", "group": "Holder", "properties": {"position.y": -0.5, "generator.width": 0.4, "generator.height": 0.4, "generator.depth": 0.4, "rotation.x": 0, "rotation.y": 0, "rotation.z": 0}},
                {"name": "High", "generator": "box", "group": "Holder", "properties": {"position.y": 0.5, "generator.width": 0.4, "generator.height": 0.4, "generator.depth": 0.4, "rotation.x": 0, "rotation.y": 0, "rotation.z": 0}}]})";
            const motion::PreparedComposition soft(made(R"({"duration": 6, "groups": [{"name": "Holder", "effects": [{"type": "jelly"}], "keys": {"position.y": [[0, 1.5, "linear"], [0.5, 0, "linear"]]}}], )" + two));
            const auto middle = [&](std::size_t which, double time) { return (soft.clips[which].sample(time, .1).y + soft.clips[which].sample(time, .6).y) / 2; };
            const auto apart = [&](double time) { return std::abs(middle(1, time) - middle(0, time)); };
            expect(apart(.55) < .8 * apart(5), "they come together as it's flattened: " + juce::String(apart(.55)) + " of " + juce::String(apart(5)));
        }

        beginTest("It leans on as it stops and winds as it turns");
        {
            const motion::PreparedComposition slid(made(R"({"duration": 5, "objects": [{"name": "Box", "generator": "box", "properties": {"rotation.x": 0, "rotation.y": 0, "rotation.z": 0}, "keys": {"position.x": [[0, -2, "linear"], [1, 0, "linear"]]}, "effects": [{"type": "jelly"}]}]})"));
            const auto top = [](const motion::PreparedComposition& composition, double time) { return composition.clips.front().processPoint({0, .5f, 0}, time); };
            double furthest = 0;
            for (double time = 1; time < 1.2; time += .005) { furthest = std::max(furthest, static_cast<double>(top(slid, time).x)); }
            expect(furthest > .03, "its top goes on: " + juce::String(furthest));
            expectWithinAbsoluteError(top(slid, 4.5).x, 0.0f, .002f);
            const motion::PreparedComposition turned(made(R"({"duration": 5, "objects": [{"name": "Box", "generator": "box", "properties": {"rotation.x": 0, "rotation.y": 0, "rotation.z": 0}, "keys": {"rotation.y": [[0, 0, "linear"], [1, 0, "linear"], [1.2, 180, "linear"]]}, "effects": [{"type": "jelly"}]}]})"));
            const auto facing = [&](float height, double time) {
                const auto out = turned.clips.front().processPoint({.4f, height, 0}, time);
                return std::atan2(-out.z, out.x);
            };
            expect(facing(-.35f, 1.1) - facing(.35f, 1.1) > .3, "its top turns after its foot");
        }

        beginTest("Where its clip is, how fast it plays, and what it's inside make no odds");
        {
            const auto project = made(hopping(jelly));
            auto later = project;
            later.tracks.change(0).clips[0].start = 2;
            later.duration = 8;
            auto definition = std::make_shared<motion::CompositionDefinition>();
            static_cast<motion::Composition&>(*definition) = static_cast<const motion::Composition&>(project);
            definition->id = 9001;
            definition->name = "Inside";
            definition->cameras.clear();
            definition->cameraCuts.clear();
            motion::Project outer;
            outer.duration = project.duration;
            outer.assets = project.assets;
            outer.definitions.push_back(definition);
            motion::Track track;
            track.id = 9002;
            expect(track.insert(motion::Document::makeCompositionClip(9003, *definition, 0), outer.tempo()));
            outer.tracks.push_back(track);
            const motion::PreparedComposition first(project), moved(later), nested(outer);
            expect(nested.clips.size() == 1 && nested.preparationError.isEmpty(), nested.preparationError);
            for (const auto time : {.52, .6, 1.0, 1.55}) {
                expectWithinAbsoluteError(room(moved, time + 2).height(), room(first, time).height(), .02);
                expect(nearly(first, nested, time, 1.0e-4), "nested " + juce::String(time));
            }
        }

        beginTest("Nothing it can be given breaks it");
        {
            for (const auto* keys : {R"("position.y": [[0, 3, "hold"], [1, 0, "hold"], [1.01, 3, "hold"]])", R"("scale.y": [[0, 0, "linear"], [1, 1, "linear"]], "position.y": [[0, 1, "linear"], [0.5, 0, "linear"]])",
                     R"("rotation.y": [[0, 0, "hold"], [1, 3600, "spring", 90, 5]])", R"("scale.x": [[0, -1, "linear"], [1, 1, "linear"]], "position.x": [[0, 1, "linear"], [0.5, -4, "linear"]])"}) {
                for (const auto* settings : {R"({"wobble": 90, "settle": 5})", R"({"wobble": 0, "settle": 0.05})"}) {
                    const motion::PreparedComposition composition(made(juce::String(R"({"duration": 3, "objects": [{"name": "Box", "generator": "box", "properties": {"rotation.x": 0, "rotation.y": 0, "rotation.z": 0}, "keys": {)") + keys + R"(}, "effects": [{"type": "jelly", "properties": )" + settings + "}]}]}"));
                    for (double time = 0; time < 3; time += 1.0 / 60) {
                        const auto extent = room(composition, time);
                        expect(!extent.empty() && extent.low.finite() && extent.high.finite() && extent.low.y > -12 && extent.high.y < 12 && extent.high.x < 12, juce::String(keys) + settings + juce::String(time));
                    }
                }
            }
        }
    }

private:
    static bool nearly(const motion::PreparedComposition& a, const motion::PreparedComposition& b, double time, double tolerance) {
        if (a.clips.size() != b.clips.size()) { return false; }
        for (std::size_t clip = 0; clip < a.clips.size(); ++clip) {
            for (int step = 0; step < 200; ++step) {
                const auto left = a.clips[clip].sample(time, step / 200.0), right = b.clips[clip].sample(time, step / 200.0);
                if (std::abs(left.x - right.x) > tolerance || std::abs(left.y - right.y) > tolerance || std::abs(left.z - right.z) > tolerance) { return false; }
            }
        }
        return true;
    }
};

static MotionJellyTest motionJellyTest;
