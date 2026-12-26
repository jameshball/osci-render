#include <JuceHeader.h>
#include "../Source/motion/cli/Recipe.h"
#include "../Source/motion/model/Document.h"
#include "../Source/motion/model/GeneratorGeometry.h"
#include "../Source/motion/model/PropertySchema.h"
#include "../Source/motion/model/StartingRoute.h"
#include "../Source/motion/render/PreparedDrivers.h"
#include "../Source/motion/render/CompositionRenderer.h"
#include "../Source/motion/render/HeardSoundtrack.h"
#include "../Source/motion/model/ProjectUpgrade.h"

// Modulators know what they are dropped on: how far each moves each property
// to begin with, and where that keeps to.
class MotionStartingRouteTest : public juce::UnitTest {
public:
    MotionStartingRouteTest() : juce::UnitTest("Motion starting routes", "Motion") {}

    void runTest() override {
        using motion::Modulation;
        using motion::ModulationWaveform;
        using motion::MusicFollows;
        using motion::PropertySpec;
        const auto shaped = [](ModulationWaveform waveform, MusicFollows follows = MusicFollows::loudness) {
            Modulation shape;
            shape.waveform = waveform;
            shape.follows = follows;
            return shape;
        };
        const std::vector<Modulation> shapes {shaped(ModulationWaveform::sine), shaped(ModulationWaveform::triangle), shaped(ModulationWaveform::saw), shaped(ModulationWaveform::square),
            shaped(ModulationWaveform::noiseSmooth), shaped(ModulationWaveform::noiseHold), shaped(ModulationWaveform::soundtrack), shaped(ModulationWaveform::soundtrack, MusicFollows::hits),
            shaped(ModulationWaveform::soundtrack, MusicFollows::steps)};
        std::vector<PropertySpec> specs;
        for (const auto& spec : motion::objectPropertySpecs) { specs.push_back(spec); }
        for (const auto& spec : motion::cameraPropertySpecs) { specs.push_back(spec); }
        for (const auto& spec : motion::beamPropertySpecs) { specs.push_back(spec); }
        for (const auto& spec : motion::luaSliderSpecs) { specs.push_back(spec); }
        for (const auto& spec : motion::fractalPropertySpecs) { specs.push_back(spec); }
        for (const auto& spec : motion::lyricPropertySpecs) { specs.push_back(spec); }
        for (const auto& generator : motion::generatorDefinitions) {
            for (const auto& spec : generator.parameters) { specs.push_back(spec); }
        }
        for (const auto& effect : motion::effectCatalog()) {
            for (const auto& parameter : effect.parameters) { specs.push_back(motion::effectPropertySpec(parameter)); }
        }
        // What a property reads with a modulator at `level`, as playback has it.
        const auto driven = [](const PropertySpec& spec, const Modulation& shape, double now, double amount, double level) {
            motion::CurveDrivers drivers;
            if (spec.bounded()) {
                drivers.least = spec.minimum;
                drivers.most = spec.maximum;
                drivers.turn = spec.turn;
            }
            drivers.stepped = motion::movementOf(shape) == motion::Movement::step;
            const auto value = drivers.kept(now + amount * level);
            return spec.bounded() ? spec.clamp(value) : value;
        };

        beginTest("Every modulator moves every property enough to see, and none past where it can go");
        for (const auto& spec : specs) {
            for (const auto& shape : shapes) {
                const auto name = juce::String(spec.id.data(), spec.id.size()) + " by " + juce::String(static_cast<int>(shape.waveform)) + "/" + juce::String(static_cast<int>(shape.follows));
                for (const auto now : {spec.defaultValue, spec.bounded() ? spec.minimum : spec.defaultValue, spec.bounded() ? spec.maximum : spec.defaultValue}) {
                    const auto amount = motion::startingAmount(spec, shape, now);
                    const auto movement = motion::movementOf(shape);
                    const std::vector<double> levels = movement == motion::Movement::push ? std::vector<double> {0, .5, 1} : movement == motion::Movement::step ? std::vector<double> {0, 1, 2, 3, 40, 401} : std::vector<double> {-1, -.5, 0, .5, 1};
                    auto low = std::numeric_limits<double>::max(), high = std::numeric_limits<double>::lowest();
                    for (const auto level : levels) {
                        const auto value = driven(spec, shape, now, amount, level);
                        expect(std::isfinite(value) && (!spec.bounded() || spec.contains(value)), name);
                        low = std::min(low, value);
                        high = std::max(high, value);
                    }
                    // At least ten of its own steps, or a whole one of what counts.
                    expect(high - low >= (spec.counts() ? .999 : 9.999 * spec.step), name + " from " + juce::String(now) + " only goes " + juce::String(high - low));
                    if (spec.counts() && spec.turn == 0) { expectEquals(amount, std::round(amount)); }
                }
            }
        }

        beginTest("A saw takes what goes round all the way, and sizes never turn inside out");
        for (const auto& spec : specs) {
            const auto saw = shaped(ModulationWaveform::saw);
            if (spec.turn > 0) { expectEquals(2 * motion::startingAmount(spec, saw, spec.defaultValue), spec.turn); }
            for (const auto now : {.01, .2, 1.0, 5.0}) {
                if (spec.group != "Scale") { continue; }
                for (const auto& shape : shapes) { expect(now - motion::startingAmount(spec, shape, now) > 0); }
            }
        }

        beginTest("What says it goes round does: a turn on, an effect draws the same");
        for (const auto& definition : motion::effectCatalog()) {
            for (const auto& parameter : definition.parameters) {
                if (parameter.turn <= 0) { continue; }
                auto effect = motion::makeEffect(1, definition);
                const auto draw = [&](double value, osci::Point point) {
                    effect.properties[parameter.id].base = value;
                    return motion::PreparedEffect(effect).apply(point, 0);
                };
                for (const auto from : {parameter.min, parameter.min + parameter.turn * .3}) {
                    if (from + parameter.turn > parameter.max + 1.0e-9) { continue; }
                    for (const auto& point : {osci::Point(.3, .5, .2), osci::Point(-.7, .1, -.4), osci::Point(.21, -.6, 0)}) {
                        const auto coloured = point.withColour(.9f, .3f, .1f);
                        const auto a = draw(from, coloured), b = draw(from + parameter.turn, coloured);
                        expect(std::abs(a.x - b.x) + std::abs(a.y - b.y) + std::abs(a.z - b.z) + std::abs(a.r - b.r) + std::abs(a.g - b.g) < 1.0e-3, definition.name + " " + parameter.name);
                    }
                }
            }
        }

        beginTest("Past its end: round what goes round, there and back for steps, and stopped otherwise");
        {
            motion::CurveDrivers drivers;
            drivers.least = 0;
            drivers.most = 359;
            drivers.turn = 360;
            expectWithinAbsoluteError(drivers.kept(370), 10.0, 1.0e-9);
            expectWithinAbsoluteError(drivers.kept(-30), 330.0, 1.0e-9);
            expectWithinAbsoluteError(drivers.kept(359 + 720), 359.0, 1.0e-9);
            drivers = {};
            drivers.least = 0;
            drivers.most = 100;
            expectEquals(drivers.kept(130), 130.0); // Its reader stops it at the end, as ever.
            drivers.stepped = true;
            const std::vector<double> there {100, 75, 50, 25, 0, 25, 50, 75, 100, 75};
            for (std::size_t step = 0; step < there.size(); ++step) { expectWithinAbsoluteError(drivers.kept(100 - 25.0 * static_cast<double>(step)), there[step], 1.0e-9); }
        }

        beginTest("A project from before angles went round has its modulators stop at the end, as they did");
        {
            juce::UndoManager undo, other;
            motion::Document document(undo), reopened(other);
            motion::Project project;
            project.duration = 4;
            project.tracks.push_back({});
            project.tracks.change(0).id = 2;
            const auto* definition = motion::effectDefinition("polygon");
            project.effects.push_back(motion::makeEffect(30, *definition));
            motion::Modulation wave;
            project.modulators.push_back({40, "Wave", wave});
            project.routes.push_back({41, 40, 30, "turn", .25, motion::ModulationMode::add});
            document.reset(project);
            const auto lowest = [](const motion::Project& given) {
                const motion::PreparedComposition prepared(given, 48000);
                double least = 9;
                for (double time = 0; time < 2; time += .01) { least = std::min(least, prepared.compositionEffects().at(0).curves[3].evaluate(time)); }
                return least;
            };
            auto saved = document.save();
            expect(reopened.load(saved).wasOk() && !reopened.project().routes.at(0).stops, "a new one goes round");
            saved.setAttribute("schema", 2);
            motion::LoadNotes notes;
            motion::upgrade::toCurrent(saved, notes);
            expect(notes.empty());
            expect(reopened.load(saved).wasOk() && reopened.project().routes.at(0).stops);
            // Its effect stops it at 0, where the other never goes below.
            expect(lowest(reopened.project()) < -.2 && lowest(document.project()) >= 0, juce::String(lowest(reopened.project())) + " " + juce::String(lowest(document.project())));
            juce::UndoManager third;
            motion::Document again(third);
            expect(again.load(reopened.save()).wasOk() && again.project().routes.at(0).stops, "and goes on so once saved");
        }

        beginTest("Steps go on by one at each hit, and stay");
        {
            const std::vector<motion::sound::Hit> hits {{1, 1}, {1.05, .2}, {2, .6}};
            const auto steps = motion::sound::stepsFrom(hits, 3);
            const auto at = [&](double time) { return static_cast<double>(steps[static_cast<std::size_t>(time * motion::sound::rate)]); };
            expectEquals(at(.99), 0.0);
            expect(at(1.03) > .3 && at(1.03) < 1);
            expectEquals(at(1.5), 2.0);
            expectEquals(at(2.9), 3.0);
            for (std::size_t index = 1; index < steps.size(); ++index) { expect(steps[index] >= steps[index - 1] - 1.0e-6f); }
        }

        beginTest("Loudness holds steady under a low note, and goes in the time Fall says");
        {
            const auto note = [](double time) {
                const auto value = time < 1 ? static_cast<float>(.5 * std::sin(2 * std::numbers::pi * 41 * time)) : 0.0f;
                return motion::PreparedAudio::Stereo {value, value};
            };
            motion::SoundtrackEnvelopes heard = motion::soundtrackBandEnvelopes(3, note);
            heard[0] = motion::soundtrackLoudness(3, note);
            for (const auto band : {motion::ModulationBand::all, motion::ModulationBand::bass}) {
                for (const auto fall : {.05, .28, 1.0}) {
                    auto shape = shaped(ModulationWaveform::soundtrack);
                    shape.band = band;
                    shape.fall = fall;
                    const auto given = motion::musicEnvelope(heard, shape);
                    for (double time = .3; time < .95; time += 1.0 / 60) { expect(given->at(time) > .93, juce::String(time) + ": " + juce::String(given->at(time))); }
                    expect(given->at(1.08 + fall) < .04, juce::String(fall) + ": " + juce::String(given->at(1.08 + fall)));
                    expect(given->at(1 + fall * .3) > .1, juce::String(fall));
                }
            }
        }

        beginTest("Joined in a project: the right way, and again when the modulator changes");
        {
            const auto json = juce::JSON::parse(R"({"objects": [{"name": "Ball", "generator": "sphere", "effects": [{"type": "ripple"}], "keys": {"scale.y": [[0, 0], [1, 2]]}}],
                "modulators": [{"name": "Wave", "waveform": "sine", "routes": [{"to": "Ball", "property": "rotation.y"}, {"to": "Ball", "effect": "Ripple", "property": "ripplePhase"}]}]})");
            motion::Project project;
            const auto made = motion::cli::Recipe::build(json, juce::File::getSpecialLocation(juce::File::tempDirectory), project);
            expect(made.wasOk(), made.getErrorMessage());
            expectEquals(project.routes[0].amount, 45.0);
            expectEquals(project.routes[1].amount, .25);
            expectEquals(project.routes[1].target, project.tracks[0].clips[0].effects[0].id);

            juce::UndoManager undo;
            motion::Document document(undo);
            document.reset(project);
            const auto ball = project.tracks[0].clips[0].id;
            motion::Modulator loud;
            loud.name = "Loud";
            loud.shape = shaped(ModulationWaveform::soundtrack);
            motion::Id id = 0;
            expect(document.addModulator(loud, id).wasOk());
            expect(document.routeModulator(id, ball, {"opacity", "scale.x", "scale.y", "colour.hue"}).wasOk());
            const auto amount = [&](motion::Id modulator, const char* property) {
                const auto& routes = document.project().routes;
                return std::find_if(routes.begin(), routes.end(), [&](const auto& route) { return route.modulator == modulator && route.property == property; })->amount;
            };
            expectEquals(amount(id, "opacity"), -25.0); // It's at 100%: down, or nothing would show.
            expectEquals(amount(id, "scale.x"), .25);
            expectEquals(amount(id, "scale.y"), .5); // By how big it gets.
            expectEquals(amount(id, "colour.hue"), 45.0);
            // One changed by hand stays; the others are as they would have started.
            document.edit("By hand", [&](motion::Project& edited) {
                for (auto& route : edited.routes) { if (route.property == "opacity") { route.amount = -60; } }
            });
            auto saw = *std::find_if(document.project().modulators.begin(), document.project().modulators.end(), [&](const auto& item) { return item.id == id; });
            saw.shape.waveform = ModulationWaveform::saw;
            expect(document.setModulator(saw).wasOk());
            expectEquals(amount(id, "colour.hue"), 180.0);
            expectEquals(amount(id, "opacity"), -60.0);
            // The drop's preview is what dropping does.
            const auto preview = document.previewRoute(id, ball, {"rotation.x"});
            expect(preview.has_value() && preview->routes.back().amount == 180.0);
        }
    }
};

static MotionStartingRouteTest motionStartingRouteTest;
