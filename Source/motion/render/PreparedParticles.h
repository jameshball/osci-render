#pragma once

#include "ClipSources.h"
#include "LiveParticles.h"
#include "ParticleSource.h"
#include "PreparedClip.h"
#include "PreparedDrivers.h"
#include <algorithm>
#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace motion {
// Which of a clip's own properties each of its particles has as it is born:
// where it is, how it is turned and scaled, and its colour. The rest, its
// opacity and share of the beam, act on all of them at once.
constexpr bool bornWith(std::size_t property) { return property <= scaleIndex + 2 || (property >= colourIndex && property < colourIndex + 3); }

// Works out clips' particles as a composition is prepared: what sets them off,
// and what they come out of and are drawn as, which are clips too.
class PreparedParticles {
public:
    // `drivers`: what moves the rest of the composition. `hits`: what a Music
    // modulator gives, null until what it follows has been listened to.
    // `silent`: whether a track it listens to (0: all of them) has no sound.
    // `live`: what one gives from sounds coming in, where it is drawn as they do.
    PreparedParticles(const Project& project, PreparedDrivers& drivers, PreparedDrivers::Loudness hits, std::function<bool(Id)> silent, PreparedDrivers::Live live = {})
        : project(project), drivers(drivers), born(hits), hits(std::move(hits)), silent(std::move(silent)), live(std::move(live)) {}

