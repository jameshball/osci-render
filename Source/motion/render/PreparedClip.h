#pragma once

#include "../model/Document.h"
#include "../model/SpatialMotion.h"
#include "../model/PreparedSource.h"
#include "../model/ColourSpace.h"
#include "../live/LiveSourceFrames.h"
#include "ClipBlends.h"
#include "MusicShape.h"
#include "LiveParticles.h"
#include "ParticleSource.h"
#include "PreparedEffects.h"
#include "TimeCache.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <numbers>
#include <optional>
#include <vector>

namespace motion {
inline std::shared_ptr<const PreparedSpatial> prepareSpatial(bool path, bool quaternion, const std::array<Curve, objectPropertySpecs.size()>& curves) {
    auto spatial = std::make_shared<PreparedSpatial>();
    if (path) { spatial->path = PreparedPath::prepare(curves[0], curves[1], curves[2]); }
    if (quaternion) { spatial->orientation = PreparedOrientation::prepare(curves[3], curves[4], curves[5]); }
    if (spatial->path == nullptr && spatial->orientation == nullptr) { return nullptr; }
    return spatial;
}

// How a surface draws itself: its own lines (edges), its outline as the
// camera sees it, and patterns over it (in Pattern order: spiral, noise,
// slices, rings), each as a brightness 0..1, and how many
// lines across a pattern draws, and how far round its loop the noise has
// morphed (turns; 0 while it draws no noise). Groups dim its edges, add
// their outline and patterns, and move its noise on by theirs.
struct LineStyle {
    static constexpr std::size_t noisePattern = specIndex(objectPropertySpecs, "noise") - patternsIndex;
    double edges = 1, outline = 0;
    std::array<double, patternCount> patterns {};
    double detail = objectPropertySpecs[fillDetailIndex].defaultValue;
    double noiseTurn = 0;
    double simplify = 0;
    bool plain() const { return edges == 1 && outline == 0 && simplify == 0 && std::all_of(patterns.begin(), patterns.end(), [](double amount) { return amount == 0; }); }
    void include(const LineStyle& outer) {
        edges *= outer.edges;
        outline = std::max(outline, outer.outline);
        simplify = std::max(simplify, outer.simplify);
        for (std::size_t pattern = 0; pattern < patternCount; ++pattern) { patterns[pattern] = std::max(patterns[pattern], outer.patterns[pattern]); }
    }
};

// The turns a noise's flow (turns a second) has carried it by a time: the
// area under the flow from 0, so a flow eased down slows the noise rather
// than running it back. Exact for a steady flow; otherwise Simpson's rule
// over cells of a fixed step, split at its keys, finely enough to follow a
// modulator driving it. The cells are summed once over the times a layer
// plays, so a frame looks its turn up rather than adding it all up again.
class NoiseFlow {
public:
    NoiseFlow() = default;
    // Sums the cells from 0 to cover `from` to `to`, in the flow's own time.
    NoiseFlow(const Curve& flow, double from, double to) {
        if (flow.steady() || !std::isfinite(from) || !std::isfinite(to)) { return; }
        const auto low = std::min({0.0, from, to}), high = std::max({0.0, from, to});
        const auto driven = flow.linked() || (flow.drivers != nullptr && !flow.drivers->routes.empty());
        rate = std::min(driven ? 60.0 : 8.0, maximumCells / std::max(high - low, 1.0));
        first = std::floor(low * rate);
        areas.assign(static_cast<std::size_t>(std::floor(high * rate) + 2 - first), 0.0);
        // From 0 outward either way, so an area is the same whatever the span.
        const auto zero = static_cast<std::size_t>(-first);
        for (auto cell = zero; cell + 1 < areas.size(); ++cell) { areas[cell + 1] = areas[cell] + across(flow, edge(cell), edge(cell + 1)); }
        for (auto cell = zero; cell > 0; --cell) { areas[cell - 1] = areas[cell] - across(flow, edge(cell - 1), edge(cell)); }
    }
    // The turns by `time`; past the cells summed, summed afresh.
    double at(const Curve& flow, double time) const {
        if (flow.steady() || !std::isfinite(time)) { return flow.evaluate(0) * time; }
        const auto cell = std::floor(time * rate) - first;
        if (!(cell >= 0 && cell < static_cast<double>(areas.size()))) { return NoiseFlow(flow, time, time).at(flow, time); }
        const auto index = static_cast<std::size_t>(cell);
        return areas[index] + across(flow, edge(index), time);
    }

private:
    static constexpr double maximumCells = 1 << 18;
    double rate = 8, first = 0;
    // The area at each cell's start, from 0; cells are 1 / rate long.
    std::vector<double> areas;

