#pragma once

#include "../model/Cancellation.h"
#include "../model/Document.h"
#include "../model/GeneratorDrawing.h"
#include "../import/FractalDrawing.h"
#include "../model/CompositionGraph.h"
#include "PreparedEffects.h"
#include "HeardSoundtrack.h"
#include "PreparedDrivers.h"
#include "../model/SpatialMotion.h"
#include "../model/Vec3.h"
#include "../live/LiveSourceFrames.h"
#include "HiddenLineBake.h"
#include "LightState.h"
#include "../../../modules/osci_gui/visualiser/osci_VisualiserGeometry.h"
#include "../model/PropertySchema.h"
#include "../model/LuaClipBake.h"
#include "SampleClock.h"
#include "TimeCache.h"
#include "LyricParts.h"
#include "SungWords.h"
#include "ParticleSource.h"
#include "PreparedClip.h"
#include "PreparedJelly.h"
#include "PreparedCamera.h"
#include <array>
#include <span>
#include <numbers>
#include <optional>

namespace motion {
// A light clip as it lights the frames: where it is and which way it shines
// come from its clip's transform (and the groups and placements holding it),
// its colour from its Colour and Opacity, and the rest from its parameters.
struct PreparedLight {
    GeneratorKind kind = GeneratorKind::pointLight;
    PreparedClip clip;
    std::span<const PropertySpec> specs;
    std::vector<Curve> parameters;

