#include <JuceHeader.h>
#include "../Source/motion/render/SampleClock.h"
#include <set>
#include <chrono>
#include <random>
#include "../Source/motion/export/SignalExporter.h"

class MotionBeamRendererTest : public juce::UnitTest {
public:
    MotionBeamRendererTest() : juce::UnitTest("Motion beam renderer", "Motion") {}

    static bool dark(const osci::Point& point) { return point.r == 0 && point.g == 0 && point.b == 0; }
    static double distance(const osci::Point& a, const osci::Point& b) { return std::hypot(a.x - b.x, a.y - b.y); }

    static std::shared_ptr<motion::Asset> polygon(motion::Id id, std::vector<osci::Point> corners, bool close = true) {
        if (close) { corners.push_back(corners.front()); }
        std::vector<std::unique_ptr<osci::Shape>> lines;
        for (std::size_t i = 1; i < corners.size(); ++i) { lines.push_back(std::make_unique<osci::Line>(corners[i - 1], corners[i])); }
        auto asset = std::make_shared<motion::Asset>();
        asset->id = id;
        asset->source = std::make_shared<motion::PreparedSource>(std::vector<std::shared_ptr<const motion::PreparedDrawing>> {std::make_shared<motion::PreparedDrawing>(std::move(lines))}, 30.0);
        return asset;
    }
    static std::shared_ptr<motion::Asset> square(motion::Id id, float half) {
        return polygon(id, {{-half, -half}, {half, -half}, {half, half}, {-half, half}});
    }
    // Many disconnected strokes, like typeset text.
    static std::shared_ptr<motion::Asset> strokes(motion::Id id, int count) {
        std::vector<std::unique_ptr<osci::Shape>> lines;
        for (int i = 0; i < count; ++i) {
            const auto x = -0.3f + 0.6f * static_cast<float>(i) / static_cast<float>(count);
            lines.push_back(std::make_unique<osci::Line>(osci::Point(x, -0.05f), osci::Point(x + 0.004f, 0.05f)));
        }
        auto asset = std::make_shared<motion::Asset>();
        asset->id = id;
        asset->source = std::make_shared<motion::PreparedSource>(std::vector<std::shared_ptr<const motion::PreparedDrawing>> {std::make_shared<motion::PreparedDrawing>(std::move(lines))}, 30.0);
        return asset;
    }
    struct Layer { std::shared_ptr<motion::Asset> asset; double x = 0, y = 0, opacity = 100, beam = 1; };
    static motion::Project project(const std::vector<Layer>& layers, double duration = 2) {
        motion::Project result;
        result.duration = duration;
        motion::Id id = 1000;
        for (const auto& layer : layers) {
            if (std::none_of(result.assets.begin(), result.assets.end(), [&](const auto& a) { return a->id == layer.asset->id; })) {
                result.assets.push_back(layer.asset);
            }
            motion::Clip clip;
            clip.id = ++id; clip.asset = layer.asset->id; clip.duration = duration;
            clip.properties["position.x"] = motion::Curve(layer.x);
            clip.properties["position.y"] = motion::Curve(layer.y);
            clip.properties["opacity"] = motion::Curve(layer.opacity);
            clip.properties["beam"] = motion::Curve(layer.beam);
            motion::Track track;
            track.id = ++id;
            track.insert(clip, motion::Tempo(120));
            result.tracks.push_back(track);
        }
        return result;
    }
    // One whole cycle, played from its first sample.
    static std::vector<osci::Point> cycle(const motion::PreparedComposition& composition, double rate, std::int64_t cycleIndex, motion::BeamRenderer& beam) {
        const auto first = motion::BeamRenderer::cycleStart(cycleIndex, rate, composition.beamRate);
        const auto end = motion::BeamRenderer::cycleStart(cycleIndex + 1, rate, composition.beamRate);
        std::vector<osci::Point> points;
        for (auto index = first; index < end; ++index) { points.push_back(beam.sample(composition, index / rate, index, rate, true, 1)); }
        return points;
    }
    // Lit samples owned by the draw segment whose clip sits at position.x == x.
    static int litNear(const std::vector<osci::Point>& points, float x, float radius) {
        return static_cast<int>(std::count_if(points.begin(), points.end(), [&](const auto& p) { return !dark(p) && std::abs(p.x - x) < radius; }));
    }
    // The renderer's jump length: doubles from the float endpoints.
    static double jump(const osci::Point& a, const osci::Point& b) {
        const auto dx = static_cast<double>(a.x) - b.x, dy = static_cast<double>(a.y) - b.y;
        return std::sqrt(dx * dx + dy * dy);
    }
    // Total dark travel of the current plan, including the return jump.
    static double travelled(const motion::BeamRenderer& beam) {
        double total = 0;
        for (const auto& segment : beam.plannedSegments()) {
            if (segment.kind == motion::BeamRenderer::Kind::move) { total += jump(segment.from, segment.to); }
        }
        return total;
    }