    double edge(std::size_t index) const { return (first + static_cast<double>(index)) / rate; }
    // Simpson's rule over part of a cell, either side of any key in it.
    static double across(const Curve& flow, double from, double to) {
        const auto& keys = flow.keyframes();
        auto key = std::upper_bound(keys.begin(), keys.end(), from, [](double time, const Keyframe& value) { return time < value.time; });
        double area = 0;
        for (; key != keys.end() && key->time < to; ++key) {
            area += simpson(flow, from, key->time);
            from = key->time;
        }
        return area + simpson(flow, from, to);
    }
    static double simpson(const Curve& flow, double from, double to) {
        return (to - from) / 6 * (flow.evaluate(from) + 4 * flow.evaluate((from + to) / 2) + flow.evaluate(to));
    }
};

// A percentage curve as 0..1 at a time; `otherwise` where it isn't finite.
inline double fractionAt(const Curve& curve, double time, double otherwise) {
    const auto value = curve.evaluate(time) / 100;
    return std::isfinite(value) ? std::clamp(value, 0.0, 1.0) : otherwise;
}

// A transform's curves evaluated at one time: the anchor taken away, scale,
// then rotation (Euler X, Y, Z, or a keyed orientation after modulation
// offsets), then translation (along a spatial path when there is one), and
// colour gains dimmed by the opacity. Evaluated once, it applies to any number
// of points.
struct TransformPose {
    using Matrix = std::array<std::array<float, 3>, 3>;
    std::array<float, 3> scale {1, 1, 1}, translation {}, colour {1, 1, 1}, anchor {};
    Matrix rotation {{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};

    static TransformPose at(const std::array<Curve, objectPropertySpecs.size()>& curves, double time, const PreparedSpatial* spatial) {
        TransformPose pose;
        constexpr auto radians = std::numbers::pi / 180.0;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            pose.scale[axis] = static_cast<float>(curves[6 + axis].evaluate(time));
            pose.anchor[axis] = static_cast<float>(curves[anchorIndex + axis].evaluate(time));
        }
        // A linked rotation axis replaces its keys, so orientation interpolation
        // only applies while every rotation axis is keyed.
        const bool oriented = spatial != nullptr && spatial->orientation != nullptr && !curves[3].linked() && !curves[4].linked() && !curves[5].linked();
        if (oriented) {
            // Keys set the orientation; modulation adds Euler offsets in object
            // space before it.
            std::array<double, 3> extra {};
            for (std::size_t axis = 0; axis < 3; ++axis) {
                const auto& curve = curves[3 + axis];
                const auto keyed = curve.evaluateBase(time);
                extra[axis] = (curve.evaluateWith(keyed, time) - keyed) * radians;
            }
            const auto orientation = spatial->orientation->at(time);
            Matrix keyed {};
            for (std::size_t column = 0; column < 3; ++column) {
                const auto basis = orientation.rotate(column == 0, column == 1, column == 2);
                for (std::size_t row = 0; row < 3; ++row) { keyed[row][column] = static_cast<float>(basis[row]); }
            }
            pose.rotation = multiply(keyed, euler(extra[0], extra[1], extra[2]));
        } else {
            pose.rotation = euler(curves[3].evaluate(time) * radians, curves[4].evaluate(time) * radians, curves[5].evaluate(time) * radians);
        }
        if (spatial != nullptr && spatial->path != nullptr) {
            const auto position = spatial->path->at(time);
            for (std::size_t axis = 0; axis < 3; ++axis) {
                const auto& curve = curves[axis];
                pose.translation[axis] = static_cast<float>(curve.linked() ? curve.evaluate(time) : curve.evaluateWith(position[axis], time));
            }
        } else {
            for (std::size_t axis = 0; axis < 3; ++axis) { pose.translation[axis] = static_cast<float>(curves[axis].evaluate(time)); }
        }
        const auto opacity = static_cast<float>(opacityAt(curves, time));
        const auto rgb = hsbToRgb({curves[colourIndex].evaluate(time), curves[colourIndex + 1].evaluate(time), curves[colourIndex + 2].evaluate(time)});
        for (std::size_t channel = 0; channel < 3; ++channel) { pose.colour[channel] = static_cast<float>(rgb[channel]) * opacity; }
        return pose;
    }
    // Opacity as a 0..1 gain; a modulated value past either end is clamped.
    static double opacityAt(const std::array<Curve, objectPropertySpecs.size()>& curves, double time) { return fractionAt(curves[opacityIndex], time, 0.0); }
    // How far lights light it, 0..1.
    static double litAt(const std::array<Curve, objectPropertySpecs.size()>& curves, double time) { return fractionAt(curves[litIndex], time, 1.0); }
    // How brightly it reflects, 0..1.
    static double reflectsAt(const std::array<Curve, objectPropertySpecs.size()>& curves, double time) { return fractionAt(curves[reflectsIndex], time, 0.0); }
    // How far its faces hide what is behind them, 0..1.
    static double solidAt(const std::array<Curve, objectPropertySpecs.size()>& curves, double time) { return fractionAt(curves[solidIndex], time, 0.0); }
    // Whether a property may be other than its default at some time: keys,
    // a link or modulators can move it.
    static bool mayDifferCurve(const Curve& curve, double usual) {
        return curve.base != usual || curve.drivers != nullptr || std::any_of(curve.keyframes().begin(), curve.keyframes().end(), [usual](const Keyframe& key) { return key.value != usual; });
    }
    static bool mayDiffer(const std::array<Curve, objectPropertySpecs.size()>& curves, std::size_t index) { return mayDifferCurve(curves[index], objectPropertySpecs[index].defaultValue); }
    static bool mayReflect(const std::array<Curve, objectPropertySpecs.size()>& curves) { return mayDiffer(curves, reflectsIndex); }
    // Solid unless it is a wireframe throughout.
    static bool mayBeSolid(const std::array<Curve, objectPropertySpecs.size()>& curves) { return mayDifferCurve(curves[solidIndex], 0); }
    // Whether it may draw itself other than by its edges alone.
    static bool mayRestyle(const std::array<Curve, objectPropertySpecs.size()>& curves) {
        for (auto index = edgesIndex; index < patternsIndex + patternCount; ++index) {
            if (mayDiffer(curves, index)) { return true; }
        }
        return false;
    }
    static bool maySimplify(const std::array<Curve, objectPropertySpecs.size()>& curves) { return mayDiffer(curves, simplifyIndex); }
    // How far round its loop the noise is at a time: its phase, and as many
    // turns as its flow has taken it by then.
    static double noiseTurnAt(const std::array<Curve, objectPropertySpecs.size()>& curves, const NoiseFlow& flow, double time) {
        const auto turn = curves[noisePhaseIndex].evaluate(time) / 360 + flow.at(curves[noiseFlowIndex], time);
        return std::isfinite(turn) ? turn : 0.0;
    }
    // A Lines property, 0..1.
    static double linesAmount(const std::array<Curve, objectPropertySpecs.size()>& curves, std::size_t index, double time) {
        return fractionAt(curves[index], time, objectPropertySpecs[index].defaultValue / 100);
    }
    // How a clip or group's own Lines properties dim its edges, outline it
    // and lay patterns on it (its detail and noise's turn are found apart).
    static LineStyle linesAt(const std::array<Curve, objectPropertySpecs.size()>& curves, double time) {
        LineStyle style;
        style.edges = linesAmount(curves, edgesIndex, time);
        style.outline = linesAmount(curves, outlineIndex, time);
        style.simplify = linesAmount(curves, simplifyIndex, time);
        for (std::size_t pattern = 0; pattern < patternCount; ++pattern) { style.patterns[pattern] = linesAmount(curves, patternsIndex + pattern, time); }
        return style;
    }
    // How many lines across its patterns draw: a whole number in range.
    static double detailAt(const std::array<Curve, objectPropertySpecs.size()>& curves, double time) {
        const auto detail = curves[fillDetailIndex].evaluate(time);
        return std::isfinite(detail) ? objectPropertySpecs[fillDetailIndex].clamp(std::round(detail)) : objectPropertySpecs[fillDetailIndex].defaultValue;
    }
    static double beamAt(const std::array<Curve, objectPropertySpecs.size()>& curves, double time) {
        const auto value = curves[beamIndex].evaluate(time);
        return std::isfinite(value) ? std::clamp(value, 0.0, maximumBeam) : 0.0;
    }