    using State = LightState;
    // A parameter at the clip's own time, within its range. A kind of light
    // without one (an ambient light's range, say) never uses it: 0.
    double parameter(std::string_view id, double time) const {
        for (std::size_t index = 0; index < specs.size() && index < parameters.size(); ++index) {
            if (specs[index].id != id) { continue; }
            const auto value = parameters[index].evaluate(clip.localTime(time));
            return std::isfinite(value) ? specs[index].clamp(value) : specs[index].defaultValue;
        }
        return 0;
    }
};

// signal: drawn to the Scope or exported, baking its hidden lines alongside.
// culling: prepared just as the signal is, by what bakes those hidden lines
// (a bake's workers, the Scene's preview), so it starts no bake of its own.
// editorGeometry: the editor's shapes, rebuilt during drags.
enum class CompositionPurpose { signal, culling, editorGeometry };

// The Scope's picture in project time: each beam property's curve with its
// routes, clamped to the visualiser's range (keys and modulation can
// overshoot). Allocation-free, for the audio and offline render threads.
struct PreparedBeam {
    PreparedBeam() {
        for (std::size_t index = 0; index < curves.size(); ++index) { curves[index] = Curve(beamPropertySpecs[index].defaultValue); }
    }
    std::array<Curve, beamPropertySpecs.size()> curves;
    float value(std::size_t property, double time) const {
        return static_cast<float>(beamPropertySpecs[property].clamp(curves[property].evaluate(time)));
    }
    std::array<float, beamPropertySpecs.size()> at(double time) const {
        std::array<float, beamPropertySpecs.size()> values {};
        for (std::size_t index = 0; index < curves.size(); ++index) { values[index] = value(index, time); }
        return values;
    }
};

// What the Scope shows of a canvas `width` by `height`: a little past -1 to 1,
// so a beam at the edge is whole. Everything drawn to match the Scope (bakes,
// exports, the Scene looking through a camera, cameras' frames, the drawing
// editor's) takes its extent from here.
inline hidden::Reach scopeReach(int width = 1, int height = 1) { return hidden::Reach::ofCanvas(width, height, VisualiserGeometry::signalGain); }
inline hidden::Reach squareScope() { return scopeReach(); }

// Which of a clip's own properties each of its particles has as it is born:
// where it is, how it is turned and scaled, and its colour. The rest, its
// opacity and share of the beam, act on all of them at once.
constexpr bool bornWith(std::size_t property) { return property <= scaleIndex + 2 || (property >= colourIndex && property < colourIndex + 3); }

struct PreparedComposition {
    // `sharedLoudness`: the project's soundtrack loudness by band, as far as
    // already built (a bake's, for its workers), so it is not built again.
    explicit PreparedComposition(const Project& project, double destinationSampleRate = 48000, const std::atomic<bool>* cancel = nullptr, CompositionPurpose purpose = CompositionPurpose::signal, hidden::Reach reach = squareScope(), SoundtrackEnvelopes sharedLoudness = {}) : duration(project.duration), sampleRate(destinationSampleRate), scope(project.scope), soundtrack(project, cancel), hiddenLineReach(reach), loudness(std::move(sharedLoudness)), effects(prepareEffects(project.effects)) {
        if (!soundtrack.preparationError.empty()) { preparationError = soundtrack.preparationError; return; }
        // Editor geometry is rebuilt during drags; loudness modulation only
        // matters to the signal (and what bakes it), so the envelope is built
        // there alone.
        PreparedDrivers drivers([this, &project, cancel, purpose](const Modulation& shape) -> std::shared_ptr<const SoundtrackEnvelope> {
            return purpose != CompositionPurpose::editorGeometry ? musicFor(shape, project, cancel) : nullptr;
        });
        const ClipTiming mainClock(0, project.duration);
        drivers.driveEffects(effects, project.effects, project, mainClock);
        // An effect on the composition that makes copies makes them of every
        // clip: all its effects go with each clip, in order, to be copied.
        std::vector<PreparedEffect> carried;
        if (std::any_of(effects.begin(), effects.end(), [](const PreparedEffect& effect) { return effect.makesCopies(); })) {
            carried = std::move(effects);
            effects.clear();
        }
        const auto chainFor = [&](Id id, bool groupsOnly) {
            PreparedChain chain;
            Id groupId = 0;
            for (const auto& track : project.tracks) {
                if (groupsOnly || track.kind != TrackKind::visual) { continue; }
                for (const auto& clip : track.clips) {
                    if (clip.id != id) { continue; }
                    PreparedChain::Link link;
                    drivers.driveAll(link.curves, clip.properties, objectPropertySpecs, project, mainClock, clip.id);
                    link.spatial = prepareSpatial(clip.spatialPath, clip.quaternionRotation, link.curves);
                    const auto timing = clip.timing(project.tempo());
                    link.clock = timing;
                    link.clip = true;
                    chain.links.push_back(std::move(link));
                    groupId = track.group;
                }
            }
            if (chain.links.empty()) {
                if (findGroup(project, id) == nullptr) { return chain; }
                groupId = id;
            }
            while (groupId != 0 && chain.links.size() <= maximumGroupDepth) {
                const auto* group = findGroup(project, groupId);
                if (group == nullptr) { break; }
                PreparedChain::Link link;
                drivers.driveAll(link.curves, group->properties, objectPropertySpecs, project, mainClock, group->id);
                link.spatial = prepareSpatial(group->spatialPath, group->quaternionRotation, link.curves);
                chain.links.push_back(std::move(link));
                groupId = group->parent;
            }
            return chain;
        };
        for (const auto& camera : project.cameras) {
            PreparedCamera item { camera.id, {} };
            if (camera.target != 0) { item.target = chainFor(camera.target, false); }
            if (camera.parent != 0) { item.parent = chainFor(camera.parent, true); }
            drivers.driveAll(item.curves, camera.properties, cameraPropertySpecs, project, mainClock, camera.id);
            cameras.push_back(std::move(item));
        }
        for (std::size_t index = 0; index < beamPropertySpecs.size(); ++index) {
            beam.curves[index] = curveOrDefault(project.beam.properties, beamPropertySpecs[index]);
            drivers.driveBeam(beam.curves[index], project, beamPropertySpecs[index].id);
        }
        beamRate = beam.value(beamFrequencyIndex, 0);
        steadyBeamRate = beam.curves[beamFrequencyIndex].steady();
        for (const auto& cut : project.cameraCuts) {
            const auto camera = std::find_if(cameras.begin(), cameras.end(), [&](const auto& item) { return item.id == cut.camera; });
            if (cut.valid() && camera != cameras.end()) {
                cameraCuts.push_back({ cut.start, cut.end(), static_cast<std::size_t>(camera - cameras.begin()) });
            }
        }
        std::sort(cameraCuts.begin(), cameraCuts.end(), [](const auto& left, const auto& right) { return left.start < right.start; });
        const auto definitions = definitionsById(project);
        // A noise's flow, summed over the times its layer plays; the editor's
        // shapes never draw noise.
        const auto flowOver = [&](const Curve& flow, double from, double to) {
            return purpose != CompositionPurpose::editorGeometry ? NoiseFlow(flow, from, to) : NoiseFlow();
        };
        const auto prepareStage = [&](const CompositionStage& stage, bool root, const Composition& scope) {
            const auto& clip = *stage.clip;
            const auto& timing = stage.clipClock;
            PreparedClipStage item;
            item.id = clip.id; item.start = timing.start; item.end = timing.end();
            item.clock = timing;
            item.scopeClock = stage.scopeClock;
            drivers.driveAll(item.curves, clip.properties, objectPropertySpecs, scope, stage.scopeClock, clip.id);
            item.spatial = prepareSpatial(clip.spatialPath, clip.quaternionRotation, item.curves);
            item.flow = flowOver(item.curves[noiseFlowIndex], item.localTime(item.start), item.localTime(item.end));
            item.effects = prepareEffects(clip.effects);
            drivers.driveEffects(item.effects, clip.effects, scope, stage.scopeClock);
            item.trackEffects = prepareEffects(stage.track->effects);
            drivers.driveEffects(item.trackEffects, stage.track->effects, scope, stage.scopeClock);
            if (!root) {
                item.compositionEffects = prepareEffects(*stage.effects);
                drivers.driveEffects(item.compositionEffects, *stage.effects, scope, stage.scopeClock);
            }
            auto groupId = stage.track->group;
            while (groupId != 0 && item.groups.size() < maximumGroupDepth) {
                const auto group = std::find_if(stage.groups->begin(), stage.groups->end(), [groupId](const auto& value) { return value.id == groupId; });
                if (group == stage.groups->end()) { break; }
                item.groups.emplace_back(*group);
                auto& prepared = item.groups.back();
                for (std::size_t i = 0; i < objectPropertySpecs.size(); ++i) { drivers.drive(prepared.curves[i], scope, stage.scopeClock, group->id, objectPropertySpecs[i].id, &objectPropertySpecs[i]); }
                prepared.flow = flowOver(prepared.curves[noiseFlowIndex], item.scopeTime(item.start), item.scopeTime(item.end));
                drivers.driveEffects(prepared.effects, group->effects, scope, stage.scopeClock);
                groupId = group->parent;
            }
            return item;
        };
        // Stage k is authored in the root for k == 0, otherwise in the
        // definition instanced by stage k - 1.
        const auto scopeOf = [&](const auto& stages, std::size_t index) -> const Composition& {
            if (index == 0) { return project; }
            return *definitions.at(stages[index - 1].clip->composition);
        };
        // What the music's hits give, in the editor's shapes only once the song
        // has been listened to.
        const auto hitsOf = [this, &project, cancel, purpose](const Modulation& shape) -> std::shared_ptr<const SoundtrackEnvelope> {
            if (purpose == CompositionPurpose::editorGeometry) {
                if (shape.follows == MusicFollows::loudness) { return nullptr; }
                auto [sound, heard] = listeningTo(shape.track, project, cancel);
                if (heard.spectrum == nullptr) { heard.spectrum = Heard::all().spectrum(sound, duration, cancel, false); }
                if (heard.spectrum == nullptr) { return nullptr; }
            }
            return musicFor(shape, project, cancel);
        };
        // Particles are as many as the hits make them wherever they are drawn.
        PreparedDrivers born(hitsOf);
        // When the music sets off a clip's bursts, in the clip's own time;
        // nothing where it doesn't. `heard`: false if it has yet to be listened to.
        const auto burstsOf = [&](const Composition& scope, const ClipTiming& scopeClock, const Clip& clip, bool* heard = nullptr) -> std::optional<std::vector<double>> {
            const auto modulators = burstsSetOffBy(scope, clip);
            if (modulators.empty()) { return std::nullopt; }
            std::vector<double> bursts;
            const auto timing = clip.timing(scope.tempo());
            const auto until = timing.localTime(timing.end());
            for (const auto* modulator : modulators) {
                const auto music = hitsOf(modulator->shape);
                if (music == nullptr) {
                    if (heard != nullptr) { *heard = listeningTo(modulator->shape.track, project, cancel).sound.silent(); }
                    continue;
                }
                for (const auto hit : music->hits) {
                    const auto local = timing.localTime(scopeClock.localTime(hit));
                    if (local >= 0 && local <= until) { bursts.push_back(local); }
                }
            }
            std::sort(bursts.begin(), bursts.end());
            return bursts;
        };
        // What a generator draws with these values of its parameters, once if
        // they hold still.
        const auto generatedBy = [&project](const GeneratorDefinition& generator, const std::vector<Curve>& parameters, double contentEnd) {
            const auto steady = std::all_of(parameters.begin(), parameters.end(), [](const Curve& curve) { return curve.steady(); });
            std::vector<double> values(parameters.size());
            return generator::clipSource(generator, steady ? 0.0 : contentEnd, project.frameRate, [&](double seconds) {
                for (std::size_t index = 0; index < parameters.size(); ++index) { values[index] = parameters[index].evaluate(seconds); }
                return values;
            });
        };
        const auto grownBy = [&](const Asset& asset, const Clip& clip, const Composition& scope, const ClipTiming& scopeClock, double contentEnd) {
            const auto stored = clip.properties.find("fractal.depth");
            auto depth = stored != clip.properties.end() ? stored->second : Curve(asset.fractalDepth);
            drivers.drive(depth, scope, scopeClock, clip.id, "fractal.depth", findPropertySpec(fractalPropertySpecs, "fractal.depth"));
            return fractal::clipSource(asset.data.toString(), depth.steady() ? 0.0 : contentEnd, project.frameRate, [&](double seconds) { return depth.evaluate(seconds); });
        };
        // A clip's drawing where it is in its scope, for particles to come off
        // or be drawn as: held as it starts before it does, and as it ends after.
        struct Drawing {
            std::shared_ptr<const PreparedSource> source;
            std::array<Curve, objectPropertySpecs.size()> curves;
            std::shared_ptr<const PreparedSpatial> spatial;
            std::vector<PreparedEffect> effects;
            ClipTiming clock;

            Vec3 place(double scopeTime, double along) const {
                if (source == nullptr) { return {}; }
                const auto local = clock.localTime(std::clamp(scopeTime, clock.start, std::nextafter(clock.end(), clock.start)));
                const auto point = applyEffects(effects, source->sampleFrame(source->frameIndex(local), along), local);
                const auto at = TransformPose::at(curves, local, spatial.get()).apply(point, false);
                return {at.x, at.y, at.z};
            }
            // Turned and scaled as it is then, wherever it is.
            std::function<Vec3(Vec3)> poseAt(double scopeTime) const {
                return [pose = TransformPose::at(curves, clock.localTime(scopeTime), spatial.get())](Vec3 value) -> Vec3 {
                    const auto at = pose.apply(osci::Point(static_cast<float>(value.x), static_cast<float>(value.y), static_cast<float>(value.z)), false);
                    return {at.x, at.y, at.z};
                };
            }
        };
        const auto drawingOf = [&](const Clip& clip, const Composition& scope, const ClipTiming& scopeClock) {
            Drawing drawing;
            const auto asset = findAsset(project.assets, clip.asset);
            drawing.clock = clip.timing(scope.tempo());
            const auto contentEnd = drawing.clock.localTime(drawing.clock.end());
            drawing.source = clip.luaBake != nullptr && clip.luaBake->source != nullptr ? clip.luaBake->source : asset->source;
            if (const auto* generator = generatorOf(*asset); generator != nullptr) {
                std::vector<Curve> parameters(generator->parameters.size());
                drivers.driveAll(parameters, clip.properties, generator->parameters, scope, scopeClock, clip.id);
                drawing.source = generatedBy(*generator, parameters, contentEnd);
            } else if (isFractal(asset->extension)) {
                const auto drawn = grownBy(*asset, clip, scope, scopeClock, contentEnd);
                if (drawn != nullptr) { drawing.source = drawn; }
            }
            drivers.driveAll(drawing.curves, clip.properties, objectPropertySpecs, scope, scopeClock, clip.id);
            drawing.spatial = prepareSpatial(clip.spatialPath, clip.quaternionRotation, drawing.curves);
            drawing.effects = prepareEffects(clip.effects);
            drivers.driveEffects(drawing.effects, clip.effects, scope, scopeClock);
            return drawing;
        };
        // Every one of a clip's particles there will be, in its scope's space:
        // where each starts and goes is set as it is born, by its clip's
        // values then. `deep`: how many clips it came through to here.
        const auto swarmOf = [&](auto&& self, const Composition& scope, const ClipTiming& scopeClock, const Clip& clip, int deep) -> particles::Swarm {
            const auto& specs = generator_specs::particles;
            const auto curves = std::make_shared<std::array<Curve, objectPropertySpecs.size()>>();
            const auto dialled = std::make_shared<std::vector<Curve>>(specs.size());
            born.driveAll(*curves, clip.properties, objectPropertySpecs, scope, scopeClock, clip.id);
            born.driveAll(*dialled, clip.properties, specs, scope, scopeClock, clip.id);
            const auto spatial = prepareSpatial(clip.spatialPath, clip.quaternionRotation, *curves);
            const auto timing = clip.timing(scope.tempo());
            const auto another = std::any_of(specs.begin(), specs.end(), [&clip](const auto& spec) { return spec.group == "Ends as" && clip.properties.contains(std::string(spec.id)); });
            particles::Emitter emitter;
            emitter.until = timing.localTime(timing.end());
            emitter.seed = clip.particles.seed;
            emitter.steady = std::all_of(dialled->begin(), dialled->end(), [](const Curve& curve) { return curve.steady(); });
            for (std::size_t index = 0; index < curves->size(); ++index) { emitter.steady = emitter.steady && (!bornWith(index) || (*curves)[index].steady()); }
            emitter.dials = [curves, dialled, another, choice = clip.particles](double time) {
                namespace dial = generator_specs::particle_index;
                const auto value = [&](std::size_t index) { return generator_specs::particles[index].clamp((*dialled)[index].evaluate(time)); };
                particles::Dials dials;
                dials.way = choice.way;
                dials.look = choice.look;
                dials.many = value(dial::many);
                dials.area = {value(dial::width), value(dial::height), value(dial::depth)};
                dials.reaches = value(dial::reaches);
                dials.wide = value(dial::wide);
                dials.weight = value(dial::weight);
                dials.lasts = value(dial::lasts);
                dials.tail = value(dial::tail);
                dials.size = value(dial::size);
                dials.colour = {(*curves)[colourIndex].evaluate(time), std::clamp((*curves)[colourIndex + 1].evaluate(time), 0.0, 100.0), std::clamp((*curves)[colourIndex + 2].evaluate(time), 0.0, 100.0)};
                dials.ends = another ? particles::Hue {value(dial::endsHue), value(dial::endsSaturation), value(dial::endsBrightness)} : dials.colour;
                dials.hollow = value(dial::hollow);
                dials.swirl = value(dial::swirl);
                if (value(dial::lowest) > generator_specs::noFloor) { dials.floor = value(dial::lowest); }
                dials.bounce = value(dial::bounce);
                return dials;
            };
            emitter.pose = [curves, spatial](double time) {
                const auto at = TransformPose::at(*curves, time, spatial.get());
                particles::Pose pose;
                pose.position = {at.translation[0], at.translation[1], at.translation[2]};
                pose.scale = {at.scale[0], at.scale[1], at.scale[2]};
                for (std::size_t axis = 0; axis < 3; ++axis) { pose.axes[axis] = {at.rotation[0][axis], at.rotation[1][axis], at.rotation[2][axis]}; }
                return pose;
            };
            for (const auto& track : scope.tracks) {
                emitter.feeds = emitter.feeds || std::any_of(track.clips.begin(), track.clips.end(), [&](const auto& other) { return other.particles.from == clip.id && other.particles.way == particles::Way::burst && !burstsOf(scope, scopeClock, other).has_value(); });
            }
            emitter.bursts = burstsOf(scope, scopeClock, clip);
            particles::Swarm source;
            const auto* parent = clip.particles.from != 0 && deep < particles::deepest ? findClip(scope, clip.particles.from) : nullptr;
            if (parent != nullptr && hasOwnLines(project.assets, *parent)) {
                auto drawing = std::make_shared<Drawing>(drawingOf(*parent, scope, scopeClock));
                emitter.lines = [drawing, timing](double time, double along) { return drawing->place(timing.projectTime(time), along); };
            }
            const auto* figure = clip.particles.look == particles::Look::clip ? findClip(scope, clip.particles.drawnAs) : nullptr;
            if (figure != nullptr && hasOwnLines(project.assets, *figure)) {
                const auto drawing = drawingOf(*figure, scope, scopeClock);
                if (drawing.source != nullptr) {
                    const auto pose = drawing.poseAt(drawing.clock.start);
                    emitter.figure = particles::figureOf(*drawing.source, drawing.source->frameIndex(drawing.clock.offset), [&pose](Vec3 at) { return pose(at); }, emitter.dials(0).many);
                }
            }
            if (parent != nullptr && comesOutOfParticles(project.assets, scope, clip)) {
                source = self(self, scope, scopeClock, *parent, deep + 1);
                emitter.source = &source;
                emitter.fromSource = [theirs = parent->timing(scope.tempo()), timing](double time) { return timing.localTime(theirs.projectTime(time)); };
                emitter.toSource = [theirs = parent->timing(scope.tempo()), timing](double time) { return theirs.localTime(timing.projectTime(time)); };
            }
            return particles::Swarm::made(emitter);
        };
        std::map<std::vector<Id>, PreparedBlend> blendsByKey;
        const auto expanded = expandComposition(project, [&](const auto&, const auto& stages) {
            if (preparationError.isNotEmpty()) { return; }
            const auto& leaf = stages.back();
            const auto& clip = *leaf.clip;
            if (leaf.track->kind != TrackKind::visual) { return; }
            const auto asset = findAsset(project.assets, clip.asset);
            if (asset == nullptr || (asset->source == nullptr && asset->liveIdentity == nullptr)) { return; }
            PreparedClip item;
            static_cast<PreparedClipStage&>(item) = prepareStage(leaf, stages.size() == 1, scopeOf(stages, stages.size() - 1));
            item.rootTrack = stages.front().track->id;
            item.liveIdentity = asset->liveIdentity;
            item.source = clip.luaBake != nullptr && clip.luaBake->source != nullptr ? clip.luaBake->source : asset->source;
            // Content whose values hold still is drawn once.
            const auto contentEnd = leaf.clipClock.localTime(leaf.clipClock.end());
            // A generator is drawn from this clip's own values of its
            // parameters, keyed, modulated and linked like any property.
            const auto* generator = generatorOf(*asset);
            std::vector<Curve> parameters;
            std::shared_ptr<const music::Shape> played;
            if (generator != nullptr) {
                parameters.resize(generator->parameters.size());
                drivers.driveAll(parameters, clip.properties, generator->parameters, scopeOf(stages, stages.size() - 1), leaf.scopeClock, clip.id);
                if (generator->kind == GeneratorKind::particles) {
                    const auto& scope = scopeOf(stages, stages.size() - 1);
                    const auto timing = clip.timing(scope.tempo());
                    // Slowed down, as many of each second as are shown.
                    item.particles = particles::drawnFrom(swarmOf(swarmOf, scope, leaf.scopeClock, clip, 0), timing.localTime(timing.end()), project.frameRate / std::clamp(std::abs(leaf.clipClock.rate), .1, 1.0), purpose == CompositionPurpose::editorGeometry);
                    item.source = item.particles->source;
                    bool heard = true;
                    burstsOf(scope, leaf.scopeClock, clip, &heard);
                    item.awaitsSound = !heard;
                    // Already where, and the colour, they were born.
                    for (std::size_t index = 0; index < objectPropertySpecs.size(); ++index) {
                        if (bornWith(index) || (index >= anchorIndex && index < anchorIndex + 3)) { item.curves[index] = Curve(objectPropertySpecs[index].defaultValue); }
                    }
                    item.spatial.reset();
                } else if (generator->category == GeneratorCategory::music) {
                    // The editor's shapes stand still until what plays has listened to the song.
                    const auto wait = purpose != CompositionPurpose::editorGeometry;
                    if (loudness.spectrum == nullptr) { loudness.spectrum = Heard::all().spectrum(soundtrack, duration, cancel, wait); }
                    const auto fall = generator->kind == GeneratorKind::bars ? generator_specs::bar_index::fall : generator_specs::ridge_index::fall;
                    bool exact = true;
                    auto heights = music::heightsOf(loudness.spectrum, parameters[fall], generator->parameters[fall], item.clock, wait, &exact);
                    played = std::make_shared<const music::Shape>(music::Shape {generator->kind, generator->parameters, parameters, item.clock, std::move(heights), !exact || loudness.spectrum == nullptr});
                    item.source = generator->kind == GeneratorKind::bars ? music::block() : music::ridge();
                } else {
                    item.source = generatedBy(*generator, parameters, contentEnd);
                }
            }
            // An L-system is drawn at this clip's depth, keyed, modulated and
            // linked like any property; a depth between two grows the next.
            if (isFractal(asset->extension)) {
                const auto drawn = grownBy(*asset, clip, scopeOf(stages, stages.size() - 1), leaf.scopeClock, contentEnd);
                if (drawn != nullptr) { item.source = drawn; }
            }
            for (std::size_t index = stages.size() - 1; index > 0; --index) {
                item.ancestors.push_back(prepareStage(stages[index - 1], index == 1, scopeOf(stages, index - 1)));
            }
            // A light lights what the Scope draws and is never drawn there
            // itself; the Scene shows its picture.
            if (generator != nullptr && generator->category == GeneratorCategory::light && purpose != CompositionPurpose::editorGeometry) {
                PreparedLight light;
                light.kind = generator->kind;
                light.specs = generator->parameters;
                light.parameters = std::move(parameters);
                item.source.reset();
                for (const auto& blend : stageBlends(stages)) { item.fades.push_back(blend.edge); }
                light.clip = std::move(item);
                lights.push_back(std::move(light));
                return;
            }
            item.light = generator != nullptr && generator->category == GeneratorCategory::light;
            item.rootEffects = carried;
            // What it turns into or out of. A live source and a light only
            // fade: what they are is not known ahead.
            auto turning = stageBlends(stages);
            // A light and a drawing can't turn into each other: lit by a light
            // of no strength yet, the drawing would go black. Each is as it is.
            std::erase_if(turning, [&](const StageBlend& blend) {
                if (blend.key.size() != stages.size() + 1) { return false; }
                const auto lights = [&](Id id) {
                    const auto* other = findClip(scopeOf(stages, stages.size() - 1), id);
                    const auto drawn = other != nullptr && other->composition == 0 ? findAsset(project.assets, other->asset) : nullptr;
                    const auto* made = drawn != nullptr ? generatorOf(*drawn) : nullptr;
                    return made != nullptr && made->category == GeneratorCategory::light;
                };
                return lights(blend.key[blend.key.size() - 2]) != lights(blend.key.back());
            });
            const auto lasts = item.source != nullptr && item.source->frameCount() > 1 ? item.source->duration() : 0.0;
            for (const auto& blend : turning) {
                // Its own, not one of what holds it.
                if (!(lasts > 0) || blend.key.size() != stages.size() + 1 || !(item.clock.rate > 0)) { continue; }
                // Which time round it is on where the clips would have met.
                constexpr double hair = 1.0e-6;
                const auto met = item.clock.localTime((blend.edge.start + blend.edge.end) / 2);
                const auto round = std::floor((blend.edge.in ? met + hair : met - hair) / lasts) * lasts;
                const auto kept = item.waits.value_or(juce::Range<double>(item.clock.localTime(item.start), item.clock.localTime(item.end)));
                if (blend.edge.in && item.clock.localTime(blend.edge.start) < round - hair) { item.waits = kept.withStart(round); }
                if (!blend.edge.in && item.clock.localTime(blend.edge.end) > round + lasts + hair) { item.waits = kept.withEnd(round + lasts - hair); }
            }
            // Lyrics are a clip for each few lines that show at once, so each can
            // come and go; the editor's shapes are the whole of them.
            auto lined = false;
            LyricPlan plan;
            // How bright each picture's words are before they are sung.
            std::vector<float> unsung;
            if (asset->lyrics != nullptr && purpose != CompositionPurpose::editorGeometry) {
                const auto timeOf = [&](const PropertySpec& spec) {
                    const std::string id(spec.id);
                    const auto stored = clip.properties.find(id);
                    auto curve = stored != clip.properties.end() ? stored->second : Curve(spec.defaultValue);
                    drivers.drive(curve, scopeOf(stages, stages.size() - 1), leaf.scopeClock, clip.id, spec.id, &spec);
                    return [curve = std::move(curve), spec](double time) { return spec.clamp(curve.evaluate(time)); };
                };
                const auto waiting = timeOf(lyricPropertySpecs[lyricUnsungIndex]);
                for (const auto& picture : asset->lyricPictures) { unsung.push_back(static_cast<float>(waiting(picture.start) / 100)); }
                const auto cuts = clip.lines == LineChange::cut;
                lined = !cuts || std::any_of(unsung.begin(), unsung.end(), [](float level) { return level < 1; });
                const std::function<double(double)> atOnce = [](double) { return 0.0; };
                if (lined) { plan = planLyrics(asset->lyricPictures, clip.lines, cuts ? atOnce : timeOf(lyricPropertySpecs[lyricInIndex]), cuts ? atOnce : timeOf(lyricPropertySpecs[lyricOutIndex])); }
            }
            const auto addWhole = [&](PreparedClip&& made) {
                // A glitch tears the lines as they are drawn: which are hidden,
                // and how they are lit, is as without it, or its pieces would
                // hide one another, and be worked out again at every tear.
                if (purpose == CompositionPurpose::culling) {
                    made.eachEffect([](PreparedEffect& effect) {
                        effect.leftOut = effect.enabled && effect.kind == EffectKind::glitch;
                        effect.enabled = effect.enabled && !effect.leftOut;
                    });
                }
                for (const auto& blend : turning) {
                    if (made.light || made.delayed || made.liveIdentity != nullptr) {
                        made.fades.push_back(blend.edge);
                        continue;
                    }
                    auto& joined = blendsByKey[blend.key];
                    joined.start = blend.edge.start;
                    joined.end = blend.edge.end;
                    joined.kind = blend.how.kind;
                    joined.pieces = blend.how.pieces;
                    joined.depth = blend.key.size();
                    (blend.edge.in ? joined.to : joined.from).push_back(clips.size());
                    made.blendsIn = made.blendsIn || (blend.edge.in && made.start >= blend.edge.start);
                }
                clips.push_back(std::move(made));
            };
            std::vector<Id> path;
            for (const auto& stage : stages) { path.push_back(stage.clip->id); }
            const auto addClip = [&](PreparedClip&& made) {
                if (!lined) {
                    addWhole(std::move(made));
                    return;
                }
                const auto mainTime = [&made](double time) { return made.clock.projectTime(time); };
                for (std::size_t index = 0; index < plan.parts.size(); ++index) {
                    const auto& part = plan.parts[index];
                    auto line = made;
                    line.start = std::max(made.start, mainTime(part.start));
                    line.end = std::min(made.end, mainTime(part.end));
                    if (!(line.end > line.start)) { continue; }
                    line.source = sungSource(asset->lyricPictures[part.picture], unsung[part.picture], project.scope.xyOnly);
                    line.letters = asset->lyricPictures[part.picture].letters;
                    for (std::size_t turn = 0; turn < plan.turns.size(); ++turn) {
                        const auto& each = plan.turns[turn];
                        const auto comes = each.to == index;
                        if (!comes && each.from != index) { continue; }
                        const BlendEdge edge {mainTime(each.start), mainTime(each.end), comes};
                        if (line.light || line.delayed) {
                            line.fades.push_back(edge);
                            continue;
                        }
                        // Longer than any blend its clip is in, which it is inside.
                        auto key = path;
                        key.insert(key.end(), {static_cast<Id>(turn + 1), Id(1), Id(1)});
                        auto& joined = blendsByKey[key];
                        joined.start = edge.start;
                        joined.end = edge.end;
                        joined.kind = blendFor(clip.lines);
                        joined.pieces = ClipBlend {}.pieces;
                        joined.line = true;
                        joined.letters = clip.lines == LineChange::type;
                        joined.depth = key.size();
                        (comes ? joined.to : joined.from).push_back(clips.size());
                        line.blendsIn = line.blendsIn || comes;
                    }
                    addWhole(std::move(line));
                }
            };
            // One clip for each copy the effects on it make together, the
            // first (copy 0 of each) first: a clip with none is one.
            std::vector<int> counts;
            item.eachEffect([&](const PreparedEffect& effect) {
                if (effect.makesCopies()) { counts.push_back(effect.mostCopies()); }
            });
            int total = 1;
            for (auto& count : counts) {
                count = std::max(1, std::min(count, maximumCopiesOfClip / total));
                total *= count;
            }
            // A shape made from the soundtrack is a clip for each block or ridge.
            const auto addParts = [&](PreparedClip&& made) {
                if (played == nullptr) {
                    addClip(std::move(made));
                    return;
                }
                // Fewer rows of each, the more copies there are.
                const auto most = music::mostOf(*played, std::max(1, music::mostBars / std::max(1, total)));
                if (played->kind == GeneratorKind::bars && most[0] != played->across) {
                    auto fitted = *played;
                    fitted.across = most[0];
                    played = std::make_shared<const music::Shape>(std::move(fitted));
                }
                for (int row = 0; row < most[1]; ++row) {
                    for (int index = 0; index < most[0]; ++index) {
                        auto part = made;
                        part.music.emplace(played, index, row);
                        addClip(std::move(part));
                    }
                }
            };
            if (total <= 1) {
                addParts(std::move(item));
                return;
            }
            for (int copy = 0; copy < total; ++copy) {
                auto made = item;
                made.hasCopies = true;
                auto remaining = copy;
                std::size_t which = 0;
                made.eachEffect([&](PreparedEffect& effect) {
                    if (!effect.makesCopies()) { return; }
                    effect.copy = remaining % counts[which];
                    remaining /= counts[which];
                    ++which;
                    made.delayed = made.delayed || (effect.kind == EffectKind::delay && effect.copy > 0);
                });
                addParts(std::move(made));
            }
        }, cancel);
        for (auto& [key, blend] : blendsByKey) {
            if (blend.line || (!blend.from.empty() && !blend.to.empty())) { blends.push_back(std::move(blend)); }
        }
        // What is inside a clip blends before the clip does.
        std::stable_sort(blends.begin(), blends.end(), [](const auto& a, const auto& b) { return a.depth > b.depth; });
        if (!expanded) { preparationError = expanded.error; }
        if (preparationError.isNotEmpty()) {
            clips.clear();
            lights.clear();
            blends.clear();
        }
        jelly::giveBodies(clips);
        // A blend's own lines are drawn as they are baked, so a glitch on either
        // side is in them.
        for (const auto& blend : blends) {
            for (const auto* side : {&blend.from, &blend.to}) {
                for (const auto index : *side) {
                    auto glitched = false;
                    clips[index].eachEffect([&glitched](const PreparedEffect& effect) { glitched = glitched || effect.leftOut; });
                    if (!glitched || torn.contains(index)) { continue; }
                    auto& copy = torn.emplace(index, clips[index]).first->second;
                    copy.eachEffect([](PreparedEffect& effect) { effect.enabled = effect.enabled || effect.leftOut; });
                }
            }
        }
        // Frames in which something solid hides lines, that lights light, in
        // which something reflects, a surface draws itself other than by its
        // edges, a camera hatches, a clip turns into another, or there are more
        // particles than there is room to keep, are baked off the render thread.
        const auto hides = std::any_of(clips.begin(), clips.end(), [](const auto& clip) { return !clip.light && clip.mayBeSolid(); });
        const auto reflective = std::any_of(clips.begin(), clips.end(), [](const auto& clip) { return !clip.light && clip.mayReflect(); });
        const auto restyled = std::any_of(clips.begin(), clips.end(), [](const auto& clip) { return !clip.light && clip.mayRestyle(); });
        const auto hatches = std::any_of(cameras.begin(), cameras.end(), [](const auto& camera) { return camera.mayHatch(); });
        const auto streams = std::any_of(clips.begin(), clips.end(), [](const auto& clip) { return clip.particles != nullptr && clip.particles->swarm != nullptr; });
        if (purpose == CompositionPurpose::signal && preparationError.isEmpty() && (hides || !lights.empty() || reflective || restyled || hatches || !blends.empty() || streams)) {
            hiddenLines = std::make_shared<hidden::Bake>(std::make_shared<const Project>(project), project.frameRate, project.duration, reach, sampleRate);
            // The beam's rate sizes hatching, and what simplifying leaves for
            // it to draw: without them, any rate bakes the same.
            const auto simplifies = std::any_of(clips.begin(), clips.end(), [](const auto& clip) { return !clip.light && clip.maySimplify(); });
            hiddenLines->settings = {.hides = hides, .lights = !lights.empty(), .reflects = reflective, .restyles = restyled, .hatches = hatches, .blends = !blends.empty(), .particles = streams, .beamRate = hatches || simplifies ? beamRate : 0.0, .scope = project.scope};
            hiddenLines->loudness = loudness;
        }
    }