    void runTest() override {
        beginTest("The beam draws at the Scope's frequency, whatever the frame rate, on a fixed grid of cycles");
        {
            auto drawn = project({{square(1, .1f), 0}});
            drawn.frameRate = 24;
            expectEquals(motion::PreparedComposition(drawn).beamRate, 60.0);
            drawn.beam.properties["frequency"] = motion::Curve(137.5);
            const motion::PreparedComposition composition(drawn);
            expectEquals(composition.beamRate, 137.5);
            expect(composition.steadyBeamRate);
        }
        for (const double rate : {44100.0, 47999.0, 48000.0, 192000.0}) {
            for (std::int64_t index : {0ll, 1ll, 799ll, 800ll, 801ll, 123456ll, 9999999ll}) {
                const auto cycle = motion::BeamRenderer::cycleOf(index, rate, 60);
                expect(motion::BeamRenderer::cycleStart(cycle, rate, 60) <= index && index < motion::BeamRenderer::cycleStart(cycle + 1, rate, 60));
            }
        }

        beginTest("A keyed frequency sets each cycle's length where the cycle starts");
        {
            auto keyed = project({{square(1, .1f), 0}});
            auto& frequency = keyed.beam.properties["frequency"];
            frequency.setKey({0, 50, motion::Interpolation::hold});
            frequency.setKey({1, 200, motion::Interpolation::hold});
            const double rate = 48000;
            const motion::PreparedComposition composition(keyed, rate);
            expect(!composition.steadyBeamRate);
            motion::BeamRenderer beam;
            // A second at 50 Hz, then a second at 200 Hz: about 50 and 200 plans.
            for (std::int64_t index = 0; index < 48000; ++index) { beam.sample(composition, index / rate, index, rate, true, 1); }
            const auto slow = beam.plansMade();
            for (std::int64_t index = 48000; index < 96000; ++index) { beam.sample(composition, index / rate, index, rate, true, 1); }
            const auto fast = beam.plansMade() - slow;
            expect(slow >= 49 && slow <= 51, juce::String(static_cast<juce::int64>(slow)) + " cycles at 50 Hz");
            expect(fast >= 199 && fast <= 201, juce::String(static_cast<juce::int64>(fast)) + " cycles at 200 Hz");
        }

        beginTest("Off normal speed, each beam cycle still plans once");
        {
            const auto shape = square(1, .1f);
            const motion::PreparedComposition composition(project({{shape, -.6}, {shape, .6}}), 48000);
            for (const double speed : {0.25, 0.5, 1.0, 2.0, 4.0}) {
                motion::BeamRenderer beam;
                double carry = 0;
                std::int64_t timeline = 0;
                const std::int64_t samples = 48000;
                for (std::int64_t index = 0; index < samples; ++index) {
                    beam.sample(composition, static_cast<double>(timeline) / 48000, index, 48000, true, 1, nullptr, speed);
                    timeline = motion::advancePlayhead(timeline, speed, carry, 0, 0, 1000000000).sample;
                }
                const auto cycles = static_cast<double>(samples) / (48000.0 / composition.beamRate);
                expect(static_cast<double>(beam.plansMade()) <= cycles + 2, "at " + juce::String(speed) + "x: " + juce::String(static_cast<juce::int64>(beam.plansMade())) + " plans for " + juce::String(cycles) + " cycles");
            }
        }

        beginTest("Lit neighbours are always spatially continuous; every jump is dark on both sides");
        {
            const auto shape = square(1, .1f);
            const auto layers = project({{shape, -.6}, {shape, .6}, {shape, 0, .6}, {shape, 0, -.6, .5}});
            for (const double rate : {44100.0, 48000.0, 96000.0, 192000.0}) {
                const motion::PreparedComposition composition(layers, rate);
                motion::BeamRenderer beam;
                int visibleJumps = 0;
                osci::Point previous;
                for (std::int64_t index = 0; index < static_cast<std::int64_t>(rate / 4); ++index) {
                    const auto point = beam.sample(composition, index / rate, index, rate, true, 1);
                    if (index > 0 && !dark(point) && !dark(previous) && distance(point, previous) > 0.05) { ++visibleJumps; }
                    previous = point;
                }
                expectEquals(visibleJumps, 0, "at " + juce::String(rate) + " Hz");
            }
        }

        beginTest("Closed vector outlines close and keep every corner lit");
        {
            const auto composition = motion::PreparedComposition(project({{square(1, .25f)}}), 48000);
            motion::BeamRenderer beam;
            const auto points = cycle(composition, 48000, 3, beam);
            std::vector<osci::Point> lit;
            std::copy_if(points.begin(), points.end(), std::back_inserter(lit), [](const auto& p) { return !dark(p); });
            expect(lit.size() > 500, "A single layer receives most of the cycle: " + juce::String(static_cast<int>(lit.size())));
            expect(distance(lit.front(), lit.back()) < 1e-4, "The outline closes");
            for (const osci::Point corner : {osci::Point(-.25f, -.25f), osci::Point(.25f, -.25f), osci::Point(.25f, .25f), osci::Point(-.25f, .25f)}) {
                expect(std::any_of(lit.begin(), lit.end(), [&](const auto& p) { return distance(p, corner) < 1e-4; }), "corner lit");
            }
            const auto darkAtOrigin = std::count_if(points.begin(), points.end(), [](const auto& p) { return dark(p) && std::abs(p.x) < 1e-3 && std::abs(p.y) < 1e-3; });
            expectEquals(static_cast<int>(darkAtOrigin), 0, "Idle and dwell samples hold on the path, never at the origin");
        }

        beginTest("Budgets follow projected length so layers share brightness per unit length");
        {
            const motion::PreparedComposition composition(project({{square(1, .2f), -.5}, {square(2, .1f), .5}}), 48000);
            motion::BeamRenderer beam;
            const auto points = cycle(composition, 48000, 5, beam);
            const auto big = litNear(points, -.5f, .3f), little = litNear(points, .5f, .2f);
            expect(little > 0);
            expectWithinAbsoluteError(static_cast<double>(big) / little, 2.0, 0.15);
        }

        beginTest("Stroke-heavy drawings are budgeted by their true length, not their probe continuity");
        {
            // 60 strokes of height ~0.1 have the same drawn length (6.0) as a square of half 0.75.
            const motion::PreparedComposition composition(project({{strokes(1, 60), 0, .5}, {square(2, .75f), 0, -.2}}), 192000);
            motion::BeamRenderer beam;
            cycle(composition, 192000, 3, beam);
            std::vector<std::int64_t> counts;
            for (const auto& segment : beam.plannedSegments()) {
                if (segment.kind == motion::BeamRenderer::Kind::draw) { counts.push_back(segment.count); }
            }
            expectEquals(static_cast<int>(counts.size()), 2);
            if (counts.size() == 2) {
                const auto ratio = static_cast<double>(std::max(counts[0], counts[1])) / static_cast<double>(std::min(counts[0], counts[1]));
                expect(ratio < 1.1, "equal drawn lengths get equal budgets: " + juce::String(counts[0]) + " vs " + juce::String(counts[1]));
            }
        }

        beginTest("A drawing of many tiny turns is drawn no brighter for its length than the rest");
        {
            // A zigzag of 1500 tiny turns (a mirror's view of a detailed scene, shrunk
            // small): its corners alone would take half the cycle for a seventh of the length.
            std::vector<osci::Point> zigzag;
            for (int i = 0; i <= 1500; ++i) { zigzag.emplace_back(-.05f + .1f * static_cast<float>(i) / 1500, i % 2 == 0 ? 0.0f : .0005f); }
            const motion::PreparedComposition composition(project({{polygon(1, zigzag, false), .5}, {square(2, .5f), -.4}}), 192000);
            motion::BeamRenderer beam;
            cycle(composition, 192000, 3, beam);
            // How bright each is: its samples, as bright as it is drawn.
            double tiny = 0, big = 0;
            for (const auto& segment : beam.plannedSegments()) {
                if (segment.kind != motion::BeamRenderer::Kind::draw) { continue; }
                (segment.clip == &composition.clips[0] ? tiny : big) += static_cast<double>(segment.count) * segment.gain;
            }
            const auto tinyLength = 1500 * std::hypot(.1 / 1500, .0005), bigLength = 4.0;
            const auto ratio = (tiny / tinyLength) / (big / bigLength);
            expect(ratio < 1.6, "as bright by length: " + juce::String(ratio, 2) + "x (" + juce::String(tiny, 0) + " for the zigzag, " + juce::String(big, 0) + " for the square)");
        }

        beginTest("An XY-only scope's beam never holds still, and every sample is as bright");
        {
            auto made = project({{square(1, .2f), -.5}, {square(2, .2f), .5}});
            made.scope = {12, 0, 5, true};
            const motion::PreparedComposition composition(made, 192000);
            motion::BeamRenderer beam;
            const auto points = cycle(composition, 192000, 3, beam);
            int holds = 0, longestMove = 0;
            for (const auto& segment : beam.plannedSegments()) {
                holds += segment.kind == motion::BeamRenderer::Kind::hold && segment.count > 0 ? 1 : 0;
                if (segment.kind == motion::BeamRenderer::Kind::move) { longestMove = std::max(longestMove, static_cast<int>(segment.count)); }
            }
            expectEquals(holds, 0, "no dwell or settle: holding still would draw a dot");
            expectEquals(longestMove, 1, "with no travel time, a jump is one sample");
            int dim = 0;
            for (const auto& point : points) { dim += std::abs(std::max({point.r, point.g, point.b}) - 1.0f) > 1.0e-4f ? 1 : 0; }
            expectEquals(dim, 0, "every sample, jumps too, at full brightness, as the scope will show it");
        }

        beginTest("An XY-only scope shows nothing where nothing is drawn");
        {
            auto made = project({{square(1, .2f), 0, 0, 0}});
            made.scope.xyOnly = true;
            const motion::PreparedComposition composition(made, 48000);
            motion::BeamRenderer beam;
            int lit = 0;
            for (const auto& point : cycle(composition, 48000, 3, beam)) { lit += dark(point) ? 0 : 1; }
            expectEquals(lit, 0, "a hidden clip leaves the beam dark, not a dot burning in the middle");
        }

        beginTest("On an XY-only scope a coloured clip is drawn in its hue, its jumps too, and fills the cycle");
        {
            auto made = project({{square(1, .2f), -.5, 0, 100, 2}, {square(2, .2f), .5}});
            made.scope = {12, 30, 5, true};
            for (const auto& [name, value] : {std::pair {"colour.hue", 15.0}, std::pair {"colour.saturation", 100.0}, std::pair {"colour.brightness", 100.0}}) {
                made.tracks.change(0).clips[0].properties[name] = motion::Curve(value);
                made.tracks.change(1).clips[0].properties[name] = motion::Curve(value);
            }
            const motion::PreparedComposition composition(made, 192000);
            motion::BeamRenderer beam;
            const auto points = cycle(composition, 192000, 3, beam);
            int wrong = 0;
            for (const auto& point : points) { wrong += std::abs(point.r - 1) > 1.0e-4f || std::abs(point.g - .25f) > 1.0e-4f || point.b != 0 ? 1 : 0; }
            expectEquals(wrong, 0, "every sample in the clips' hue at full brightness");
            std::int64_t drawn = 0;
            for (const auto& segment : beam.plannedSegments()) { drawn += segment.count; }
            expectEquals(drawn, static_cast<std::int64_t>(points.size()), "the plan fills the cycle exactly, Beam 2 and all");
            // No two samples in a row at one place: a blank one at a stroke's
            // end would sit on the lit one beside it and draw a dot.
            int doubled = 0;
            for (std::size_t index = 0; index < points.size(); ++index) {
                const auto& previous = points[(index + points.size() - 1) % points.size()];
                doubled += points[index].x == previous.x && points[index].y == previous.y ? 1 : 0;
            }
            expectEquals(doubled, 0, "no sample doubled up into a bead");
        }

        beginTest("On an XY-only scope the beam's jumps are in the colour it draws, tinted by the composition's effects too");
        {
            auto made = project({{square(1, .2f), -.5}, {square(2, .2f), .5}});
            made.scope = {12, 30, 5, true};
            for (std::size_t track = 0; track < 2; ++track) {
                made.tracks.change(track).clips[0].properties["colour.hue"] = motion::Curve(15);
                made.tracks.change(track).clips[0].properties["colour.saturation"] = motion::Curve(100);
            }
            auto shift = motion::makeEffect(9100, *motion::effectDefinition("colour"));
            shift.properties["hue"] = motion::Curve(120);
            made.effects.push_back(shift);
            const motion::PreparedComposition composition(made, 192000);
            motion::BeamRenderer beam;
            std::set<std::array<int, 3>> hues;
            for (const auto& point : cycle(composition, 192000, 3, beam)) { hues.insert({juce::roundToInt(point.r * 1000), juce::roundToInt(point.g * 1000), juce::roundToInt(point.b * 1000)}); }
            expectEquals(static_cast<int>(hues.size()), 1, "one hue: the shifted one, drawn and jumping alike, with no samples to spare");
        }

        beginTest("On an XY-only scope, opacity takes beam time instead of dimming");
        {
            auto made = project({{square(1, .2f), -.5, 0, 50}, {square(2, .2f), .5}});
            made.scope.xyOnly = true;
            const motion::PreparedComposition composition(made, 192000);
            motion::BeamRenderer beam;
            cycle(composition, 192000, 3, beam);
            std::int64_t half = 0, whole = 0;
            for (const auto& segment : beam.plannedSegments()) {
                if (segment.kind != motion::BeamRenderer::Kind::draw) { continue; }
                (segment.clip == &composition.clips[0] ? half : whole) += segment.count;
            }
            const auto ratio = static_cast<double>(half) / static_cast<double>(whole);
            expect(std::abs(ratio - .5) < .05, "half as opaque, half the time: " + juce::String(ratio, 3));
        }

        beginTest("Opacity dims a layer through its colour; the beam time stays the same for every layer");
        {
            const auto shape = square(1, .15f);
            const motion::PreparedComposition full(project({{shape, -.5}, {shape, .5}}), 48000);
            const motion::PreparedComposition faded(project({{shape, -.5}, {shape, .5, 0, 50}}), 48000);
            motion::BeamRenderer a, b;
            const auto fullPoints = cycle(full, 48000, 7, a), fadedPoints = cycle(faded, 48000, 7, b);
            expectEquals(litNear(fadedPoints, -.5f, .3f), litNear(fullPoints, -.5f, .3f), "the other layer is untouched");
            expectEquals(litNear(fadedPoints, .5f, .3f), litNear(fullPoints, .5f, .3f), "the faded layer keeps its samples");
            const auto brightness = [](const std::vector<osci::Point>& points) {
                double total = 0;
                for (const auto& point : points) { if (std::abs(point.x - .5f) < .3f) { total += point.r + point.g + point.b; } }
                return total;
            };
            expectWithinAbsoluteError(brightness(fadedPoints) / brightness(fullPoints), 0.5, 0.01);
            const motion::PreparedComposition hidden(project({{shape, -.5}, {shape, .5, 0, 0}}), 48000);
            motion::BeamRenderer c;
            const auto hiddenPoints = cycle(hidden, 48000, 7, c);
            expectEquals(litNear(hiddenPoints, .5f, .3f), 0, "at 0% it is not drawn");
            expect(litNear(hiddenPoints, -.5f, .3f) > litNear(fullPoints, -.5f, .3f), "and gives its beam time to the rest");
        }

        beginTest("Beam scales a layer's share of the cycle and takes the time from the others");
        {
            const auto shape = square(1, .15f);
            const motion::PreparedComposition even(project({{shape, -.5}, {shape, .5}}), 48000);
            const motion::PreparedComposition doubled(project({{shape, -.5}, {shape, .5, 0, 100, 2}}), 48000);
            motion::BeamRenderer a, b;
            const auto evenPoints = cycle(even, 48000, 7, a), doubledPoints = cycle(doubled, 48000, 7, b);
            const auto left = litNear(doubledPoints, -.5f, .3f), right = litNear(doubledPoints, .5f, .3f);
            expectWithinAbsoluteError(static_cast<double>(right) / left, 2.0, 0.05);
            expect(std::abs(left + right - litNear(evenPoints, -.5f, .3f) - litNear(evenPoints, .5f, .3f)) <= 4, "the cycle's drawing time stays the same");
        }

        beginTest("Beam has no floor: a layer can give up time below its complete-stroke budget");
        {
            const auto dense = strokes(1, 60);
            const motion::PreparedComposition starved(project({{dense, 0, .5, 100, .05}, {square(2, .5f), 0, -.2}}), 192000);
            motion::BeamRenderer beam;
            cycle(starved, 192000, 3, beam);
            std::int64_t denseCount = -1, minimum = dense->source->drawingAt(0)->minimumTraversalSamples();
            for (const auto& segment : beam.plannedSegments()) {
                if (segment.kind == motion::BeamRenderer::Kind::draw && segment.source == dense->source.get()) { denseCount = segment.count; }
            }
            expect(denseCount > 0 && denseCount < minimum, "drawn with " + juce::String(denseCount) + " of its " + juce::String(minimum) + " samples");
            const motion::PreparedComposition off(project({{dense, 0, .5, 100, 0}, {square(2, .5f), 0, -.2}}), 192000);
            motion::BeamRenderer offBeam;
            cycle(off, 192000, 3, offBeam);
            expectEquals(static_cast<int>(offBeam.plannedLayers()), 1, "at 0 it is left out");
        }

        beginTest("The editor can plan a cycle without sampling");
        {
            const auto shape = square(1, .15f);
            const motion::PreparedComposition composition(project({{shape, -.5}, {shape, .5, 0, 100, 3}}), 48000);
            motion::BeamRenderer beam;
            beam.planCycle(composition, 1, 48000);
            std::vector<std::int64_t> counts;
            for (const auto& segment : beam.plannedSegments()) {
                if (segment.kind == motion::BeamRenderer::Kind::draw) { counts.push_back(segment.count); }
            }
            expectEquals(static_cast<int>(counts.size()), 2);
            if (counts.size() == 2) { expectWithinAbsoluteError(static_cast<double>(std::max(counts[0], counts[1])) / std::min(counts[0], counts[1]), 3.0, 0.05); }
        }

        beginTest("Travel order visits nearby layers first");
        {
            const auto shape = square(1, .05f);
            const motion::PreparedComposition composition(project({{shape, -.8}, {shape, .8}, {shape, -.7}, {shape, .7}}), 48000);
            motion::BeamRenderer beam;
            cycle(composition, 48000, 2, beam);
            std::vector<float> order;
            for (const auto& segment : beam.plannedSegments()) {
                if (segment.kind == motion::BeamRenderer::Kind::draw) { order.push_back(segment.from.x); }
            }
            expectEquals(static_cast<int>(order.size()), 4);
            double travel = 0;
            for (std::size_t i = 1; i < order.size(); ++i) { travel += std::abs(order[i] - order[i - 1]); }
            expect(travel < 2.0, "Greedy order travels " + juce::String(travel) + " instead of 4.5 in document order");
        }

        beginTest("A window whose span grows from its own start is replanned, not left dark");
        {
            // One square, then forty more layers from the middle of the third
            // cycle: the fourth needs a two-cycle window aligned back to the
            // third, which was planned as one cycle.
            std::vector<Layer> list {{square(1, .1f)}};
            for (int index = 0; index < 40; ++index) { list.push_back({strokes(static_cast<motion::Id>(10 + index), 6), -.5 + .025 * index, .2}); }
            auto layers = project(list);
            const double rate = 48000;
            const motion::PreparedComposition probe(layers, rate);
            const auto start = static_cast<double>(motion::BeamRenderer::cycleStart(2, rate, probe.beamRate) + motion::BeamRenderer::cycleStart(3, rate, probe.beamRate)) / 2 / rate;
            for (std::size_t track = 1; track < layers.tracks.size(); ++track) {
                auto& clip = layers.tracks.change(track).clips[0];
                clip.start = start;
                clip.duration = layers.duration - start;
            }
            const motion::PreparedComposition composition(layers, rate);
            motion::BeamRenderer beam;
            for (std::int64_t index = 0; index < 6; ++index) {
                const auto points = cycle(composition, rate, index, beam);
                expect(std::any_of(points.begin(), points.end(), [](const auto& point) { return !dark(point); }), "cycle " + juce::String(index) + " has light");
            }
        }

        beginTest("Random access, sequential playback and signal export are sample-identical");
        for (const auto& profile : {motion::ScopeProfile{}, motion::scopeProfilePresets[1].profile, motion::ScopeProfile{37.5, 55.25, 20}}) {
            const auto shape = square(1, .1f);
            auto layers = project({{shape, -.4}, {strokes(2, 12), .2, .3}, {shape, .5, -.4, .7}, {strokes(3, 5), -.6, -.5}, {shape, .1, .6}});
            layers.frameRate = 24;
            layers.scope = profile;
            layers.tracks.change(0).clips[0].properties["position.x"].setKey({0, -.4, motion::Interpolation::linear});
            layers.tracks.change(0).clips[0].properties["position.x"].setKey({2, .4, motion::Interpolation::linear});
            const double rate = 44100;
            const motion::PreparedComposition composition(layers, rate);
            const auto label = "profile " + juce::String(profile.dwellMicros) + "/" + juce::String(profile.travelMicrosPerUnit) + "/" + juce::String(profile.settleMicros);
            expectEquals(composition.beamRate, 60.0);
            motion::BeamRenderer sequential;
            std::vector<osci::Point> reference;
            for (std::int64_t index = 0; index < 20000; ++index) { reference.push_back(sequential.sample(composition, index / rate, index, rate, true, 1)); }
            std::mt19937 random(7);
            motion::BeamRenderer jumping;
            int differences = 0;
            for (int trial = 0; trial < 400; ++trial) {
                const auto index = static_cast<std::int64_t>(random() % reference.size());
                const auto point = jumping.sample(composition, index / rate, index, rate, true, 1);
                if (point.x != reference[index].x || point.y != reference[index].y || point.r != reference[index].r) { ++differences; }
            }
            expectEquals(differences, 0, label);
            juce::TemporaryFile exported(".wav");
            const std::atomic<bool> cancel{false};
            const auto result = motion::SignalExporter::write(composition, exported.getFile(), rate, cancel);
            expect(result.wasOk(), result.getErrorMessage());
            juce::WavAudioFormat format;
            std::unique_ptr<juce::AudioFormatReader> reader(format.createReaderFor(exported.getFile().createInputStream().release(), true));
            expect(reader != nullptr);
            if (reader != nullptr) {
                juce::AudioBuffer<float> samples(5, static_cast<int>(reference.size()));
                expect(reader->read(samples.getArrayOfWritePointers(), 5, 0, samples.getNumSamples()));
                int mismatches = 0;
                for (int i = 0; i < samples.getNumSamples(); ++i) {
                    const auto& p = reference[static_cast<std::size_t>(i)];
                    if (samples.getSample(0, i) != p.x || samples.getSample(1, i) != p.y || samples.getSample(2, i) != p.r) { ++mismatches; }
                }
                expectEquals(mismatches, 0, label);
            }
        }

        beginTest("Scope profiles set dwell, settle and travel samples");
        {
            const auto shape = square(1, .02f);
            const auto nan = std::numeric_limits<double>::quiet_NaN();
            for (const auto& profile : {motion::ScopeProfile{}, motion::scopeProfilePresets[1].profile, motion::scopeProfilePresets[2].profile, motion::ScopeProfile{0, 0, 0}, motion::ScopeProfile{nan, 30, 0}}) {
                // Invalid profiles fall back to the analog scope defaults.
                const auto effective = profile.valid() ? profile : motion::ScopeProfile{};
                const auto label = "profile " + juce::String(profile.dwellMicros) + "/" + juce::String(profile.travelMicrosPerUnit) + "/" + juce::String(profile.settleMicros);
                for (const double rate : {48000.0, 192000.0}) {
                    auto layers = project({{shape, -.5}, {shape, .5}});
                    layers.scope = profile;
                    const motion::PreparedComposition composition(layers, rate);
                    motion::BeamRenderer beam;
                    cycle(composition, rate, 3, beam);
                    const auto dwell = std::max<std::int64_t>(1, std::llround(effective.dwellMicros / 1.0e6 * rate));
                    const auto settle = static_cast<std::int64_t>(std::llround(effective.settleMicros / 1.0e6 * rate));
                    const auto travel = [&](const motion::BeamRenderer::Segment& move) {
                        return std::max<std::int64_t>(1, static_cast<std::int64_t>(std::ceil(jump(move.from, move.to) * (effective.travelMicrosPerUnit / 1.0e6) * rate)));
                    };
                    const auto segments = beam.plannedSegments();
                    using Kind = motion::BeamRenderer::Kind;
                    expect(segments.size() >= 8, label);
                    if (segments.size() < 8) { continue; }
                    // Arrive and settle, draw, dwell, jump, arrive and settle, draw, dwell, return.
                    const std::array<Kind, 8> kinds {Kind::hold, Kind::draw, Kind::hold, Kind::move, Kind::hold, Kind::draw, Kind::hold, Kind::move};
                    for (std::size_t i = 0; i < kinds.size(); ++i) { expect(segments[i].kind == kinds[i], label + " segment " + juce::String(static_cast<int>(i))); }
                    expectEquals(segments[0].count, dwell + settle, label + " arrival");
                    expectEquals(segments[2].count, dwell, label + " departure");
                    expectEquals(segments[4].count, dwell + settle, label + " arrival after the jump");
                    expectEquals(segments[6].count, dwell, label + " final departure");
                    expectWithinAbsoluteError(jump(segments[3].from, segments[3].to), 1.0, 1e-6, label);
                    expectEquals(segments[3].count, travel(segments[3]), label + " jump");
                    expectEquals(segments[7].count, travel(segments[7]), label + " return");
                }
            }
            // Slow displays need more time per jump, so dense scenes have fewer
            // samples left to draw with.
            std::vector<Layer> dense;
            for (int i = 0; i < 20; ++i) { dense.push_back({strokes(static_cast<motion::Id>(i + 1), 60), (i % 5) * .4 - .8, (i / 5) * .4 - .6}); }
            auto slow = project(dense), fast = project(dense);
            slow.scope = motion::scopeProfilePresets[1].profile;
            fast.scope = motion::scopeProfilePresets[2].profile;
            motion::BeamRenderer slowBeam, fastBeam;
            const auto litOf = [](const std::vector<osci::Point>& points) { return std::count_if(points.begin(), points.end(), [](const auto& p) { return !dark(p); }); };
            const auto slowLit = litOf(cycle(motion::PreparedComposition(slow, 192000), 192000, 0, slowBeam));
            const auto fastLit = litOf(cycle(motion::PreparedComposition(fast, 192000), 192000, 0, fastBeam));
            expect(slowLit < fastLit, "laser " + juce::String(slowLit) + " lit samples vs fast " + juce::String(fastLit));
        }

        beginTest("Tour improvement never lengthens the greedy tour and shortens a greedy trap");
        {
            // Nearest-neighbour takes the close pair first and must cross back.
            const auto shape = square(1, .02f);
            const motion::PreparedComposition trap(project({{shape, 0, 0}, {shape, .3, 0}, {shape, .35, .3}, {shape, -.3, .05}, {shape, .65, 0}}), 48000);
            motion::BeamRenderer greedy, improved;
            greedy.setOrderImprovement(false);
            cycle(trap, 48000, 2, greedy);
            cycle(trap, 48000, 2, improved);
            logMessage("Greedy trap travel: greedy " + juce::String(travelled(greedy), 4) + ", improved " + juce::String(travelled(improved), 4));
            expectWithinAbsoluteError(travelled(greedy), 2.2839, 1e-3);
            expectWithinAbsoluteError(travelled(improved), 2.0748, 1e-3);
            std::mt19937 random(11);
            const auto uniform = [&random] { return static_cast<double>(random() % 20001) / 10000.0 - 1.0; };
            double greedyTotal = 0, improvedTotal = 0;
            int shorter = 0, longer = 0, scenes = 0;
            for (int scene = 0; scene < 40; ++scene) {
                const auto count = 3 + static_cast<int>(random() % 30);
                std::vector<Layer> layers;
                for (int i = 0; i < count; ++i) {
                    // Open strokes, so direction matters as well as order.
                    const auto x = uniform() * .8;
                    const auto y = uniform() * .8;
                    const auto dx = static_cast<float>(uniform() * .25);
                    const auto dy = static_cast<float>(uniform() * .25);
                    layers.push_back({polygon(static_cast<motion::Id>(i + 1), {{0, 0}, {dx, dy}}, false), x, y});
                }
                const motion::PreparedComposition composition(project(layers), 48000);
                motion::BeamRenderer before, after;
                before.setOrderImprovement(false);
                cycle(composition, 48000, 1, before);
                cycle(composition, 48000, 1, after);
                if (before.plannedLayers() != after.plannedLayers()) { continue; }
                ++scenes;
                greedyTotal += travelled(before);
                improvedTotal += travelled(after);
                if (travelled(after) > travelled(before) + 1e-6) { ++longer; }
                if (travelled(after) < travelled(before) - 1e-6) { ++shorter; }
            }
            logMessage("Random stroke scenes: greedy travel " + juce::String(greedyTotal, 2) + ", improved " + juce::String(improvedTotal, 2)
                + " (" + juce::String(100.0 * (1.0 - improvedTotal / greedyTotal), 1) + "% shorter); shorter in " + juce::String(shorter) + " of " + juce::String(scenes));
            expectEquals(scenes, 40, "every scene keeps all of its layers");
            expectEquals(longer, 0);
            expect(shorter >= 30);
        }

        beginTest("Twenty dense text-like layers all stay visible every cycle");
        {
            std::vector<Layer> layers;
            for (int i = 0; i < 20; ++i) { layers.push_back({strokes(static_cast<motion::Id>(i + 1), 60), (i % 5) * .4 - .8, (i / 5) * .4 - .6}); }
            for (const double rate : {48000.0, 192000.0}) {
                const motion::PreparedComposition composition(project(layers), rate);
                motion::BeamRenderer beam;
                std::vector<int> drawn(layers.size(), 0);
                double worstLit = 1;
                for (std::int64_t c = 0; c < 16; ++c) {
                    const auto points = cycle(composition, rate, c, beam);
                    const auto lit = std::count_if(points.begin(), points.end(), [](const auto& p) { return !dark(p); });
                    worstLit = std::min(worstLit, static_cast<double>(lit) / points.size());
                    for (std::size_t i = 0; i < layers.size(); ++i) {
                        drawn[i] += static_cast<int>(std::count_if(points.begin(), points.end(), [&](const auto& p) {
                            return !dark(p) && std::abs(p.x - layers[i].x) < .31 && std::abs(p.y - layers[i].y) < .06;
                        }));
                    }
                }
                logMessage("Dense layers at " + juce::String(rate) + " Hz" + (beam.plannedSimplified() ? juce::String(" simplified") : juce::String()) + "; worst lit fraction " + juce::String(worstLit, 3));
                expect(worstLit > 0.3, "every cycle stays mostly lit");
                expect(std::all_of(drawn.begin(), drawn.end(), [](int count) { return count > 180; }), "every layer draws its complete strokes");
            }
        }

        beginTest("Oversized content is drawn whole in every cycle, simplified, never split across cycles");
        for (const int count : {1, 2, 3}) {
            std::vector<Layer> layers;
            for (int i = 0; i < count; ++i) { layers.push_back({strokes(static_cast<motion::Id>(i + 1), 400), i * .5 - .5}); }
            const motion::PreparedComposition composition(project(layers), 48000);
            motion::BeamRenderer beam;
            for (std::int64_t c = 0; c < 12; ++c) {
                const auto points = cycle(composition, 48000, c, beam);
                const auto lit = std::count_if(points.begin(), points.end(), [](const auto& p) { return !dark(p); });
                expect(lit > 0, juce::String(count) + " oversized layers, cycle " + juce::String(c) + " is lit");
                expect(beam.plannedSimplified(), "it is simplified to fit");
                expectEquals(static_cast<int>(beam.plannedLayers()), count, "every layer is drawn in it");
            }
        }

        beginTest("Animated sources change frame only between cycles");
        {
            std::vector<motion::PointSample> points;
            for (int frame = 0; frame < 2; ++frame) {
                for (int i = 0; i < 16; ++i) {
                    const auto angle = i / 16.0f * juce::MathConstants<float>::twoPi;
                    points.push_back({frame * .5f + .1f * std::cos(angle), .1f * std::sin(angle), 0, 1, 1, 1});
                }
            }
            auto asset = std::make_shared<motion::Asset>();
            asset->id = 1;
            asset->source = std::make_shared<motion::PreparedSource>(motion::PreparedPointFrames::create(45, 2, 16, std::move(points)).source);
            const motion::PreparedComposition composition(project({{asset}}), 48000);
            motion::BeamRenderer beam;
            for (std::int64_t c = 0; c < 60; ++c) {
                const auto samples = cycle(composition, 48000, c, beam);
                bool left = false, right = false;
                for (const auto& p : samples) {
                    if (dark(p)) { continue; }
                    (p.x > .25f ? right : left) = true;
                }
                expect(left != right, "cycle " + juce::String(c) + " draws exactly one frame");
            }
        }

        beginTest("Geometry through the camera plane never streaks or parks lit at the origin");
        {
            auto layers = project({{square(1, .5f)}});
            motion::Camera camera;
            camera.id = 50;
            // The camera flies through the square: some cycles place it behind the lens.
            camera.properties["position.z"] = motion::Curve(1.0);
            camera.properties["position.z"].setKey({0, 1.0, motion::Interpolation::linear});
            camera.properties["position.z"].setKey({2, -1.0, motion::Interpolation::linear});
            layers.cameras = {camera};
            const motion::PreparedComposition composition(layers, 48000);
            motion::BeamRenderer beam;
            int huge = 0, litOrigin = 0;
            for (std::int64_t index = 0; index < 96000; ++index) {
                const auto p = beam.sample(composition, index / 48000.0, index, 48000, true, 1);
                if (std::abs(p.x) > motion::PreparedComposition::outputLimit || std::abs(p.y) > motion::PreparedComposition::outputLimit) { ++huge; }
                if (!dark(p) && p.x == 0 && p.y == 0) { ++litOrigin; }
            }
            expectEquals(huge, 0);
            expectEquals(litOrigin, 0);
        }

        beginTest("Soundtrack loudness modulation follows project time through clip clocks");
        {
            auto layers = project({{square(1, .1f)}}, 3);
            auto& clip = layers.tracks.change(0).clips[0];
            clip.start = .2; clip.duration = 2.5; clip.offset = 1; clip.rate = 2;
            clip.properties["position.x"].base = 0;
            motion::Modulator follower;
            follower.id = 96;
            follower.shape.waveform = motion::ModulationWaveform::soundtrack;
            layers.modulators.push_back(follower);
            motion::ModulationRoute route;
            route.id = 95; route.modulator = 96; route.target = clip.id; route.property = "position.x"; route.amount = .5;
            layers.routes.push_back(route);
            // One quiet second, then one loud second.
            std::vector<float> pcm(24000, 0.0f);
            for (std::size_t i = 8000; i < 16000; ++i) { pcm[i] = static_cast<float>(std::sin(i * .3) * .8); }
            const std::array<std::span<const float>, 1> channels {pcm};
            auto audio = std::make_shared<motion::Asset>();
            audio->id = 99; audio->name = "Beat"; audio->audio = motion::PreparedAudio::fromPlanar(8000, channels).audio;
            layers.assets.push_back(audio);
            motion::Clip sound; sound.id = 98; sound.asset = 99; sound.duration = 3;
            sound.properties["gain"] = motion::Curve(0); sound.properties["pan"] = motion::Curve(0);
            motion::Track track; track.id = 97; track.kind = motion::TrackKind::audio; track.clips = {sound};
            layers.tracks.push_back(track);
            const motion::PreparedComposition composition(layers, 48000);
            expect(composition.preparationError.isEmpty(), composition.preparationError);
            if (!composition.clips.empty()) {
                const auto& visual = composition.clips[0];
                const auto quiet = visual.processPoint({0, 0, 0, 1, 1, 1}, .6).x;
                const auto loud = visual.processPoint({0, 0, 0, 1, 1, 1}, 1.6).x;
                expectWithinAbsoluteError(quiet, 0.0f, .01f, "Silence leaves the keyed value");
                expect(loud > .4f, "Loudness pushes the value by up to the amount: " + juce::String(loud));
            }
        }

        beginTest("Soundtrack bands each follow their own part of the music");
        {
            // A second each of 60 Hz, 1 kHz and 9 kHz, the highs much quieter.
            const auto music = [](double time) {
                const auto [frequency, level] = time < 1 ? std::pair {60.0, .5} : time < 2 ? std::pair {1000.0, .5} : std::pair {9000.0, .05};
                const auto value = time >= 0 && time < 3 ? static_cast<float>(std::sin(2 * std::numbers::pi * frequency * time) * level) : 0.0f;
                return motion::PreparedAudio::Stereo {value, value};
            };
            const auto bands = motion::soundtrackBandEnvelopes(3, music);
            expect(bands[0] == nullptr, "All is built from the mix, not here");
            const auto level = [&](motion::ModulationBand band, double time) { return bands[static_cast<std::size_t>(band)]->at(time); };
            for (const auto [band, loud] : {std::pair {motion::ModulationBand::bass, .5}, std::pair {motion::ModulationBand::mids, 1.5}, std::pair {motion::ModulationBand::highs, 2.5}}) {
                const auto name = juce::String(motion::modulationBandNames[static_cast<std::size_t>(band)]);
                expect(level(band, loud) > .8, name + " hears its own second: " + juce::String(level(band, loud)));
                for (const auto other : {.5, 1.5, 2.5}) {
                    if (other != loud) { expect(level(band, other) < .15, name + " ignores " + juce::String(other) + " s: " + juce::String(level(band, other))); }
                }
            }
            // A steady bass note is a steady level, not its cycles.
            double low = 1, high = 0;
            for (double time = .3; time < .9; time += .001) {
                low = std::min(low, level(motion::ModulationBand::bass, time));
                high = std::max(high, level(motion::ModulationBand::bass, time));
            }
            expect(high - low < .1, "Bass ripple: " + juce::String(high - low));
            std::atomic<bool> cancel {true};
            const auto cancelled = motion::soundtrackBandEnvelopes(3, music, &cancel);
            expect(std::all_of(cancelled.bands.begin(), cancelled.bands.end(), [](const auto& envelope) { return envelope == nullptr; }));
        }

        beginTest("A bass modulator follows the bass and not the rest");
        {
            auto layers = project({{square(1, .1f)}}, 2);
            auto& clip = layers.tracks.change(0).clips[0];
            clip.properties["position.x"].base = 0;
            motion::Modulator kick;
            kick.id = 96;
            kick.shape.waveform = motion::ModulationWaveform::soundtrack;
            kick.shape.band = motion::ModulationBand::bass;
            layers.modulators.push_back(kick);
            motion::ModulationRoute route;
            route.id = 95; route.modulator = 96; route.target = clip.id; route.property = "position.x"; route.amount = .5;
            layers.routes.push_back(route);
            // One second of 60 Hz, then one of 6 kHz just as loud.
            std::vector<float> pcm(48000, 0.0f);
            for (std::size_t i = 0; i < pcm.size(); ++i) { pcm[i] = static_cast<float>(std::sin(2 * std::numbers::pi * (i < 24000 ? 60.0 : 6000.0) * i / 24000.0) * .8); }
            const std::array<std::span<const float>, 1> channels {pcm};
            auto audio = std::make_shared<motion::Asset>();
            audio->id = 99; audio->name = "Beat"; audio->audio = motion::PreparedAudio::fromPlanar(24000, channels).audio;
            layers.assets.push_back(audio);
            motion::Clip sound; sound.id = 98; sound.asset = 99; sound.duration = 2;
            sound.properties["gain"] = motion::Curve(0); sound.properties["pan"] = motion::Curve(0);
            motion::Track track; track.id = 97; track.kind = motion::TrackKind::audio; track.clips = {sound};
            layers.tracks.push_back(track);
            const motion::PreparedComposition composition(layers, 48000);
            expect(composition.preparationError.isEmpty(), composition.preparationError);
            if (!composition.clips.empty()) {
                const auto& visual = composition.clips[0];
                const auto bass = visual.processPoint({0, 0, 0, 1, 1, 1}, .5).x;
                const auto treble = visual.processPoint({0, 0, 0, 1, 1, 1}, 1.5).x;
                expect(bass > .4f, "The bass pushes the value by up to the amount: " + juce::String(bass));
                expect(treble < .05f, "The highs leave it: " + juce::String(treble));
            }
        }

        beginTest("Twenty-layer renderer throughput diagnostic");
        {
            std::vector<Layer> layers;
            for (int i = 0; i < 20; ++i) { layers.push_back({square(static_cast<motion::Id>(i + 1), .05f), i * .08 - .8, 0, 1}); }
            auto animated = project(layers);
            animated.tracks.changeAll([](motion::Track& track) {
                track.clips[0].properties["rotation.z"].setKey({0, 0, motion::Interpolation::linear});
                track.clips[0].properties["rotation.z"].setKey({2, 360, motion::Interpolation::linear});
            });
            const double rate = 192000;
            const motion::PreparedComposition composition(animated, rate);
            motion::BeamRenderer beam;
            double checksum = 0;
            const auto start = std::chrono::steady_clock::now();
            for (std::int64_t index = 0; index < static_cast<std::int64_t>(rate); ++index) {
                const auto p = beam.sample(composition, index / rate, index, rate, true, 1);
                checksum += p.x + p.r;
            }
            const auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            expect(std::isfinite(checksum));
            logMessage("20 animated layers, 1 s at 192 kHz: " + juce::String(seconds * 1000, 1) + " ms (" + juce::String(seconds * 100, 2) + "% of realtime)");
        }

        beginTest("Things that move are drawn in the same order from frame to frame, so none flickers");
        {
            // Two dozen short lines drifting past each other.
            std::mt19937 random(11);
            const auto uniform = [&random] { return static_cast<double>(random() % 20001) / 10000.0 - 1.0; };
            std::vector<Layer> layers;
            for (int i = 0; i < 24; ++i) { layers.push_back({polygon(static_cast<motion::Id>(i + 1), {{0, 0}, {.05f, .02f}}, false), 0, 0}); }
            auto moving = project(layers);
            for (std::size_t track = 0; track < moving.tracks.size(); ++track) {
                for (auto& clip : moving.tracks.change(track).clips) {
                    for (const auto* axis : {"position.x", "position.y"}) {
                        motion::Curve curve(0);
                        const auto from = uniform() * .8;
                        curve.setKey({0, from, motion::Interpolation::linear});
                        curve.setKey({1, from + uniform() * .5, motion::Interpolation::linear});
                        clip.properties[axis] = curve;
                    }
                }
            }
            const double rate = 192000;
            const motion::PreparedComposition composition(moving, rate);
            // How often one is drawn at quite another point of the frame than of the last.
            const auto jumps = [&](bool afresh) {
                motion::BeamRenderer beam;
                std::vector<double> last(composition.clips.size(), -1);
                int found = 0;
                for (int cycle = 0; cycle < 50; ++cycle) {
                    if (afresh) { beam.reset(); }
                    const auto first = motion::BeamRenderer::cycleStart(cycle, rate, composition.beamRate), end = motion::BeamRenderer::cycleStart(cycle + 1, rate, composition.beamRate);
                    std::vector<double> when(composition.clips.size(), -1);
                    for (auto index = first; index < end; ++index) {
                        const auto point = beam.sample(composition, static_cast<double>(index) / rate, index, rate, true, 1);
                        if (!(point.g > .2f)) { continue; }
                        std::size_t nearest = 0;
                        auto least = 100.0;
                        for (std::size_t clip = 0; clip < composition.clips.size(); ++clip) {
                            const auto at = composition.projectPoint(composition.clips[clip].processPoint(osci::Point(.025f, .01f, 0), static_cast<double>(first) / rate), static_cast<double>(first) / rate);
                            const auto away = std::hypot(at.x - point.x, at.y - point.y);
                            if (away < least) {
                                least = away;
                                nearest = clip;
                            }
                        }
                        if (when[nearest] < 0) { when[nearest] = static_cast<double>(index - first) / static_cast<double>(end - first); }
                    }
                    for (std::size_t clip = 0; clip < when.size(); ++clip) {
                        if (last[clip] >= 0 && when[clip] >= 0 && std::abs(when[clip] - last[clip]) > .2) { ++found; }
                    }
                    last = when;
                }
                return found;
            };
            const auto afresh = jumps(true), kept = jumps(false);
            logMessage("Drawn at another point of the frame: " + juce::String(afresh) + " times worked out afresh, " + juce::String(kept) + " kept");
            expect(afresh > 40 && kept < afresh / 4);
        }

        beginTest("Planning cost at the layer limit stays a small share of a cycle");
        {
            std::mt19937 random(5);
            const auto uniform = [&random] { return static_cast<double>(random() % 20001) / 10000.0 - 1.0; };
            for (const std::size_t count : {std::size_t{20}, motion::BeamRenderer::maximumLayers}) {
                std::vector<Layer> layers;
                for (std::size_t i = 0; i < count; ++i) {
                    const auto x = uniform() * .9;
                    const auto y = uniform() * .9;
                    const auto dx = static_cast<float>(uniform() * .05);
                    const auto dy = static_cast<float>(uniform() * .05);
                    layers.push_back({polygon(static_cast<motion::Id>(i + 1), {{0, 0}, {dx, dy}}, false), x, y});
                }
                const double rate = 192000;
                const motion::PreparedComposition composition(project(layers), rate);
                const auto period = 1.0 / composition.beamRate;
                const int plans = count > 100 ? 20 : 200;
                std::array<double, 2> perPlan {};
                for (const bool improving : {false, true}) {
                    motion::BeamRenderer beam;
                    beam.setOrderImprovement(improving);
                    double checksum = 0, least = 1;
                    for (int plan = 0; plan < plans; ++plan) {
                        // The quickest of them: whatever else the computer is doing only slows some.
                        const auto start = std::chrono::steady_clock::now();
                        // A reset forces a full plan: span search, measurement, ordering and budgets.
                        beam.reset();
                        const auto first = motion::BeamRenderer::cycleStart(plan, rate, composition.beamRate);
                        checksum += beam.sample(composition, first / rate, first, rate, true, 1).x;
                        least = std::min(least, std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
                    }
                    perPlan[improving ? 1 : 0] = least;
                    expect(std::isfinite(checksum));
                }
                logMessage(juce::String(static_cast<int>(count)) + " layers, one plan: greedy " + juce::String(perPlan[0] * 1.0e6, 1) + " us, improved "
                    + juce::String(perPlan[1] * 1.0e6, 1) + " us (" + juce::String(100.0 * perPlan[1] / period, 2) + "% of a " + juce::String(period * 1000, 2) + " ms cycle)");
                expect(perPlan[1] < period * .25, "planning must leave the audio thread most of each cycle");
            }
        }
    }
};
static MotionBeamRendererTest motionBeamRendererTest;