    // The source's colour (white when it has none) times the colour gains.
    osci::Point colourOf(osci::Point point) const {
        const auto uncoloured = point.r < 0;
        point.r = std::clamp((uncoloured ? 1.0f : point.r) * colour[0], 0.0f, 1.0f);
        point.g = std::clamp((uncoloured ? 1.0f : point.g) * colour[1], 0.0f, 1.0f);
        point.b = std::clamp((uncoloured ? 1.0f : point.b) * colour[2], 0.0f, 1.0f);
        return point;
    }
    // Scale and rotation turn about the anchor, which lands on the translation.
    osci::Point apply(osci::Point point, bool applyColour) const {
        const auto at = moved({point.x, point.y, point.z});
        point.x = at.x;
        point.y = at.y;
        point.z = at.z;
        if (applyColour) { point = colourOf(point); }
        if (!point.isFinite()) {
            return { 0, 0, 0, 0, 0, 0 };
        }
        return point;
    }
    // Where it goes alone.
    PlainPoint place(PlainPoint point) const {
        const auto at = moved(point);
        return at.finite() ? at : PlainPoint {};
    }

private:
    PlainPoint moved(PlainPoint point) const {
        const auto x = (point.x - anchor[0]) * scale[0], y = (point.y - anchor[1]) * scale[1], z = (point.z - anchor[2]) * scale[2];
        return {rotation[0][0] * x + rotation[0][1] * y + rotation[0][2] * z + translation[0], rotation[1][0] * x + rotation[1][1] * y + rotation[1][2] * z + translation[1],
            rotation[2][0] * x + rotation[2][1] * y + rotation[2][2] * z + translation[2]};
    }
    // Rotation about X, then Y, then Z, as osci::Point::rotate.
    static Matrix euler(double x, double y, double z) {
        const auto cx = static_cast<float>(std::cos(x)), sx = static_cast<float>(std::sin(x));
        const auto cy = static_cast<float>(std::cos(y)), sy = static_cast<float>(std::sin(y));
        const auto cz = static_cast<float>(std::cos(z)), sz = static_cast<float>(std::sin(z));
        const Matrix aboutX {{{1, 0, 0}, {0, cx, -sx}, {0, sx, cx}}};
        const Matrix aboutY {{{cy, 0, sy}, {0, 1, 0}, {-sy, 0, cy}}};
        const Matrix aboutZ {{{cz, -sz, 0}, {sz, cz, 0}, {0, 0, 1}}};
        return multiply(aboutZ, multiply(aboutY, aboutX));
    }
    static Matrix multiply(const Matrix& a, const Matrix& b) {
        Matrix result {};
        for (std::size_t row = 0; row < 3; ++row) {
            for (std::size_t column = 0; column < 3; ++column) {
                result[row][column] = a[row][0] * b[0][column] + a[row][1] * b[1][column] + a[row][2] * b[2][column];
            }
        }
        return result;
    }
};

struct PreparedGroup {
    Id id;
    std::array<Curve, objectPropertySpecs.size()> curves;
    std::vector<PreparedEffect> effects;
    std::shared_ptr<const PreparedSpatial> spatial;
    NoiseFlow flow; // its noise's, over the times it plays