    // Geometry probe: the beam allocation at one phase of a static multiplexed
    // cycle. Output signals use BeamRenderer; tests use this direct time/phase
    // lookup to check the allocation.
    osci::Point sample(double time, double phase, double phaseSpan = 0, double timeSpan = 0, const LiveSourceFrames* liveFrames = nullptr) const {
        if (!std::isfinite(time) || !std::isfinite(phase) || !std::isfinite(phaseSpan) || phaseSpan < 0) { return {0, 0, 0, 0, 0, 0}; }
        const auto current = selectBeam(time, phase);
        if (current.clip == nullptr) { return {0, 0, 0, 0, 0, 0}; }
        return projectPoint(current.clip->sample(time, current.phase, phaseSpan * current.phaseScale, timeSpan, liveFrames), time);
    }

    struct BeamSelection {
        const PreparedClip* clip = nullptr;
        double phase = 0, phaseScale = 0;
    };

    BeamSelection selectBeam(double time, double phase) const {
        double allocation = 0.0;
        for (const auto& clip : clips) {
            if (!clip.light && clip.active(time) && clip.visible(time)) { allocation += clip.beam(time); }
        }
        if (!(allocation > 0.0)) { return {}; }
        auto cursor = phase * allocation;
        for (const auto& clip : clips) {
            if (clip.light || !clip.active(time) || !clip.visible(time)) { continue; }
            const auto share = clip.beam(time);
            if (cursor < share) { return {&clip, cursor / share, allocation / share}; }
            cursor -= share;
        }
        return {};
    }

