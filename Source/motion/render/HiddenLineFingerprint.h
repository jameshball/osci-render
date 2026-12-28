#pragma once

#include "CompositionRenderer.h"
#include "SurfaceLines.h"
#include <bit>
#include <vector>

namespace motion::hidden {
// Everything a frame's hidden lines and lighting depend on at a time, as
// numbers: the active camera and its view, each light, then for each clip
// whether it plays and shows, which drawing of its source it shows, and every
// pose and effect setting along its chain (its colour aside: that is applied
// as the beam draws, after what is baked, except where a mirror shows it,
// which bakes its colour into the reflection, or a camera hatches). Two times with equal
// fingerprints cull to the same frame, so a bake can reuse one for the other:
// a still stretch of a project costs one frame.
class Fingerprint {
public:
    void take(const PreparedComposition& composition, double time) {
        values.clear();
        const auto* camera = composition.activeCamera(time);
        // Hatching, as reflections do, bakes the colours it is drawn in.
        const auto hatching = camera != nullptr ? camera->hatching(time) : 0.0;
        const auto blending = std::any_of(composition.blends.begin(), composition.blends.end(), [time](const PreparedBlend& blend) { return blend.active(time); });
        colours = composition.reflects(time) || hatching > 0 || blending;
        for (const auto& blend : composition.blends) {
            if (blend.active(time)) { add(static_cast<double>(blend.kind), static_cast<double>(blend.pieces), blend.start, blend.end, blend.share(time), blend.letters ? 1.0 : 0.0, blend.single ? 1.0 : 0.0); }
        }
        // Which piece of one goes to which of the other is worked out as they
        // are half way through.
        for (const auto& blend : composition.blends) {
            if (!blend.active(time) || blend.kind != BlendKind::morph) { continue; }
            const auto middle = (blend.start + blend.end) / 2;
            for (const auto* side : {&blend.from, &blend.to}) {
                for (const auto index : *side) {
                    const auto& clip = composition.clips[index];
                    if (!clip.active(middle)) { continue; }
                    add(clip.source != nullptr ? static_cast<double>(clip.source->frameIndex(clip.sourceTime(middle))) : 0.0);
                    addStage(clip, clip.drawnAt(middle));
                    for (const auto& ancestor : clip.ancestors) { addStage(ancestor, clip.drawnAt(middle)); }
                    addEffects(clip.rootEffects, clip.drawnAt(middle));
                }
            }
        }
        if (blending) {
            // How much of the beam each side takes.
            for (const auto& blend : composition.blends) {
                if (!blend.active(time)) { continue; }
                for (const auto* side : {&blend.from, &blend.to}) {
                    for (const auto index : *side) { add(composition.clips[index].active(time) ? composition.clips[index].beam(time) : 0.0); }
                }
            }
            // Which tear each glitch in one is on.
            for (const auto& [index, clip] : composition.torn) {
                if (!clip.active(time)) { continue; }
                clip.eachEffectAt(clip.drawnAt(time), [&](const PreparedEffect& effect, double local) {
                    if (effect.leftOut) { addEffect(effect, local); }
                });
            }
        }
        add(camera != nullptr ? static_cast<double>(camera - composition.cameras.data()) : -1.0);
        if (camera != nullptr) {
            add(hatching, hatching > 0 ? static_cast<double>(camera->hatchDetail(time)) : 0.0);
            const auto view = camera->frame(time);
            if (view.has_value()) {
                for (const auto& axis : {view->position, view->right, view->up, view->forward}) { add(axis.x, axis.y, axis.z); }
                add(view->focalLength);
            }
        }
        addEffects(composition.compositionEffects(), time);
        // Each light that shines, as it shines: its colour lights what is baked.
        for (const auto& light : composition.lights) {
            add(light.clip.active(time) ? 1.0 : 0.0);
            const auto state = composition.lightAt(light, time);
            if (!state.has_value()) { continue; }
            add(static_cast<double>(state->kind), state->position.x, state->position.y, state->position.z, state->direction.x, state->direction.y, state->direction.z);
            add(state->colour[0], state->colour[1], state->colour[2], state->intensity, state->range, state->cone, state->softness, state->shadows);
        }
        for (const auto& clip : composition.clips) {
            const auto active = clip.active(time);
            add(active ? 1.0 : 0.0);
            if (!active) { continue; }
            add(clip.visible(time) ? 1.0 : 0.0, clip.liveIdentity != nullptr ? 1.0 : 0.0, clip.lit(time), clip.reflects(time), clip.solid(time));
            const auto lines = clip.lines(time);
            // Its noise's turn is 0 while it draws no noise.
            add(lines.edges, lines.outline, lines.detail, lines.noiseTurn, lines.simplify);
            for (const auto amount : lines.patterns) { add(amount); }
            // The drawing it shows (frames that repeat one are the same), or
            // for a point source the frame and which frames they are.
            const auto frame = clip.source != nullptr ? clip.source->frameIndex(clip.sourceTime(time)) : 0;
            const auto* drawing = clip.source != nullptr ? clip.source->drawingAt(frame) : nullptr;
            const auto* points = clip.source != nullptr ? clip.source->pointFrames() : nullptr;
            add(drawing != nullptr ? static_cast<double>(drawing->serial()) : -2.0 - static_cast<double>(frame), points != nullptr ? static_cast<double>(points->serial()) : 0.0);
            if (clip.particles != nullptr && clip.particles->swarm != nullptr) { add(static_cast<double>(clip.particles->source->sharedDrawingAt(0)->serial()), static_cast<double>(clip.particles->frameAt(clip.particlesAt(time)))); }
            // A copy Delay makes is posed as the clip was a moment before.
            const auto drawn = clip.drawnAt(time);
            add(clip.brightness(time));
            if (clip.music.has_value()) {
                const auto& place = clip.music->at(drawn);
                add(place.at.x, place.at.y, place.at.z, place.turn, place.size.x, place.size.y, place.size.z, place.angle);
                // A ridge's heights are looked up as it is drawn.
                if (clip.music->whole().kind == GeneratorKind::landscape) { add(place.heard, place.back, place.gain, clip.music->whole().heights != nullptr ? static_cast<double>(clip.music->whole().heights->serial) : 0.0); }
            }
            addStage(clip, drawn);
            for (const auto& ancestor : clip.ancestors) { addStage(ancestor, drawn); }
            addEffects(clip.rootEffects, drawn);
        }
    }
    bool operator==(const Fingerprint& other) const { return values == other.values; }
    // The fingerprint in a word, for a bake to find frames by: FNV-1a over
    // every value's bits.
    std::uint64_t hash() const {
        std::uint64_t result = 14695981039346656037ull ^ values.size();
        for (const auto value : values) {
            const auto bits = std::bit_cast<std::uint64_t>(value == 0 ? 0.0 : value);
            for (int byte = 0; byte < 8; ++byte) {
                result ^= (bits >> (8 * byte)) & 0xff;
                result *= 1099511628211ull;
            }
        }
        return result;
    }

private:
    template <typename... Values>
    void add(Values... more) { (values.push_back(static_cast<double>(more)), ...); }
    void addPose(const TransformPose& pose) {
        for (std::size_t axis = 0; axis < 3; ++axis) { add(pose.scale[axis], pose.translation[axis], pose.anchor[axis]); }
        for (const auto& row : pose.rotation) { add(row[0], row[1], row[2]); }
        if (colours) { add(pose.colour[0], pose.colour[1], pose.colour[2]); }
    }
    void addEffects(const std::vector<PreparedEffect>& effects, double time) {
        for (const auto& effect : effects) { addEffect(effect, time); }
    }
    void addEffect(const PreparedEffect& effect, double time) {
        const auto parameters = effect.parametersAt(time);
        add(parameters.active ? 1.0 : 0.0);
        if (!parameters.active) { return; }
        add(static_cast<double>(effect.kind), static_cast<double>(effect.copy));
        for (std::size_t index = 0; index < effect.count; ++index) { add(parameters.values[index]); }
        if (effect.kind == EffectKind::glitch) { add(static_cast<double>(parameters.tear)); }
        if (effect.kind == EffectKind::jelly) { addJelly(effect.jellyAt(time)); }
    }
    // How it moved before, not where it is now, is what shapes it.
    void addJelly(const jelly::Shape& shape) {
        add(shape.active ? 1.0 : 0.0);
        if (!shape.active) { return; }
        add(shape.foot, shape.top, shape.middleX, shape.middleZ, shape.widest, shape.drop.x, shape.drop.y, shape.drop.z);
        for (std::size_t layer = 0; layer < jelly::layerCount; ++layer) {
            add(shape.tall[layer], shape.lean[layer].x, shape.lean[layer].y, shape.lean[layer].z);
            for (const auto& column : shape.turn[layer].columns) { add(column.x, column.y, column.z); }
        }
    }
    void addStage(const PreparedClipStage& stage, double time) {
        const auto local = stage.localTime(time), scope = stage.scopeTime(time);
        addPose(TransformPose::at(stage.curves, local, stage.spatial.get()));
        addEffects(stage.effects, local);
        addEffects(stage.trackEffects, scope);
        for (const auto& group : stage.groups) {
            addPose(TransformPose::at(group.curves, scope, group.spatial.get()));
            addEffects(group.effects, scope);
        }
        addEffects(stage.compositionEffects, scope);
    }

    std::vector<double> values;
    // Whether colours count: when something reflects.
    bool colours = false;
};
}