    explicit PreparedGroup(const Group& group) : id(group.id), effects(prepareEffects(group.effects)) {
        for (std::size_t index = 0; index < objectPropertySpecs.size(); ++index) {
            curves[index] = curveOrDefault(group.properties, objectPropertySpecs[index]);
        }
        spatial = prepareSpatial(group.spatialPath, group.quaternionRotation, curves);
    }
    const TransformPose& pose(double time) const {
        return poses.at(time, [&] { return TransformPose::at(curves, time, spatial.get()); });
    }
    osci::Point apply(osci::Point point, double time) const {
        return applyEffects(effects, pose(time).apply(point, true), time);
    }

private:
    TimeCache<TransformPose> poses;
};

// One authored clip's transform/effect scope. Runtime stages carry no document
// pointers; each clock maps main seconds directly to its authored coordinate.
struct PreparedClipStage {
    Id id = 0;
    double start = 0, end = 0;
    ClipTiming clock; // main seconds -> content, exact under a tempo map
    std::array<Curve, objectPropertySpecs.size()> curves;
    std::vector<PreparedEffect> effects, trackEffects, compositionEffects;
    std::vector<PreparedGroup> groups;
    std::shared_ptr<const PreparedSpatial> spatial;
    std::optional<ClipTiming> scopeClock;
    NoiseFlow flow; // its noise's, over the times it plays
    TimeCache<TransformPose> poses;

