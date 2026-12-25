#include <JuceHeader.h>
#include "../Source/motion/import/SourceDecoding.h"
#include "../Source/motion/model/Document.h"
#include "../Source/motion/model/ParticleHandles.h"
#include "../Source/motion/render/BeamRenderer.h"
#include "../Source/motion/render/CompositionRenderer.h"

// Particles: where each one goes, what comes out of what, and a clip of them.
class MotionParticlesTest : public juce::UnitTest {
public:
    MotionParticlesTest() : juce::UnitTest("Motion particles", "Motion") {}

    void runTest() override {
        namespace particles = motion::particles;
        using particles::Look;
        using particles::Way;

        beginTest("Thrown as far as they are told to be, and heavier things fall further");
        {
            for (const auto far : {.2, .65, 1.4}) {
                auto dials = particles::startOf(Way::jet);
                dials.far = far;
                dials.wide = 0;
                const auto swarm = particles::Swarm::made(emitter(dials, 3));
                // The spread between them is a third either way.
                double highest = 0;
                for (const auto& flight : swarm.flights) {
                    for (double age = 0; age < flight.life; age += .01) { highest = std::max(highest, flight.course(age).y); }
                }
                expect(highest > far * .95 && highest < far * 1.6, juce::String(far) + " went " + juce::String(highest));
            }
            const auto low = [&](double weight) {
                auto dials = particles::startOf(Way::burst);
                dials.weight = weight;
                double lowest = 0;
                for (const auto& flight : particles::Swarm::made(emitter(dials, 3)).flights) { lowest = std::min(lowest, flight.course(1.5).y); }
                return lowest;
            };
            expect(low(40) < low(20) && low(20) < low(5) && low(-20) > low(0));
        }

        beginTest("One settles on the floor, or bounces, and what comes out of it starts there");
        {
            auto dials = particles::startOf(Way::burst);
            dials.weight = 40;
            dials.lasts = 4;
            dials.floor = -.5;
            const auto swarm = particles::Swarm::made(emitter(dials, 6));
            std::size_t landed = 0;
            for (const auto& flight : swarm.flights) {
                if (!std::isfinite(flight.lands)) { continue; }
                ++landed;
                expectWithinAbsoluteError(flight.course(flight.lands).y, -.5, 1.0e-3);
            }
            expect(landed > 70);
            dials.bounce = 60;
            for (const auto& flight : particles::Swarm::made(emitter(dials, 6)).flights) {
                for (double age = 0; age < flight.life; age += .02) { expect(flight.where(age).y > -.51, "never through it"); }
            }
            auto ripples = particles::startOf(Way::burst, true);
            ripples.look = Look::ripple;
            ripples.many = 1;
            auto out = emitter(ripples, 6);
            out.source = &swarm;
            const auto rings = particles::Swarm::made(out);
            expectEquals(static_cast<int>(rings.flights.size()), static_cast<int>(landed));
            for (const auto& ring : rings.flights) { expectWithinAbsoluteError(ring.from.y, -.5, 1.0e-3); }
            // All along its way.
            auto trail = particles::startOf(Way::jet, true);
            auto along = emitter(trail, 6);
            along.source = &swarm;
            const auto dropped = particles::Swarm::made(along);
            expect(dropped.flights.size() > swarm.flights.size() * 5);
            expect(std::is_sorted(dropped.flights.begin(), dropped.flights.end(), [](const auto& a, const auto& b) { return a.birth < b.birth; }));
        }

        beginTest("Each keeps what it was born with: shutting the tap leaves what is flying");
        {
            const auto open = [](double time) {
                auto dials = motion::particles::startOf(Way::jet);
                dials.many = time < 1 ? 160 : 0;
                return dials;
            };
            auto tap = emitter(open(0), 4);
            tap.steady = false;
            tap.dials = open;
            const auto swarm = particles::Swarm::made(tap);
            expect(std::abs(static_cast<int>(swarm.flights.size()) - 100) <= 1, juce::String(static_cast<int>(swarm.flights.size())));
            const auto always = particles::Swarm::made(emitter(open(0), 4));
            for (std::size_t index = 0; index < std::min<std::size_t>(95, swarm.flights.size()); ++index) {
                expect((swarm.flights[index].where(.4) - always.flights[index].where(.4)).length() < 1.0e-6);
            }
            expect(!particles::strokesAt(swarm, 1.4).empty() && particles::strokesAt(swarm, 3.9).empty());
        }

        beginTest("Nothing is ever anywhere that isn't a number, at the ends of every dial");
        {
            const auto& specs = motion::generator_specs::particles;
            for (const auto way : {Way::burst, Way::jet, Way::fall, Way::drift}) {
                for (const auto look : {Look::dot, Look::glitter, Look::snowflake, Look::circle, Look::ripple}) {
                    for (const auto most : {false, true}) {
                        particles::Dials dials;
                        dials.way = way;
                        dials.look = look;
                        const auto end = [&](std::size_t index) { return most ? specs[index].maximum : specs[index].minimum; };
                        dials.many = std::min(300.0, end(0));
                        dials.area = {end(1), end(2), end(3)};
                        dials.far = end(4);
                        dials.wide = end(5);
                        dials.weight = end(6);
                        dials.lasts = most ? 6.0 : end(7);
                        dials.tail = end(8);
                        dials.size = end(9);
                        dials.hollow = end(13);
                        dials.swirl = end(14);
                        dials.floor = end(15);
                        dials.bounce = end(16);
                        const auto swarm = particles::Swarm::made(emitter(dials, 1));
                        for (const auto time : {0.0, .04, .5, 1.0}) {
                            for (const auto& stroke : particles::strokesAt(swarm, time)) {
                                for (const auto& point : stroke.points) { expect(point.at.finite() && point.colour.finite()); }
                                expect(std::isfinite(stroke.beam) && stroke.beam > 0);
                            }
                        }
                    }
                }
            }
        }

        beginTest("A clip of them: added gold, thrown from where it is, saved, and undone");
        {
            juce::UndoManager undo;
            motion::Document document(undo);
            const auto asset = generator();
            auto first = motion::Document::makeClip(11, *asset, 0, 4), second = motion::Document::makeClip(12, *asset, 0, 4);
            expect(first.properties.at("colour.hue").evaluate(0) == 33 && first.properties.at("solid").evaluate(0) == 0 && !first.properties.contains("particles.ends.hue"));
            document.edit("Add", [&](motion::Project& project) {
                project.assets.push_back(asset);
                for (const auto* clip : {&first, &second}) {
                    motion::Track track;
                    track.id = clip->id + 100;
                    track.clips.push_back(*clip);
                    project.tracks.push_back(track);
                }
            });
            const auto middle = [&](motion::Id id, double time) {
                const motion::PreparedComposition prepared(document.project());
                motion::Vec3 sum;
                double count = 0;
                for (const auto& clip : prepared.clips) {
                    if (clip.id != id) { continue; }
                    const auto* drawing = clip.source->drawingAt(clip.source->frameIndex(clip.localTime(time)));
                    for (std::size_t index = 0; drawing != nullptr && index < drawing->shapeCount(); ++index) {
                        const auto at = clip.processPoint(drawing->shape(index)->nextVector(1), time);
                        sum = sum + motion::Vec3 {at.x, at.y, at.z};
                        ++count;
                    }
                }
                return count > 0 ? sum * (1 / count) : motion::Vec3 {99, 99, 99};
            };
            const auto before = middle(11, .3);
            expect(std::abs(before.x) < .1);
            document.edit("Move", [](motion::Project& project) { motion::findPropertyCurve(project, 11, "position.x")->base = .5; });
            expectWithinAbsoluteError(middle(11, .3).x - before.x, .5, 1.0e-3, "moved once, not twice");

            expect(document.setParticleSource(12, 11).wasOk() && document.setParticleSource(11, 12).failed(), "never round in a ring");
            expect(document.setParticleSource(11, 11).failed());
            expect(motion::findClip(document.project(), 12)->properties.at("particles.many").evaluate(0) == 12, "one out of another starts small");
            expect(document.setParticleLook(12, Look::ripple).wasOk() && document.setParticleWay(12, Way::jet).wasOk());
            expect(motion::findClip(document.project(), 12)->particles.look == Look::ripple);
            juce::UndoManager other;
            motion::Document reopened(other);
            expect(reopened.load(document.save()).wasOk());
            expect(motion::findClip(reopened.project(), 12)->particles == motion::findClip(document.project(), 12)->particles && motion::findClip(reopened.project(), 11)->particles == first.particles);

            expect(document.setParticleWay(11, Way::fall).wasOk() && motion::findClip(document.project(), 11)->properties.at("particles.many").evaluate(0) == 45);
            expect(undo.undo() && motion::findClip(document.project(), 11)->particles.way == Way::burst && motion::findClip(document.project(), 11)->properties.at("position.x").evaluate(0) == .5);
            std::vector<motion::Id> copies;
            expect(document.duplicateClips({11, 12}, copies).wasOk() && copies.size() == 2 && motion::findClip(document.project(), copies[1])->particles.from == copies[0], "a pair copied is a pair");
            expect(document.removeClips({11}, false).wasOk() && motion::findClip(document.project(), 12)->particles.from == 0, "left to come out by themselves");
        }

        beginTest("A handle let go where it is changes nothing, and dragged sets its own number alone");
        {
            for (const auto way : {Way::burst, Way::jet, Way::fall, Way::drift}) {
                const auto dials = particles::startOf(way);
                std::vector<double> values;
                for (const auto& spec : motion::generator_specs::particles) { values.push_back(spec.defaultValue); }
                values[0] = dials.many;
                values[1] = dials.area.x;
                values[2] = dials.area.y;
                values[4] = dials.far;
                values[5] = dials.wide;
                values[6] = dials.weight;
                values[7] = dials.lasts;
                const motion::ParticleChoice choice {way};
                const motion::Vec3 down {0, -1, 0};
                const auto shown = particles::handlesFor(choice, values, down);
                expectEquals(static_cast<int>(shown.points.size()), way == Way::drift ? 2 : 3);
                for (const auto& handle : shown.points) {
                    const auto parameter = handle.parameters.front();
                    const auto kept = particles::dragTo(choice, parameter, values, handle.at, down), moved = particles::dragTo(choice, parameter, values, handle.at + motion::Vec3 {.1, -.1, 0}, down);
                    for (std::size_t index = 0; index < values.size(); ++index) {
                        expectWithinAbsoluteError(kept[index], values[index], 1.0e-6);
                        expect((moved[index] != values[index]) == (index == parameter));
                    }
                }
            }
            expect(particles::handlesFor({Way::burst, Look::dot, 9}, std::vector<double>(motion::generator_specs::particles.size(), 1), {0, -1, 0}).points.empty(), "none for what comes out of others");
        }

        beginTest("A ring is round, and a burst shows on the frame it goes off");
        {
            auto dials = particles::startOf(Way::burst);
            dials.many = 40;
            dials.wide = 180;
            dials.hollow = 100;
            dials.weight = 0;
            const auto swarm = particles::Swarm::made(emitter(dials, 5));
            double least = 100, most = 0;
            for (const auto& flight : swarm.flights) {
                const auto away = flight.where(.4).length();
                least = std::min(least, away);
                most = std::max(most, away);
            }
            expect(swarm.flights.size() == 40 && most - least < most * .002, juce::String(least) + " to " + juce::String(most));
            const auto drawn = particles::drawnFrom(swarm, 5, 60);
            expect(drawn->source->drawingAt(0) != nullptr && !drawn->source->drawingAt(0)->empty(), "there from the first frame");
        }

        beginTest("Every frame shows once, wherever the clip that shows it starts");
        {
            std::vector<std::shared_ptr<const motion::PreparedDrawing>> frames(600);
            const motion::PreparedSource even(std::move(frames), 60);
            std::vector<double> ends;
            for (int frame = 1; frame <= 600; ++frame) { ends.push_back(frame / 60.0); }
            const motion::PreparedSource timed(std::vector<std::shared_ptr<const motion::PreparedDrawing>>(600), motion::FrameTiming::createFromEndSeconds(ends).timing);
            for (const auto start : {0, 1, 7, 133, 617, 1021, 3599}) {
                // A piece split off at a frame plays on from it.
                const motion::ClipTiming clock(start / 60.0, 10, (start % 97) / 60.0);
                for (int frame = 0; frame < 400; ++frame) {
                    const auto local = clock.localTime((start + frame) / 60.0);
                    expectEquals(static_cast<int>(even.frameIndex(local)), start % 97 + frame);
                    expectEquals(static_cast<int>(timed.frameIndex(local)), start % 97 + frame);
                }
            }
            expect(even.frameIndex(-1.0e-12) == 0 && even.frameIndex(-.01) == 599 && even.frameIndex(10.005) == 0);
        }

        beginTest("A few are no brighter than they are among many");
        {
            const auto brightest = [&](double many) {
                motion::Project project;
                project.duration = 3;
                project.assets.push_back(generator());
                auto clip = motion::Document::makeClip(11, *project.assets[0], 0, 3);
                clip.properties["particles.many"] = motion::Curve(many);
                motion::Track track;
                track.id = 2;
                track.clips.push_back(clip);
                project.tracks.push_back(track);
                const motion::PreparedComposition prepared(project, 192000);
                motion::BeamRenderer beam;
                float most = 0;
                for (std::int64_t index = 0; index < 3200; ++index) { most = std::max(most, beam.sample(prepared, .3, index, 192000, false, 1).r); }
                return most;
            };
            const auto usual = brightest(84), few = brightest(2);
            expect(usual > .9f && few < usual * .4f, juce::String(usual) + " " + juce::String(few));
        }
    }

private:
    static motion::particles::Emitter emitter(const motion::particles::Dials& dials, double until) {
        motion::particles::Emitter made;
        made.dials = [dials](double) { return dials; };
        made.pose = [](double) { return motion::particles::Pose(); };
        made.steady = true;
        made.until = until;
        return made;
    }
    static std::shared_ptr<motion::Asset> generator() {
        auto asset = std::make_shared<motion::Asset>();
        asset->id = 1;
        asset->name = "Particles";
        asset->extension = ".generator";
        asset->data.append("particles", 9);
        motion::decodeAsset(*asset);
        return asset;
    }
};

static MotionParticlesTest motionParticlesTest;