    // Every one of a clip's particles there will be, in its scope's space:
    // where each starts and goes is set as it is born, by its clip's
    // values then. `deep`: how many clips it came through to here.
    particles::Swarm swarmOf(const Composition& scope, const ClipTiming& scopeClock, const Clip& clip, int deep = 0) {
        const auto as = settingsOf(born, scope, scopeClock, clip);
        const auto timing = clip.timing(scope.tempo());
        particles::Emitter emitter;
        emitter.until = timing.localTime(timing.end());
        emitter.seed = clip.particles.seed;
        emitter.steady = as.steady;
        emitter.dials = as.dials;
        emitter.pose = as.pose;
        emitter.feeds = feeds(scope, scopeClock, clip);
        emitter.bursts = burstsOf(scope, scopeClock, clip);
        particles::Swarm source;
        const auto* parent = clip.particles.from != 0 && deep < particles::deepest ? findClip(scope, clip.particles.from) : nullptr;
        if (parent != nullptr && hasOwnLines(project.assets, *parent)) {
            auto drawing = std::make_shared<Drawing>(drawingOf(*parent, scope, scopeClock));
            emitter.lines = [drawing, timing](double time, double along) { return drawing->place(timing.projectTime(time), along); };
        }
        emitter.figure = figureOf(scope, scopeClock, clip, as.dials(0).many);
        if (parent != nullptr && comesOutOfParticles(project.assets, scope, clip)) {
            source = swarmOf(scope, scopeClock, *parent, deep + 1);
            emitter.source = &source;
            emitter.fromSource = [theirs = parent->timing(scope.tempo()), timing](double time) { return timing.localTime(theirs.projectTime(time)); };
            emitter.toSource = [theirs = parent->timing(scope.tempo()), timing](double time) { return theirs.localTime(timing.projectTime(time)); };
        }
        return particles::Swarm::made(emitter);
    }
    // Those that sounds coming in set off, or that come out of such: null when
    // nothing here does.
    std::shared_ptr<LiveParticles> liveOf(const Composition& scope, const ClipTiming& scopeClock, const Clip& clip, int deep = 0) {
        if (!live) { return nullptr; }
        const auto* parent = clip.particles.from != 0 && deep < particles::deepest ? findClip(scope, clip.particles.from) : nullptr;
        const auto out = parent != nullptr && comesOutOfParticles(project.assets, scope, clip);
        std::vector<PreparedModulator::Live> strikes;
        for (const auto* modulator : burstsSetOffBy(scope, clip)) {
            auto coming = live(modulator->shape);
            strikes.insert(strikes.end(), std::make_move_iterator(coming.begin()), std::make_move_iterator(coming.end()));
        }
        auto above = out ? liveOf(scope, scopeClock, *parent, deep + 1) : nullptr;
        if (strikes.empty() && above == nullptr) { return nullptr; }
        auto still = !strikes.empty() && out && above == nullptr ? std::make_shared<const particles::Swarm>(swarmOf(scope, scopeClock, *parent, deep + 1)) : nullptr;
        const auto as = settingsOf(drivers, scope, scopeClock, clip);
        const auto timing = clip.timing(scope.tempo());
        const auto drawing = parent != nullptr && hasOwnLines(project.assets, *parent) ? std::make_shared<const Drawing>(drawingOf(*parent, scope, scopeClock)) : nullptr;
        // As many of a drawing's corners as there is time for of about as many
        // of them as there usually are: how many a hit sets off isn't known.
        const auto figure = figureOf(scope, scopeClock, clip, std::max(84.0, as.dials(0).many));
        auto thrown = [as, timing, scopeClock, drawing, figure, seed = clip.particles.seed, feeds = feeds(scope, scopeClock, clip)](double projectTime) {
            const auto scopeTime = scopeClock.localTime(projectTime);
            const auto local = timing.localTime(scopeTime);
            particles::Emitter emitter;
            emitter.seed = seed;
            emitter.feeds = feeds;
            emitter.figure = figure;
            emitter.dials = [dials = as.dials(local)](double) { return dials; };
            emitter.pose = [pose = as.pose(local)](double) { return pose; };
            if (drawing != nullptr) { emitter.lines = [drawing, scopeTime](double, double along) { return drawing->place(scopeTime, along); }; }
            return emitter;
        };
        const auto sourceTime = [theirs = out ? parent->timing(scope.tempo()) : timing, scopeClock](double projectTime) { return theirs.localTime(scopeClock.localTime(projectTime)); };
        return std::make_shared<LiveParticles>(std::move(thrown), std::move(strikes), std::move(above), std::move(still), sourceTime);
    }
    // When the music sets off a clip's bursts, in the clip's own time;
    // nothing where it doesn't. `heard`: false if it has yet to be listened to.
    std::optional<std::vector<double>> burstsOf(const Composition& scope, const ClipTiming& scopeClock, const Clip& clip, bool* heard = nullptr) const {
        const auto modulators = burstsSetOffBy(scope, clip);
        if (modulators.empty()) { return std::nullopt; }
        std::vector<double> bursts;
        const auto timing = clip.timing(scope.tempo());
        const auto until = timing.localTime(timing.end());
        for (const auto* modulator : modulators) {
            const auto music = hits(modulator->shape);
            if (music == nullptr) {
                if (heard != nullptr) { *heard = silent(modulator->shape.track); }
                continue;
            }
            for (const auto hit : music->hits) {
                const auto local = timing.localTime(scopeClock.localTime(hit));
                if (local >= 0 && local <= until) { bursts.push_back(local); }
            }
        }
        std::sort(bursts.begin(), bursts.end());
        return bursts;
    }

private:
    // A clip's own settings, and where it is, at any of its own times, as
    // `by` moves them.
    struct Settings {
        std::function<particles::Dials(double)> dials;
        std::function<particles::Pose(double)> pose;
        // Whether neither ever changes.
        bool steady = false;
    };
    Settings settingsOf(PreparedDrivers& by, const Composition& scope, const ClipTiming& scopeClock, const Clip& clip) {
        const auto& specs = generator_specs::particles;
        const auto curves = std::make_shared<std::array<Curve, objectPropertySpecs.size()>>();
        const auto dialled = std::make_shared<std::vector<Curve>>(specs.size());
        by.driveAll(*curves, clip.properties, objectPropertySpecs, scope, scopeClock, clip.id);
        by.driveAll(*dialled, clip.properties, specs, scope, scopeClock, clip.id);
        const auto spatial = prepareSpatial(clip.spatialPath, clip.quaternionRotation, *curves);
        const auto another = std::any_of(specs.begin(), specs.end(), [&clip](const auto& spec) { return spec.group == "End colour" && clip.properties.contains(std::string(spec.id)); });
        Settings as;
        as.steady = std::all_of(dialled->begin(), dialled->end(), [](const Curve& curve) { return curve.steady(); });
        for (std::size_t index = 0; index < curves->size(); ++index) { as.steady = as.steady && (!bornWith(index) || (*curves)[index].steady()); }
        as.dials = [curves, dialled, another, choice = clip.particles](double time) {
            namespace dial = generator_specs::particle_index;
            const auto value = [&](std::size_t index) { return generator_specs::particles[index].clamp((*dialled)[index].evaluate(time)); };
            particles::Dials dials;
            dials.way = choice.way;
            dials.look = choice.look;
            for (const auto& field : particles::dialFields) { dials.*field.dial = value(field.index); }
            dials.area = {value(dial::width), value(dial::height), value(dial::depth)};
            dials.colour = {(*curves)[colourIndex].evaluate(time), std::clamp((*curves)[colourIndex + 1].evaluate(time), 0.0, 100.0), std::clamp((*curves)[colourIndex + 2].evaluate(time), 0.0, 100.0)};
            dials.ends = another ? Hsb {value(dial::endsHue), value(dial::endsSaturation), value(dial::endsBrightness)} : dials.colour;
            if (value(dial::lowest) > generator_specs::noFloor) { dials.floor = value(dial::lowest); }
            return dials;
        };
        as.pose = [curves, spatial](double time) {
            const auto at = TransformPose::at(*curves, time, spatial.get());
            particles::Pose pose;
            pose.position = {at.translation[0], at.translation[1], at.translation[2]};
            pose.scale = {at.scale[0], at.scale[1], at.scale[2]};
            for (std::size_t axis = 0; axis < 3; ++axis) { pose.axes[axis] = {at.rotation[0][axis], at.rotation[1][axis], at.rotation[2][axis]}; }
            return pose;
        };
        return as;
    }
    // Whether others come out of where a clip's end.
    bool feeds(const Composition& scope, const ClipTiming& scopeClock, const Clip& clip) const {
        return std::any_of(scope.tracks.begin(), scope.tracks.end(), [&](const auto& track) {
            return std::any_of(track.clips.begin(), track.clips.end(), [&](const auto& other) { return other.particles.from == clip.id && other.particles.way == particles::Way::burst && !burstsOf(scope, scopeClock, other).has_value(); });
        });
    }
    // The clip each is drawn as, if that's what they are drawn as, `many` of it.
    std::shared_ptr<const particles::Figure> figureOf(const Composition& scope, const ClipTiming& scopeClock, const Clip& clip, double many) {
        const auto* figure = clip.particles.look == particles::Look::clip ? findClip(scope, clip.particles.drawnAs) : nullptr;
        if (figure == nullptr || !hasOwnLines(project.assets, *figure)) { return nullptr; }
        const auto drawing = drawingOf(*figure, scope, scopeClock);
        if (drawing.source == nullptr) { return nullptr; }
        const auto pose = drawing.poseAt(drawing.clock.start);
        return particles::figureOf(*drawing.source, drawing.source->frameIndex(drawing.clock.offset), [&pose](Vec3 at) { return pose(at); }, many);
    }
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
            // From where what it shows begins, which is before it does when
            // it was cut in two: what came off it then is still in the air.
            const auto local = clock.localTime(std::clamp(scopeTime, std::min(clock.start, clock.projectTime(0)), std::nextafter(clock.end(), clock.start)));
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
    Drawing drawingOf(const Clip& clip, const Composition& scope, const ClipTiming& scopeClock) {
        Drawing drawing;
        const auto asset = findAsset(project.assets, clip.asset);
        drawing.clock = clip.timing(scope.tempo());
        const auto contentEnd = drawing.clock.localTime(drawing.clock.end());
        drawing.source = clip.luaBake != nullptr && clip.luaBake->source != nullptr ? clip.luaBake->source : asset->source;
        if (const auto* generator = generatorOf(*asset); generator != nullptr) {
            std::vector<Curve> parameters(generator->parameters.size());
            drivers.driveAll(parameters, clip.properties, generator->parameters, scope, scopeClock, clip.id);
            drawing.source = generatedBy(project, *generator, parameters, contentEnd);
        } else if (isFractal(asset->extension)) {
            const auto drawn = grownBy(project, drivers, *asset, clip, scope, scopeClock, contentEnd);
            if (drawn != nullptr) { drawing.source = drawn; }
        }
        drivers.driveAll(drawing.curves, clip.properties, objectPropertySpecs, scope, scopeClock, clip.id);
        drawing.spatial = prepareSpatial(clip.spatialPath, clip.quaternionRotation, drawing.curves);
        drawing.effects = prepareEffects(clip.effects);
        drivers.driveEffects(drawing.effects, clip.effects, scope, scopeClock);
        return drawing;
    }

    const Project& project;
    PreparedDrivers& drivers;
    // Particles are as many as the hits make them wherever they are drawn.
    PreparedDrivers born;
    PreparedDrivers::Loudness hits;
    std::function<bool(Id)> silent;
    PreparedDrivers::Live live;
};
}