    double scopeTime(double time) const { return scopeClock.has_value() ? scopeClock->localTime(time) : time; }
    double localTime(double time) const { return clock.localTime(time); }
    // Visits its own curves at its content time, then each group's holding
    // it at the scope's time.
    template <typename Visit>
    void eachStageLayer(double time, Visit&& visit) const {
        visit(curves, localTime(time));
        for (const auto& group : groups) { visit(group.curves, scopeTime(time)); }
    }
    // Adds its own noise's turn, then each group's holding it, in the order
    // eachStageLayer visits them.
    void addNoiseTurns(double time, double& turn) const {
        turn += TransformPose::noiseTurnAt(curves, flow, localTime(time));
        for (const auto& group : groups) { turn += TransformPose::noiseTurnAt(group.curves, group.flow, scopeTime(time)); }
    }
    // At its content's time.
    const TransformPose& pose(double local) const {
        return poses.at(local, [&] { return TransformPose::at(curves, local, spatial.get()); });
    }
    osci::Point processStage(osci::Point point, double time) const {
        const auto local = localTime(time);
        const auto& placed = pose(local);
        point = placed.colourOf(point);
        point = applyEffects(effects, point, local);
        point = placed.apply(point, false);
        point = applyEffects(trackEffects, point, scopeTime(time));
        for (const auto& group : groups) { point = group.apply(point, scopeTime(time)); }
        return applyEffects(compositionEffects, point, scopeTime(time));
    }
};

struct PreparedClip : PreparedClipStage {
    std::shared_ptr<const LiveSourceIdentity> liveIdentity;
    std::shared_ptr<const PreparedSource> source;
    std::vector<PreparedClipStage> ancestors; // inner-to-outer
    Id rootTrack = 0; // the main timeline track this clip plays on
    // A light, pictured in the Scene: the beam never draws it.
    bool light = false;
    // One of the copies an effect makes, which draws while the count does.
    bool hasCopies = false;
    // A copy Delay makes, drawn as the clip was a moment before.
    bool delayed = false;