    const PreparedCamera* camera(Id id) const {
        const auto found = std::find_if(cameras.begin(), cameras.end(), [id](const auto& item) { return item.id == id; });
        return found == cameras.end() ? nullptr : &*found;
    }
        const PreparedCamera* activeCamera(double time) const {
        if (cameras.empty()) {
            return nullptr;
        }
        const auto next = std::upper_bound(cameraCuts.begin(), cameraCuts.end(), time,
            [](double value, const auto& cut) { return value < cut.start; });
        if (next != cameraCuts.begin()) {
            const auto& cut = *(next - 1);
            if (time >= cut.start && time < cut.end) {
                return &cameras[cut.cameraIndex];
            }
        }
        return &cameras.front();
    }

    // The soundtrack's loudness by band, as far as preparation built it.
    const SoundtrackEnvelopes& soundtrackLoudness() const { return loudness; }
    bool hasCompositionEffects() const { return !effects.empty(); }
    const std::vector<PreparedEffect>& compositionEffects() const { return effects; }
    osci::Point applyCompositionEffects(osci::Point point, double time) const {
        return applyEffects(effects, point, time);
    }

    // Output space is the unit square. Geometry behind the camera has no
    // position; geometry far outside the frame is clamped and blanked so no
    // exported or live signal carries huge off-screen excursions.
    static constexpr float outputLimit = 8.0f;
    std::optional<osci::Point> projectVisible(osci::Point point, double time) const {
        if (!std::isfinite(time) || !point.hasFinitePosition()) {
            return std::nullopt;
        }
        return projectWorld(applyCompositionEffects(point, time), time);
    }
    // A point already in the scene, after every effect, as only the camera
    // places it: a reflection, found where the scene is seen in a mirror.
    std::optional<osci::Point> projectWorld(osci::Point point, double time) const {
        if (!std::isfinite(time) || !point.hasFinitePosition()) {
            return std::nullopt;
        }
        if (!cameras.empty()) {
            const auto& frame = frameAt(time);
            const auto projected = frame.has_value() ? PreparedCamera::project(*frame, point) : std::nullopt;
            if (!projected.has_value()) { return std::nullopt; }
            point = *projected;
        } else {
            // Empty camera collections retain the original fixed output
            // framing, in the float arithmetic it has always had.
            const auto depth = 4.0f - point.z;
            if (depth <= 0.05f) { return std::nullopt; }
            point.x *= 4.0f / depth;
            point.y *= 4.0f / depth;
            point.z = 1.0f;
        }
        if (!std::isfinite(point.x) || !std::isfinite(point.y)) { return std::nullopt; }
        if (std::abs(point.x) > outputLimit || std::abs(point.y) > outputLimit) {
            point.x = std::clamp(point.x, -outputLimit, outputLimit);
            point.y = std::clamp(point.y, -outputLimit, outputLimit);
            point.r = point.g = point.b = 0;
        }
        return point;
    }
    osci::Point projectPoint(osci::Point point, double time) const {
        return projectVisible(point, time).value_or(osci::Point(0, 0, 0, 0, 0, 0));
    }
    // A point of a clip in the scene, after everything that moves it but the
    // camera: what lights light.
    std::optional<Vec3> worldPoint(const PreparedClip& clip, osci::Point point, double time) const {
        point = applyCompositionEffects(clip.processPoint(point, time), time);
        if (!point.hasFinitePosition()) { return std::nullopt; }
        return Vec3 {point.x, point.y, point.z};
    }
    // A light while its clip plays: its anchor is where it is, and it shines
    // down its own -Z.
    std::optional<PreparedLight::State> lightAt(const PreparedLight& light, double time) const {
        if (!std::isfinite(time) || !light.clip.active(time)) { return std::nullopt; }
        const auto local = light.clip.localTime(time);
        const auto anchor = [&](std::size_t axis) { return static_cast<float>(light.clip.curves[anchorIndex + axis].evaluate(local)); };
        const osci::Point origin(anchor(0), anchor(1), anchor(2), -1, -1, -1);
        const auto at = applyCompositionEffects(light.clip.processPoint(origin, time), time);
        const auto ahead = applyCompositionEffects(light.clip.processPoint(osci::Point(anchor(0), anchor(1), anchor(2) - 1), time), time);
        if (!at.isFinite() || !ahead.hasFinitePosition()) { return std::nullopt; }
        PreparedLight::State state;
        state.kind = light.kind;
        state.position = {at.x, at.y, at.z};
        state.direction = (Vec3 {ahead.x, ahead.y, ahead.z} - state.position).normalized(1.0e-12).value_or(Vec3 {0, 0, -1});
        state.colour = {std::max(0.0f, at.r), std::max(0.0f, at.g), std::max(0.0f, at.b)};
        state.intensity = light.parameter("light.intensity", time);
        state.range = light.parameter("light.range", time);
        state.cone = light.parameter("light.cone", time);
        state.softness = light.parameter("light.softness", time) / 100;
        state.shadows = light.parameter("light.shadows", time) / 100;
        return state;
    }
    // Whether any light shines at a time: without one, everything is as bright as it is.
    bool lit(double time) const {
        return std::any_of(lights.begin(), lights.end(), [&](const PreparedLight& light) { return light.clip.active(time); });
    }
    // Whether anything shown at a time draws itself other than by its edges.
    bool restyles(double time) const {
        return std::any_of(clips.begin(), clips.end(), [&](const PreparedClip& clip) { return !clip.light && clip.active(time) && clip.visible(time) && !clip.lines(time).plain(); });
    }
    // Whether anything shown at a time is solid.
    bool solids(double time) const {
        return std::any_of(clips.begin(), clips.end(), [&](const PreparedClip& clip) { return !clip.light && clip.active(time) && clip.visible(time) && clip.solid(time) > 0; });
    }
    // Whether anything shown at a time reflects.
    bool reflects(double time) const {
        return std::any_of(clips.begin(), clips.end(), [&](const PreparedClip& clip) { return !clip.light && clip.active(time) && clip.visible(time) && clip.reflects(time) > 0; });
    }
    // The eye the frame is seen from, in the scene: the active camera's, or
    // without cameras the fixed framing's, four units in front of the
    // middle looking back at it.
    std::optional<PreparedCamera::Frame> viewpoint(double time) const { return frameAt(time); }
    // A world point in the active camera's eye space (x right, y up, z along
    // its view), or the fixed framing's without cameras, as projectVisible
    // sees it before dividing by depth.
    std::optional<Vec3> eyePoint(osci::Point point, double time) const {
        if (!std::isfinite(time) || !point.hasFinitePosition()) { return std::nullopt; }
        point = applyCompositionEffects(point, time);
        const auto& frame = frameAt(time);
        if (!frame.has_value()) { return std::nullopt; }
        const auto offset = Vec3 {point.x, point.y, point.z} - frame->position;
        return Vec3 {offset.dot(frame->right), offset.dot(frame->up), offset.dot(frame->forward)};
    }

private:
    // The frame of the camera shown at a time, or the fixed framing's
    // without cameras.
    const std::optional<PreparedCamera::Frame>& frameAt(double time) const {
        return views.at(time, [&] {
            const auto* camera = activeCamera(time);
            return camera != nullptr ? camera->frame(time) : std::optional(PreparedCamera::fixedFrame());
        });
    }
    TimeCache<std::optional<PreparedCamera::Frame>> views;

public:

