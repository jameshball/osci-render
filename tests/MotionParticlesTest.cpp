#include <JuceHeader.h>
#include "../Source/motion/import/SourceDecoding.h"
#include "../Source/motion/model/Document.h"
#include "../Source/motion/model/ParticleHandles.h"
#include "../Source/motion/render/BeamRenderer.h"
#include "../Source/motion/render/CompositionRenderer.h"
#include "../Source/motion/render/HiddenLineBaker.h"
#include "motion/TestProjects.h"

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
            for (const auto reach : {.2, .65, 1.4}) {
                auto dials = particles::startOf(Way::jet);
                dials.reaches = reach;
                dials.wide = 0;
                const auto swarm = particles::Swarm::made(emitter(dials, 3));
                // The spread between them is a third either way.
                double highest = 0;
                for (const auto& flight : swarm.flights) {
                    for (double age = 0; age < flight.life; age += .01) { highest = std::max(highest, flight.course(age).y); }
                }
                expect(highest > reach * .95 && highest < reach * 1.6, juce::String(reach) + " went " + juce::String(highest));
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

        beginTest("However many there are, they go on to the end of the clip");
        {
            auto dials = particles::startOf(Way::jet);
            dials.many = 2000;
            const auto shown = [](const particles::Swarm& swarm, double time) { return static_cast<double>(particles::strokesAt(swarm, time).size()); };
            const auto steady = particles::Swarm::made(emitter(dials, 900));
            expect(steady.flights.size() <= particles::Swarm::most && steady.period > 60, "a steady one comes round again");
            const auto usual = shown(steady, 40);
            for (const auto time : {steady.period - .1, steady.period + .1, steady.period + 1, 500.0, 899.9}) { expect(std::abs(shown(steady, time) - usual) < usual * .1, juce::String(shown(steady, time)) + " at " + juce::String(time) + ", usually " + juce::String(usual)); }
            // One that changes is thinned, all along.
            auto changing = emitter(dials, 900);
            changing.steady = false;
            changing.dials = [dials](double time) {
                auto now = dials;
                now.many = 1500 + 500 * std::sin(time);
                return now;
            };
            const auto thinned = particles::Swarm::made(changing);
            expect(thinned.flights.size() <= particles::Swarm::most && shown(thinned, 899) > 50 && std::abs(shown(thinned, 899) / shown(thinned, 899 - 40 * std::numbers::pi) - 1) < .25);
            // So are bursts at a song's hits.
            auto burst = particles::startOf(Way::burst);
            burst.many = 500;
            auto hits = emitter(burst, 900);
            hits.bursts.emplace();
            for (double time = .5; time < 899; time += .5) { hits.bursts->push_back(time); }
            const auto bursts = particles::Swarm::made(hits);
            expect(bursts.flights.size() <= particles::Swarm::most && shown(bursts, 898.6) > 50 && std::abs(shown(bursts, 898.6) / shown(bursts, 20.1) - 1) < .25);
            // And what comes out of one that comes round.
            auto sparks = emitter(particles::startOf(Way::burst, true), 900);
            sparks.source = &steady;
            expect(shown(particles::Swarm::made(sparks), 899) > 0);
            // Another bounce is another picture.
            auto floored = particles::startOf(Way::burst);
            floored.weight = 40;
            floored.floor = -.5;
            floored.bounce = 40;
            const auto low = particles::fingerprint(particles::Swarm::made(emitter(floored, 4)), 4, 60);
            floored.bounce = 60;
            expect(low != particles::fingerprint(particles::Swarm::made(emitter(floored, 4)), 4, 60));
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
                        dials.reaches = end(4);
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
            const auto asset = motion::test::generatorAsset(1, "particles");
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

        beginTest("Split, pasted and cut, they go on coming out of the same thing");
        {
            juce::UndoManager undo;
            motion::Document document(undo);
            // Sparks (11) out of a jet (12).
            {
                auto project = beside(8);
                motion::Track third;
                third.id = 4;
                third.clips.push_back(motion::Document::makeClip(12, *project.assets[0], 0, 8));
                third.clips[0].particles.way = Way::jet;
                project.tracks.push_back(third);
                project.tracks.change(1).clips[0].particles.from = 12;
                document.reset(std::move(project));
            }
            const auto tracks = [&] { return document.project().tracks; };
            const auto drawnAt = [&](double time) {
                const motion::PreparedComposition prepared(document.project(), 48000);
                std::size_t shapes = 0;
                for (const auto& clip : prepared.clips) {
                    if (clip.particles != nullptr && clip.active(time)) { shapes += clip.particles->drawingAt(clip.localTime(time))->shapeCount(); }
                }
                return shapes;
            };
            const std::array<std::size_t, 3> before {drawnAt(3), drawnAt(4.5), drawnAt(7)};
            expect(document.splitClip(12, 4).wasOk());
            expect(tracks()[1].clips.size() == 2 && tracks()[2].clips.size() == 2, "what comes out of it is split with it");
            expect(tracks()[1].clips[0].particles.from == 12 && tracks()[1].clips[1].particles.from == tracks()[2].clips[1].id);
            expect(before == std::array<std::size_t, 3> {drawnAt(3), drawnAt(4.5), drawnAt(7)}, "and the picture is as it was");
            expect(undo.undo() && tracks()[1].clips.size() == 1 && tracks()[2].clips.size() == 1);

            std::vector<motion::Id> pasted;
            const auto copied = [&](std::size_t track) { return motion::Document::CopiedClip {tracks()[track].id, tracks()[track].kind, tracks()[track].name, tracks()[track].clips[0]}; };
            const std::vector<motion::Document::CopiedClip> both {copied(1), copied(2)};
            expect(document.pasteClips(both, 10, pasted).wasOk() && pasted.size() == 2);
            expect(motion::findClip(document.project(), pasted[0])->particles.from == pasted[1], "copies come out of copies");
            expect(document.removeClips({11, 12, pasted[0], pasted[1]}, false).wasOk());
            expect(document.pasteClips(both, 0, pasted).wasOk());
            expect(motion::findClip(document.project(), pasted[0])->particles.from == pasted[1], "cut and pasted too");
            // Drawn as a square whose source goes: dots at once.
            expect(document.setParticlesDrawnAs(pasted[1], 10).wasOk());
            int removed = 0;
            expect(document.removeSource(8, removed).wasOk() && removed == 1);
            expect(motion::findClip(document.project(), pasted[1])->particles.look != Look::clip && motion::findClip(document.project(), pasted[1])->particles.drawnAs == 0);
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
                values[4] = dials.reaches;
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

        beginTest("A clip as long as a song shows every frame, without filling the memory");
        {
            motion::Project project;
            project.duration = 240;
            project.frameRate = 60;
            project.assets.push_back(motion::test::generatorAsset(1, "particles"));
            auto clip = motion::Document::makeClip(11, *project.assets[0], 0, 240);
            motion::Document::startParticles(clip, particles::startOf(Way::fall));
            clip.particles.look = Look::snowflake;
            motion::Track track;
            track.id = 2;
            track.clips.push_back(clip);
            project.tracks.push_back(track);
            const motion::PreparedComposition prepared(project, 48000);
            const auto& drawn = *prepared.clips.at(0).particles;
            std::size_t bytes = 0;
            for (std::size_t frame = 0; frame < drawn.source->frameCount(); ++frame) { bytes += drawn.source->drawingAt(frame)->bytes(); }
            expect(bytes < (std::size_t {300} << 20) && drawn.swarm != nullptr && drawn.count == 14401, juce::String(static_cast<double>(bytes) / (1 << 20)) + " MB");
            // Two frames next to each other late in it are not the same, and
            // each is what the bake gives the beam.
            expect(prepared.hiddenLines != nullptr && prepared.hiddenLines->settings.particles && !prepared.hiddenLines->settings.hides);
            const std::vector<double> times {200, 200 + 1.0 / 60};
            motion::hidden::Baker::bakeFrames(*prepared.hiddenLines, 48000, times, std::atomic<bool> {false});
            std::vector<float> heights;
            for (const auto time : times) {
                const auto* frame = prepared.hiddenLines->at(time);
                const auto* baked = frame != nullptr ? frame->drawing(0) : nullptr;
                const auto exact = prepared.clips[0].exactDrawing(time);
                expect(baked != nullptr && exact != nullptr && baked->shapeCount() == exact->shapeCount());
                if (baked == nullptr || baked->empty()) { continue; }
                expect(juce::exactlyEqual(baked->shape(0)->nextVector(0).y, exact->shape(0)->nextVector(0).y));
                heights.push_back(baked->shape(0)->nextVector(0).y);
            }
            expect(heights.size() == 2 && heights[1] < heights[0], "it falls from one to the next");
        }

        beginTest("What shows of them round something solid outlives the frame it was worked out for");
        {
            motion::Project project;
            project.duration = 240;
            project.assets = {motion::test::generatorAsset(1, "particles"), motion::test::generatorAsset(4, "box")};
            auto snow = motion::Document::makeClip(11, *project.assets[0], 0, 240);
            motion::Document::startParticles(snow, particles::startOf(Way::fall));
            snow.particles.look = Look::snowflake;
            snow.properties["position.z"] = motion::Curve(-1);
            auto box = motion::Document::makeClip(12, *project.assets[1], 0, 240);
            box.properties["solid"] = motion::Curve(100);
            motion::Track first, second;
            first.id = 2;
            first.clips.push_back(box);
            second.id = 3;
            second.clips.push_back(snow);
            project.tracks.push_back(first);
            project.tracks.push_back(second);
            const motion::PreparedComposition prepared(project, 48000);
            const auto time = 100.0;
            expect(prepared.clips.at(1).particles->swarm != nullptr);
            motion::hidden::Baker::bakeFrames(*prepared.hiddenLines, 48000, {time, time + 1.0 / 60, time + 2.0 / 60}, std::atomic<bool> {false});
            const auto* frame = prepared.hiddenLines->at(time);
            const auto* baked = frame != nullptr ? frame->drawing(1) : nullptr;
            const auto exact = prepared.clips[1].exactDrawing(time);
            expect(baked != nullptr && exact != nullptr && !baked->empty() && baked->shapeCount() != exact->shapeCount(), "some of it is behind the box");
            int astray = 0;
            for (std::size_t index = 0; baked != nullptr && index < baked->shapeCount(); ++index) {
                const auto at = baked->shape(index)->nextVector(.5f);
                auto nearest = 1.0e9f;
                for (std::size_t whole = 0; whole < exact->shapeCount(); ++whole) {
                    const auto a = exact->shape(whole)->nextVector(0), b = exact->shape(whole)->nextVector(1);
                    const auto along = std::clamp(((at.x - a.x) * (b.x - a.x) + (at.y - a.y) * (b.y - a.y)) / std::max(1.0e-12f, (b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y)), 0.0f, 1.0f);
                    nearest = std::min(nearest, std::hypot(at.x - a.x - along * (b.x - a.x), at.y - a.y - along * (b.y - a.y)));
                }
                astray += nearest < 1.0e-4f ? 0 : 1;
            }
            expectEquals(astray, 0, "each is part of a line of its own");
        }

        beginTest("Those that show round something solid, or in a light, each have as much of the beam as they would without it");
        {
            for (const auto look : {Look::dot, Look::snowflake}) {
                for (const auto inLight : {false, true}) {
                    motion::Project project;
                    project.duration = 4;
                    project.assets = {motion::test::generatorAsset(1, "particles"), motion::test::generatorAsset(4, "box")};
                    auto falling = motion::Document::makeClip(11, *project.assets[0], 0, 4);
                    motion::Document::startParticles(falling, particles::startOf(Way::fall));
                    falling.particles.look = look;
                    falling.properties["particles.tail"] = motion::Curve(0);
                    falling.properties["position.z"] = motion::Curve(-1);
                    auto box = motion::Document::makeClip(12, *project.assets[1], 0, 4);
                    box.properties["solid"] = motion::Curve(100);
                    motion::Track first, second;
                    first.id = 2;
                    first.clips.push_back(box);
                    second.id = 3;
                    second.clips.push_back(falling);
                    project.tracks.push_back(first);
                    project.tracks.push_back(second);
                    if (inLight) {
                        project.assets.push_back(motion::test::generatorAsset(5, "ambientLight"));
                        motion::Track third;
                        third.id = 6;
                        third.clips.push_back(motion::Document::makeClip(13, *project.assets[2], 0, 4));
                        project.tracks.push_back(third);
                    }
                    const motion::PreparedComposition prepared(project, 48000);
                    const auto time = 2.0;
                    motion::hidden::Baker::bakeFrames(*prepared.hiddenLines, 48000, {time}, std::atomic<bool> {false});
                    const auto* frame = prepared.hiddenLines->at(time);
                    const auto* baked = frame != nullptr ? frame->drawing(1) : nullptr;
                    const auto exact = prepared.clips[1].exactDrawing(time) != nullptr ? prepared.clips[1].exactDrawing(time) : prepared.clips[1].particles->drawingAt(time);
                    expect(baked != nullptr && !baked->empty() && baked->length() < exact->length() * .999, "some of it is behind the box");
                    if (baked == nullptr || baked->empty()) { continue; }
                    // For as long as what shows of them is.
                    expectWithinAbsoluteError(baked->beamLength() / exact->beamLength(), baked->length() / exact->length(), .06, juce::String(inLight ? "lit " : "") + juce::String(baked->beamLength()) + " of " + juce::String(exact->beamLength()));
                }
            }
        }

        beginTest("A few are no brighter than they are among many");
        {
            const auto brightest = [&](double many) {
                motion::Project project;
                project.duration = 3;
                project.assets.push_back(motion::test::generatorAsset(1, "particles"));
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

        beginTest("Bursts set off at times of their own, by themselves and out of others");
        {
            auto dials = particles::startOf(Way::burst);
            dials.many = 30;
            auto set = emitter(dials, 6);
            set.bursts = std::vector<double> {.5, 1.25, 4};
            const auto swarm = particles::Swarm::made(set);
            expectEquals(static_cast<int>(swarm.flights.size()), 90);
            for (std::size_t index = 0; index < swarm.flights.size(); ++index) { expectEquals(swarm.flights[index].birth, (*set.bursts)[index / 30]); }
            // No two bursts are the same.
            expect((swarm.flights[3].velocity - swarm.flights[33].velocity).length() > .01);
            set.bursts->clear();
            expect(particles::Swarm::made(set).flights.empty(), "none without a hit");

            // Out of what is in the air then, and nowhere else.
            auto rising = particles::startOf(Way::jet);
            rising.lasts = 1;
            const auto source = particles::Swarm::made(emitter(rising, 3));
            auto out = emitter(particles::startOf(Way::burst, true), 6);
            const auto each = std::floor(out.dials(0).many + .5);
            out.source = &source;
            // The source's clip starts a second before this one.
            out.toSource = [](double time) { return time + 1; };
            out.fromSource = [](double time) { return time - 1; };
            out.bursts = std::vector<double> {.5, 5.5};
            const auto sparks = particles::Swarm::made(out);
            expectEquals(static_cast<double>(sparks.flights.size()), each);
            for (const auto& spark : sparks.flights) {
                const auto close = std::any_of(source.flights.begin(), source.flights.end(), [&spark](const auto& parent) {
                    const auto age = 1.5 - parent.birth;
                    return age >= 0 && age < parent.life && (parent.where(age) - spark.from).length() < 1.0e-6;
                });
                expect(spark.birth == .5 && close, "starts where one of them is");
            }
        }

        beginTest("Off the lines of a drawing where it is then, and drawn as one");
        {
            auto project = beside(2);
            auto& clips = project.tracks.change(0).clips;
            // A square that moves right as it goes, and is gone after a second.
            auto& square = clips[0];
            square.duration = 1;
            square.properties["position.x"].setKeyValue(0, 0);
            square.properties["position.x"].setKeyValue(1, 2);
            auto& sparks = project.tracks.change(1).clips[0];
            sparks.particles.from = square.id;
            sparks.properties["particles.many"] = motion::Curve(400);
            sparks.properties["particles.far"] = motion::Curve(0);
            sparks.properties["particles.weight"] = motion::Curve(0);
            sparks.properties["particles.tail"] = motion::Curve(0);
            const auto across = [&](double start) {
                project.tracks.change(1).clips[0].start = start;
                const motion::PreparedComposition prepared(project, 48000);
                const auto& clip = *std::find_if(prepared.clips.begin(), prepared.clips.end(), [](const auto& item) { return item.particles != nullptr; });
                const auto* drawing = clip.source->drawingAt(0);
                juce::Range<float> x, y;
                for (std::size_t index = 0; drawing != nullptr && index < drawing->shapeCount(); ++index) {
                    const auto at = drawing->shape(index)->nextVector(0);
                    x = index == 0 ? juce::Range<float>(at.x, at.x) : x.getUnionWith(at.x);
                    y = index == 0 ? juce::Range<float>(at.y, at.y) : y.getUnionWith(at.y);
                }
                return std::pair(x, y);
            };
            const auto [whereX, whereY] = across(0);
            const auto wide = whereX.getLength();
            expect(wide > .3f && std::abs(whereX.getStart() + whereX.getEnd()) < .1f && whereY.getLength() > .3f, "all round it");
            const auto half = across(.5).first;
            expectWithinAbsoluteError((half.getStart() + half.getEnd()) / 2, 1.0f, .1f);
            const auto after = across(1.5).first;
            expectWithinAbsoluteError((after.getStart() + after.getEnd()) / 2, 2.0f, .1f);

            // Drawn as it: four sides each, as big as they are told to be.
            juce::UndoManager undo;
            motion::Document document(undo);
            document.reset(beside(2));
            const auto drawn = document.project().tracks[0].clips[0].id, many = document.project().tracks[1].clips[0].id;
            expect(document.setParticlesDrawnAs(many, many).failed(), "never as themselves");
            expect(document.setParticlesDrawnAs(many, drawn).wasOk());
            document.edit("Few", [many](motion::Project& given) {
                auto* clip = motion::changeClip(given, many);
                clip->properties["particles.many"] = motion::Curve(3);
                clip->properties["particles.size"] = motion::Curve(.2);
            });
            const auto sides = [](const motion::Project& given) {
                const motion::PreparedComposition prepared(given, 48000);
                const auto& clip = *std::find_if(prepared.clips.begin(), prepared.clips.end(), [](const auto& item) { return item.particles != nullptr; });
                return static_cast<int>(clip.source->drawingAt(3)->shapeCount());
            };
            // Its stroke's two edges are one line at this size.
            expectEquals(sides(document.project()), 12);
            motion::Project reopened;
            expect(motion::Document::prepareLoad(document.save(), reopened).wasOk());
            expect(motion::findClip(reopened, many)->particles == motion::findClip(document.project(), many)->particles);
            expect(document.setParticleSource(many, drawn).wasOk());
            expect(motion::findClip(document.project(), many)->particles.look == Look::clip);
            // Without it, they are dots from their own place.
            document.removeClips({drawn});
            const auto* left = motion::findClip(document.project(), many);
            expect(left != nullptr && left->particles.look == Look::dot && left->particles.drawnAs == 0 && left->particles.from == 0);
            sides(document.project());
        }

        beginTest("What is drawn beside them keeps its part of the beam");
        {
            const auto lit = [](Look look, bool there) {
                auto project = beside(2);
                auto& clip = project.tracks.change(1).clips[0];
                clip.particles.look = look;
                clip.properties["particles.size"] = motion::Curve(.1);
                clip.properties["particles.many"] = motion::Curve(20);
                clip.properties["position.x"] = motion::Curve(4);
                if (!there) { project.tracks.change(1).clips.clear(); }
                const motion::PreparedComposition prepared(project, 192000);
                motion::BeamRenderer beam;
                double light = 0;
                for (std::int64_t index = 0; index < 3200; ++index) {
                    const auto point = beam.sample(prepared, .3, index, 192000, false, 1);
                    if (std::abs(point.x) < 1.5f) { light += point.r; }
                }
                return light;
            };
            const auto alone = lit(Look::dot, false);
            for (const auto look : {Look::dot, Look::snowflake, Look::circle}) { expect(lit(look, true) > alone * .3, juce::String(lit(look, true) / alone)); }
        }

        beginTest("A drawing is made small: few corners, about its middle, as big as 1");
        {
            std::vector<std::unique_ptr<osci::Shape>> shapes;
            for (int index = 0; index < 900; ++index) {
                const auto at = [](int step) { return osci::Point(5 + 3 * std::cos(step / 900.0f * 6.2831853f), 1 + 3 * std::sin(step / 900.0f * 6.2831853f), 0); };
                const auto from = at(index), to = at(index + 1);
                shapes.push_back(std::make_unique<osci::Line>(from, to));
            }
            const motion::PreparedSource source({std::make_shared<const motion::PreparedDrawing>(std::move(shapes))}, 60);
            const auto figure = particles::figureOf(source, 0, [](motion::Vec3 at) { return at; });
            expect(figure != nullptr && figure->lines.size() == 1 && figure->lines[0].size() <= 41 && figure->lines[0].size() > 8);
            for (const auto& point : figure->lines[0]) { expectWithinAbsoluteError(point.length(), 1.0, .02); }
            const motion::PreparedSource nothing({std::make_shared<const motion::PreparedDrawing>(std::vector<std::unique_ptr<osci::Shape>> {})}, 60);
            expect(particles::figureOf(nothing, 0, [](motion::Vec3 at) { return at; }) == nullptr);
        }

        beginTest("A burst set to follow the music makes what it needs, and going back takes it away");
        {
            auto project = playing({{.7, 1.0f}, {2.2, 1.0f}}, 7);
            project.modulators.clear();
            project.routes.clear();
            const auto clip = project.tracks[0].clips[0].id;
            project.tracks.change(0).clips[0].properties["particles.many"] = motion::Curve(84);
            juce::UndoManager undo;
            motion::Document document(undo);
            document.reset(project);
            const auto many = [&] { return motion::findClip(document.project(), clip)->properties.at("particles.many").base; };
            const auto setOff = [&] { return motion::burstsSetOffBy(document.project(), *motion::findClip(document.project(), clip)).size(); };
            motion::Modulator music;
            music.name = "Music hits 1";
            music.shape.waveform = motion::ModulationWaveform::soundtrack;
            music.shape.follows = motion::MusicFollows::hits;
            expect(document.burstWithMusic(clip, music).wasOk());
            expect(setOff() == 1 && document.project().modulators.size() == 1 && many() == 40, "a modulator on its hits, and fewer in each");
            expect(undo.undo() && setOff() == 0 && document.project().modulators.empty() && many() == 84, "one step");
            expect(undo.redo());
            expect(document.burstOnce(clip).wasOk());
            expect(setOff() == 0 && document.project().modulators.empty() && document.project().routes.empty());
            // One that moves something else as well stays.
            expect(undo.undo());
            const auto shared = document.project().modulators.front().id;
            document.edit("Route", [&](motion::Project& edited) { edited.routes.push_back({document.newId(), shared, clip, "position.y", .2, motion::ModulationMode::add}); });
            expect(document.burstOnce(clip).wasOk());
            expect(setOff() == 0 && document.project().modulators.size() == 1 && document.project().routes.size() == 1);
            // How many someone chose is left alone, and only a burst can.
            document.edit("Set", [&](motion::Project& edited) { motion::changeClip(edited, clip)->properties["particles.many"] = motion::Curve(120); });
            expect(document.burstWithMusic(clip, music).wasOk() && many() == 120);
            expect(document.setParticleWay(clip, particles::Way::jet).wasOk() && document.burstWithMusic(clip, music).failed());
        }

        beginTest("The music sets off a burst at each hit, wherever its clip is, and louder ones are bigger");
        {
            std::vector<std::pair<double, float>> kicks;
            std::vector<double> times;
            for (int beat = 1; beat < 24; ++beat) {
                times.push_back(beat * .5);
                kicks.push_back({times.back(), beat % 4 == 0 ? .2f : 1.0f});
            }
            auto project = playing(kicks, 12);
            const auto births = [](const motion::Project& given, motion::CompositionPurpose purpose = motion::CompositionPurpose::signal) {
                const motion::PreparedComposition prepared(given, 48000, nullptr, purpose);
                std::vector<int> frames;
                // The first frame of its content each burst shows on.
                const auto& drawn = *prepared.clips.at(0).particles;
                auto before = false;
                for (std::size_t frame = 0; frame < drawn.count; ++frame) {
                    const auto shows = !drawn.drawingAt(static_cast<double>(frame) / drawn.rate)->empty();
                    if (shows && !before) { frames.push_back(static_cast<int>(frame)); }
                    before = shows;
                }
                return frames;
            };
            const auto burstAt = [this](const std::vector<int>& frames, const std::vector<double>& times) {
                expectEquals(static_cast<int>(frames.size()), static_cast<int>(times.size()));
                for (std::size_t index = 0; index < std::min(frames.size(), times.size()); ++index) { expect(std::abs(frames[index] / 60.0 - times[index]) <= 1.01 / 60, juce::String(frames[index] / 60.0) + " for " + juce::String(times[index])); }
            };
            burstAt(births(project), times);
            // How much there is to draw just after each: the quiet one's is the least.
            const motion::PreparedComposition prepared(project, 48000);
            const auto& drawn = *prepared.clips.at(0).particles;
            const auto after = [&drawn](double time) { return drawn.shares.at(static_cast<std::size_t>(std::lround(time * 60)) + 2); };
            expect(after(2) > 0 && after(2) < after(1) * .95 && after(2) < after(2.5) * .95, juce::String(after(1)) + " " + juce::String(after(2)) + " " + juce::String(after(2.5)));
            // The Scene draws the same once the song has been listened to, and
            // knows it hasn't until then.
            burstAt(births(project, motion::CompositionPurpose::editorGeometry), times);
            auto unheard = playing({{.7, 1.0f}, {2.2, 1.0f}}, 7);
            expect(motion::PreparedComposition(unheard, 48000, nullptr, motion::CompositionPurpose::editorGeometry).clips.at(0).awaitsSound);
            expect(!motion::PreparedComposition(unheard, 48000).clips.at(0).awaitsSound);
            const motion::PreparedComposition scene(unheard, 48000, nullptr, motion::CompositionPurpose::editorGeometry);
            expect(!scene.clips.at(0).awaitsSound);
            expect(births(unheard, motion::CompositionPurpose::editorGeometry) == births(unheard) && !births(unheard).empty(), "the same bursts in both");
            // With no song, there is nothing to wait for.
            auto quiet = unheard;
            quiet.tracks.change(1).clips.clear();
            const motion::PreparedComposition still(quiet, 48000, nullptr, motion::CompositionPurpose::editorGeometry);
            expect(!still.clips.at(0).awaitsSound && births(quiet).empty());
            // Set off out of what is flying: rockets from another clip.
            auto rockets = project;
            auto jet = motion::Document::makeClip(12, *project.assets[0], 0, 12);
            motion::Document::startParticles(jet, particles::startOf(Way::jet));
            motion::Track above;
            above.id = 3;
            above.clips.push_back(jet);
            rockets.tracks.push_back(above);
            rockets.tracks.change(0).clips[0].particles.from = 12;
            burstAt(births(rockets), times);
            // A clip that starts later hears only what plays while it is there.
            auto later = project;
            later.tracks.change(0).clips[0].start = 2.5;
            later.tracks.change(0).clips[0].duration = 3;
            burstAt(births(later), {0, .5, 1, 1.5, 2, 2.5, 3});
            // As it was, without the modulator.
            auto alone = project;
            alone.routes.clear();
            burstAt(births(alone), {0});
            // Loudness sets nothing off; it is only how many there are.
            auto loud = project;
            loud.modulators[0].shape.follows = motion::MusicFollows::loudness;
            burstAt(births(loud), {0});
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
    // A square on one track and a clip of particles on the next.
    static motion::Project beside(double seconds) {
        motion::Project project;
        project.duration = seconds;
        auto square = std::make_shared<motion::Asset>();
        square->id = 8;
        square->name = "Square";
        square->extension = ".svg";
        const juce::String drawn = R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 100 100"><path d="M10 10H90V90H10Z" fill="none" stroke="black"/></svg>)";
        square->data.append(drawn.toRawUTF8(), drawn.getNumBytesAsUTF8());
        motion::decodeAsset(*square);
        project.assets = {motion::test::generatorAsset(1, "particles"), square};
        motion::Track first, second;
        first.id = 2;
        first.clips.push_back(motion::Document::makeClip(10, *square, 0, seconds));
        first.clips[0].start = 0;
        first.clips[0].duration = seconds;
        second.id = 3;
        second.clips.push_back(motion::Document::makeClip(11, *project.assets[0], 0, seconds));
        project.tracks.push_back(first);
        project.tracks.push_back(second);
        return project;
    }
    // A clip of particles that last a moment, set off by the kicks of a song.
    static motion::Project playing(const std::vector<std::pair<double, float>>& kicks, double seconds) {
        motion::Project project;
        project.duration = seconds;
        project.frameRate = 60;
        std::vector<float> samples(static_cast<std::size_t>(seconds * 24000));
        for (const auto& [at, level] : kicks) { motion::test::addKick(samples, at, level); }
        const auto song = motion::test::songAsset(9, samples);
        project.assets = {motion::test::generatorAsset(1, "particles"), song};
        auto shown = motion::test::trackOf(2, 11, *project.assets[0], seconds);
        shown.clips[0].properties["particles.lasts"] = motion::Curve(.2);
        shown.clips[0].properties["particles.tail"] = motion::Curve(0);
        shown.clips[0].properties["particles.many"] = motion::Curve(10);
        project.tracks.push_back(shown);
        project.tracks.push_back(motion::test::trackOf(4, 5, *song, seconds));
        motion::Modulation hits;
        hits.waveform = motion::ModulationWaveform::soundtrack;
        hits.follows = motion::MusicFollows::hits;
        project.modulators.push_back({20, "Hits", hits});
        project.routes.push_back({21, 20, 11, "particles.many", 42, motion::ModulationMode::add});
        return project;
    }
};

static MotionParticlesTest motionParticlesTest;