    // Where it fades into, or out of, a clip it blends with (or what holds it
    // does), in main time.
    std::vector<BlendEdge> fades;

    // Particles' frames, and how much of the beam each wants.
    std::shared_ptr<const particles::Drawn> particles;
    // Those a sound coming in sets off, drawn with them (see LiveParticles).
    std::shared_ptr<LiveParticles> liveParticles;
    // They are set off by the music, which hasn't been listened to yet.
    bool awaitsSound = false;
    // It starts as another turns into it, so it isn't drawn until a frame of
    // that is baked: whole, it would flash.
    bool blendsIn = false;
    // The part of its source it keeps to (see sourceTime).
    std::optional<juce::Range<double>> waits;

    // Which block or ridge of a shape made from the soundtrack it is.
    std::optional<music::Part> music;

    // Where each letter of the lyrics it draws is, in the source's own space.
    std::shared_ptr<const std::vector<juce::Rectangle<float>>> letters;

    // The composition's own effects, carried here (after its nested
    // placements') when one of them makes copies, so each copy is a clip.
    std::vector<PreparedEffect> rootEffects;

    Id editorId() const { return ancestors.empty() ? id : ancestors.back().id; }
    // Every effect that shapes it, wherever it was put: its own, its track's,
    // its groups', its nested placements', and the composition's carried here.
    template <typename Visit>
    void eachEffect(Visit&& visit) {
        const auto stage = [&](PreparedClipStage& layer) {
            for (auto& effect : layer.effects) { visit(effect); }
            for (auto& effect : layer.trackEffects) { visit(effect); }
            for (auto& group : layer.groups) {
                for (auto& effect : group.effects) { visit(effect); }
            }
            for (auto& effect : layer.compositionEffects) { visit(effect); }
        };
        stage(*this);
        for (auto& ancestor : ancestors) { stage(ancestor); }
        for (auto& effect : rootEffects) { visit(effect); }
    }
    template <typename Visit>
    void eachEffect(Visit&& visit) const { const_cast<PreparedClip*>(this)->eachEffect([&](const PreparedEffect& effect) { visit(effect); }); }
    // Every effect that shapes it, as eachEffect, with the time its own keys
    // are in at main time `time`.
    template <typename Visit>
    void eachEffectAt(double time, Visit&& visit) const {
        const auto stage = [&](const PreparedClipStage& layer) {
            for (const auto& effect : layer.effects) { visit(effect, layer.localTime(time)); }
            const auto scoped = layer.scopeTime(time);
            for (const auto& effect : layer.trackEffects) { visit(effect, scoped); }
            for (const auto& group : layer.groups) {
                for (const auto& effect : group.effects) { visit(effect, scoped); }
            }
            for (const auto& effect : layer.compositionEffects) { visit(effect, scoped); }
        };
        stage(*this);
        for (const auto& ancestor : ancestors) { stage(ancestor); }
        for (const auto& effect : rootEffects) { visit(effect, time); }
    }
    // The main time a copy Delay makes is drawn as at a time; any other
    // clip's, that time.
    double drawnAt(double time) const {
        if (!delayed) { return time; }
        double lag = 0;
        eachEffectAt(time, [&](const PreparedEffect& effect, double at) { lag += effect.lagAt(at); });
        return time - lag;
    }
    // How bright a clip is at a time beside its own opacity: less as it fades
    // into another, or for a copy Delay makes, the later it is.
    double brightness(double time) const {
        double brightness = 1;
        if (!fades.empty()) {
            const auto at = drawnAt(time);
            for (const auto& fade : fades) { brightness *= fade.share(at); }
        }
        if (!delayed) { return brightness; }
        eachEffectAt(time, [&](const PreparedEffect& effect, double at) { brightness *= effect.fadeAt(at); });
        return brightness;
    }
    // Its content's time at main time `time`, as it is drawn then.
    double localTime(double time) const { return PreparedClipStage::localTime(drawnAt(time)); }
    // Where in its source that is. Blending, a clip shows for longer than it did
    // by itself: a video then waits on its first frame, or its last, where it
    // would have come round to the other.
    double sourceTime(double time) const {
        const auto local = localTime(time);
        return waits.has_value() ? std::clamp(local, waits->getStart(), waits->getEnd()) : local;
    }
    // When its particles are drawn as they are: none have come before it began,
    // which it may be before as it blends in.
    double particlesAt(double time) const { return std::max(0.0, sourceTime(time)); }
    // Whether this copy draws at a time (every effect's copy within the count
    // it makes then).
    bool copyShows(double time) const {
        bool shows = true;
        eachEffectAt(time, [&](const PreparedEffect& effect, double at) { shows = shows && effect.shows(at); });
        return shows;
    }
    bool active(double time) const {
        const auto at = drawnAt(time);
        return at >= start && at < end;
    }
    // Visits every layer of curves that shapes it, each at its own time: its
    // own first, then its groups', then its nested placements' and theirs.
    // Allocation-free, for the audio thread.
    template <typename Visit>
    void eachLayer(double time, Visit&& visit) const {
        eachStageLayer(time, visit);
        for (const auto& ancestor : ancestors) { ancestor.eachStageLayer(time, visit); }
    }
    // Its drawing now, where its source has only one near it (see
    // particles::Drawn); null for any other. Not for the audio thread.
    // `share`: what it wants of the beam, when that isn't what `particles` says.
    std::shared_ptr<const PreparedDrawing> exactDrawing(double time, std::optional<double>* share = nullptr) const {
        if (particles == nullptr || particles->swarm == nullptr) { return nullptr; }
        if (liveParticles == nullptr || liveMoment().count == 0) { return particles->drawingAt(particlesAt(time)); }
        auto strokes = particles::strokesAt(*particles->swarm, (static_cast<double>(particles->frameAt(particlesAt(time))) + .5) / particles->rate);
        auto coming = liveParticles->strokes();
        strokes.insert(strokes.end(), std::make_move_iterator(coming.begin()), std::make_move_iterator(coming.end()));
        double beam = 0;
        for (const auto& stroke : strokes) { beam += stroke.beam; }
        if (share != nullptr) { *share = particles::Drawn::shareFor(beam); }
        return particles::drawingOf(strokes, particles->dot);
    }
    // Whether the beam draws it at all: opacity dims a clip through its
    // colour, and only a fully transparent one gives up its beam time.
    bool visible(double time) const {
        bool shown = (!hasCopies || copyShows(time)) && brightness(time) > 0 && (!music.has_value() || music->at(drawnAt(time)).shown);
        eachLayer(drawnAt(time), [&](const auto& layer, double at) { shown = shown && TransformPose::opacityAt(layer, at) > 0 && TransformPose::beamAt(layer, at) > 0; });
        return shown;
    }
    // The scale on its share of the beam's time: its own Beam times its
    // groups' and its nested placements'.
    // `ofParticles`: what its particles want, when it isn't what was worked out
    // for them ahead.
    double beam(double time, const std::optional<double>& ofParticles = std::nullopt) const {
        double value = 1;
        eachLayer(drawnAt(time), [&](const auto& layer, double at) { value *= TransformPose::beamAt(layer, at); });
        if (particles != nullptr) { value *= ofParticles.value_or(particles->shareAt(particlesAt(time))); }
        return std::isfinite(value) ? value : 0.0;
    }
    // How opaque it is: its own Opacity times its groups' and its nested
    // placements'. It dims its colour; on a display with no brightness
    // input (XY only), its share of the beam's time instead.
    double opacity(double time) const {
        double value = brightness(time);
        eachLayer(drawnAt(time), [&](const auto& layer, double at) { value *= TransformPose::opacityAt(layer, at); });
        return std::isfinite(value) ? std::clamp(value, 0.0, 1.0) : 1.0;
    }
    // How far lights light it: its own Lit by lights times its groups' and
    // its nested placements'.
    double lit(double time) const {
        double value = 1;
        eachLayer(drawnAt(time), [&](const auto& layer, double at) { value *= TransformPose::litAt(layer, at); });
        return std::isfinite(value) ? value : 1.0;
    }
    // How its surfaces draw themselves, with its groups' and nested
    // placements' (see LineStyle). The detail is always its own; the noise's
    // turn is found only while it draws noise.
    LineStyle lines(double time) const {
        time = drawnAt(time);
        LineStyle style;
        style.detail = TransformPose::detailAt(curves, PreparedClipStage::localTime(time));
        // Lines as far apart up every block, so a taller one has more floors.
        if (music.has_value()) { style.detail = std::round(style.detail * music->at(time).tall); }
        eachLayer(time, [&](const auto& layer, double at) { style.include(TransformPose::linesAt(layer, at)); });
        if (style.patterns[LineStyle::noisePattern] > 0) {
            addNoiseTurns(time, style.noiseTurn);
            for (const auto& ancestor : ancestors) { ancestor.addNoiseTurns(time, style.noiseTurn); }
        }
        return style;
    }
    bool mayRestyle() const {
        bool may = false;
        eachLayer(0, [&](const auto& layer, double) { may = may || TransformPose::mayRestyle(layer); });
        return may;
    }
    bool maySimplify() const {
        bool may = false;
        eachLayer(0, [&](const auto& layer, double) { may = may || TransformPose::maySimplify(layer); });
        return may;
    }
    // How brightly its surfaces reflect: its own Mirror, or its groups' or
    // nested placements', whichever is most.
    double reflects(double time) const {
        double value = 0;
        eachLayer(drawnAt(time), [&](const auto& layer, double at) { value = std::max(value, TransformPose::reflectsAt(layer, at)); });
        return value;
    }
    bool mayReflect() const {
        bool may = false;
        eachLayer(0, [&](const auto& layer, double) { may = may || TransformPose::mayReflect(layer); });
        return may;
    }
    // How far its faces hide what is behind them: its own Solid times its
    // groups' and its nested placements', so any of them made a wireframe
    // makes it one.
    double solid(double time) const {
        double value = 1;
        eachLayer(drawnAt(time), [&](const auto& layer, double at) { value *= TransformPose::solidAt(layer, at); });
        return value;
    }
    bool mayBeSolid() const {
        bool may = true;
        eachLayer(0, [&](const auto& layer, double) { may = may && TransformPose::mayBeSolid(layer); });
        return may;
    }
    const PreparedSource* resolveSource(const LiveSourceFrames* liveFrames = nullptr) const noexcept {
        if (liveIdentity != nullptr) { return liveFrames != nullptr ? liveFrames->resolve(liveIdentity.get()) : nullptr; }
        return source.get();
    }
    osci::Point sample(double time, double phase, double phaseSpan = 0, double timeSpan = 0, const LiveSourceFrames* liveFrames = nullptr) const {
        const auto* resolved = resolveSource(liveFrames);
        if (resolved == nullptr) { return {0, 0, 0, 0, 0, 0}; }
        return processPoint(resolved->sample(sourceTime(time), phase, phaseSpan, std::abs(clock.rate) * timeSpan), time);
    }
    // A point of its content as it is drawn at main time `time`.
    osci::Point processPoint(osci::Point point, double time) const {
        const auto at = drawnAt(time);
        if (music.has_value()) { point = music->put(point, at); }
        point = processStage(point, at);
        for (const auto& ancestor : ancestors) { point = ancestor.processStage(point, at); }
        point = applyEffects(rootEffects, point, at);
        if (!delayed && fades.empty()) { return point; }
        const auto gain = static_cast<float>(brightness(time));
        return point.withColour(point.r * gain, point.g * gain, point.b * gain);
    }
};
}