    double duration;
    double sampleRate = 48000;
    // How many times a second the beam draws the picture: the Scope's
    // Frequency, at the start (`beamRate`) or at `time` when it is keyed or
    // modulated.
    double beamRate = 60;
    bool steadyBeamRate = true;
    double beamRateAt(double time) const { return steadyBeamRate ? beamRate : beam.value(beamFrequencyIndex, time); }
    ScopeProfile scope;
    std::uint64_t publicationRevision = 0;
    juce::String preparationError;
    PreparedSoundtrack soundtrack;
    std::vector<PreparedClip> clips;
    // Clips that turn into others where they overlap (those that only fade
    // say so themselves), what is inside others first.
    std::vector<PreparedBlend> blends;
    // For culling: those of them a glitch tears, with it, by their place in `clips`.
    std::map<std::size_t, PreparedClip> torn;
    std::vector<PreparedLight> lights;
    std::vector<PreparedCamera> cameras;
    // What the Scope shows (wider than the frame on a wide canvas), which
    // hidden lines are removed across, and the frames with them removed, when
    // something solid hides them.
    hidden::Reach hiddenLineReach;
    std::shared_ptr<hidden::Bake> hiddenLines;
    PreparedBeam beam;

private:
    // What a Music modulator gives: how loud its part of the soundtrack is, or
    // a jump at each hit in it.
    std::shared_ptr<const SoundtrackEnvelope> musicFor(const Modulation& shape, const Project& project, const std::atomic<bool>* cancel) {
        const auto band = static_cast<std::size_t>(shape.band);
        auto [sound, heard] = listeningTo(shape.track, project, cancel);
        if (shape.follows != MusicFollows::loudness) {
            if (heard.spectrum == nullptr) { heard.spectrum = Heard::all().spectrum(sound, duration, cancel); }
        } else if (heard[band] == nullptr) {
            heard[band] = Heard::all().loudness(sound, duration, shape.band, cancel);
        }
        return musicEnvelope(heard, shape);
    }
    // All that plays, or one track by itself, and what has been heard of it.
    struct Listening {
        const PreparedSoundtrack& sound;
        SoundtrackEnvelopes& heard;
    };
    Listening listeningTo(Id track, const Project& project, const std::atomic<bool>* cancel) {
        if (track == 0) { return {soundtrack, loudness}; }
        const auto found = byThemselves.find(track);
        auto& alone = found != byThemselves.end() ? found->second : byThemselves.emplace(track, std::pair(PreparedSoundtrack(project, cancel, track), SoundtrackEnvelopes {})).first->second;
        return {alone.first, alone.second};
    }
    SoundtrackEnvelopes loudness;
    std::map<Id, std::pair<PreparedSoundtrack, SoundtrackEnvelopes>> byThemselves;
    struct PreparedCameraCut {
        double start, end;
        std::size_t cameraIndex;
    };
    std::vector<PreparedCameraCut> cameraCuts;
    std::vector<PreparedEffect> effects;
};
}
