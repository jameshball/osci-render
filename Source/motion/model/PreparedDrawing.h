#pragma once

#include <osci_render_core/osci_render_core.h>
#include "FrameTiming.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <limits>

namespace motion {

// Prepared off the render thread. Lengths and search boundaries never change
// during playback; product timelines may share the geometry.
class PreparedDrawing {
public:
    // A mesh's faces in the drawing's own space, as triangles of shared
    // vertices; lines behind faces can be hidden.
    struct Mesh {
        std::vector<osci::Point> vertices;
        std::vector<std::array<std::uint32_t, 3>> triangles;
        // A flat drawing's fill: it hides what is behind it, never its own lines.
        bool planar = false;
        bool empty() const { return triangles.empty(); }
    };

    // `fadeOpenEnds`: open strokes fade in and out rather than dwell lit at
    // their ends, for drawings whose strokes end where something hides them.
    // `weights`, one per shape when given: how much of the beam's time each
    // takes for its length, so a dimly lit part is drawn quickly and a bright
    // one slowly (1 is as any line). `joinsTurn`: every shape meets the next
    // at a corner, so the beam is at each join at a sample of its own, for a
    // curve cut into pieces where it bends.
    explicit PreparedDrawing(std::vector<std::unique_ptr<osci::Shape>> source, bool fadeOpenEnds = false, const std::vector<double>& weights = {}, bool joinsTurn = false)
        : fading(fadeOpenEnds), turning(joinsTurn), given(weights), shapes(std::move(source)) {
        ends.reserve(shapes.size());
        osci::Point firstStart, previousEnd;
        bool havePositive = false;
        for (std::size_t index = 0; index < shapes.size(); ++index) {
            auto& shape = shapes[index];
            const auto weight = weightOf(index);
            const auto geometric = shape != nullptr ? static_cast<double>(shape->length()) : 0.0;
            if (std::isfinite(geometric)) { drawn += std::max(0.0, geometric); }
            const auto length = geometric * weight;
            const auto start = total;
            total += std::isfinite(length) ? std::max(0.0, length) : 0.0;
            ends.push_back(total);
            if (total > start) {
                const auto beginning = shape->nextVector(0);
                if (havePositive) {
                    if (!connected(previousEnd, beginning)) { discontinuities.push_back(start); }
                } else {
                    firstStart = beginning;
                    havePositive = true;
                }
                previousEnd = shape->nextVector(1);
                lastPositive = index;
            }
        }
        if (havePositive) {
            for (auto& boundary : discontinuities) { boundary /= total; }
            if (!connected(previousEnd, firstStart)) { discontinuities.insert(discontinuities.begin(), 0.0); }
        }
        prepareTraversal();
    }

    // phaseSpan is the phase distance travelled per output sample. Symmetric
    // blanking prevents sampling either side of a skipped spatial jump while
    // preserving the sampled XYZ. Zero keeps the original colour semantics.
    osci::Point sample(double phase, double phaseSpan = 0) const {
        if (shapes.empty() || total <= 0.0 || !std::isfinite(phase)) {
            return osci::Point(0, 0, 0, 0, 0, 0);
        }
        const auto clampedPhase = std::clamp(phase, 0.0, std::nextafter(1.0, 0.0));
        const auto distance = clampedPhase * total;
        const auto boundary = std::upper_bound(ends.begin(), ends.end(), distance);
        const auto index = boundary == ends.end() ? lastPositive : static_cast<std::size_t>(boundary - ends.begin());
        const auto start = index == 0 ? 0.0 : ends[index - 1];
        const auto length = ends[index] - start;
        auto point = shapes[index]->nextVector(static_cast<float>(length > 0 ? (distance - start) / length : 0.0));
        if (!std::isfinite(phaseSpan) || phaseSpan < 0 || (phaseSpan > 0 && crossesDiscontinuity(clampedPhase, phaseSpan))) {
            point.r = point.g = point.b = 0;
        }
        return point;
    }

    // The fewest samples that draw every stroke completely: each stroke a dark
    // start, a lit start and a dark end, and a sample at each of its corners
    // (where it turns sharply), smooth runs between them walked by length.
    // Without `blanking` (see sampleTraversal) no dark ones. Zero means there
    // is no usable traversal.
    std::int64_t minimumTraversalSamples(bool blanking = true) const { return least(detailed, blanking); }
    // Fewer still, when even those do not fit: each stroke's ends alone, its
    // corners cut by however few samples it gets.
    std::int64_t coarseTraversalSamples(bool blanking = true) const { return least(coarse, blanking); }

    // Where a traversal's last sample landed: its stroke, run of shapes and
    // shape, and where their samples start and end. Kept by whoever samples
    // the drawing (it is shared between threads), so the next sample, as a
    // rule in the same run, is found without searching.
    struct TraversalCursor {
        const void* traversal = nullptr;
        std::int64_t count = -1;
        bool blanking = true;
        std::size_t stroke = 0, segment = 0, shape = 0;
        std::int64_t strokeStart = 0, strokeEnd = -1, segmentFrom = 0, segmentEnd = -1, segmentBefore = 0;
    };

    // Independent from sample(): an integer budget covers complete strokes,
    // including corners and closed-path seams (with too few for corners, their
    // ends alone). Extra samples are apportioned by cumulative length, then
    // use each shape's native parameterization. This is not arc-length
    // reparameterization within a curved shape. `even`: its strokes' ends
    // alone however many samples it gets, the rest by length, so it is as
    // bright all along (for an approximation, a mirror's view, whose corners
    // need not be exact). Without `blanking`, for a display with no brightness
    // input where a dark sample would still be drawn, a stroke has no dark
    // samples at its ends: the beam goes from one stroke's last lit sample to
    // the next's first in a single step, as faint as a crossing can be.
    osci::Point sampleTraversal(std::int64_t index, std::int64_t count, bool even = false, TraversalCursor* cursor = nullptr, bool blanking = true) const {
        if (coarse.minimum > 0 && count < least(coarse, blanking)) { return sampleLongest(index, count); }
        const auto& traversal = count >= least(detailed, blanking) && !even ? detailed : coarse;
        if (traversal.minimum == 0 || count < least(traversal, blanking) || index < 0 || index >= count) {
            return osci::Point(0, 0, 0, 0, 0, 0);
        }
        const auto& segments = traversal.segments;
        const auto& strokes = traversal.strokes;
        const auto extra = count - least(traversal, blanking);
        // How much earlier a stroke's samples are without blanking: every
        // stroke before it has no dark start or end, nor has it a dark start.
        const auto shift = [blanking](std::size_t stroke) { return blanking ? std::int64_t {0} : 2 * static_cast<std::int64_t>(stroke) + 1; };
        const std::int64_t darkEnd = blanking ? 1 : 0;
        TraversalCursor unkept;
        auto& at = cursor != nullptr ? *cursor : unkept;
        if (at.traversal != &traversal || at.count != count || at.blanking != blanking) { at = {&traversal, count, blanking}; }
        // The stroke the sample is in, and where its samples start and end.
        if (index < at.strokeStart || index > at.strokeEnd) {
            const auto found = std::lower_bound(strokes.begin(), strokes.end(), index, [&](const TraversalStroke& item, std::int64_t value) {
                const auto& last = segments[item.last];
                return last.baseEnd + darkEnd - shift(static_cast<std::size_t>(&item - strokes.data())) + extraThrough(last, extra) < value;
            });
            if (found == strokes.end()) { return osci::Point(0, 0, 0, 0, 0, 0); }
            const auto beforeExtra = found->first == 0 ? 0 : extraThrough(segments[found->first - 1], extra);
            at.stroke = static_cast<std::size_t>(found - strokes.begin());
            // Its dark start, or without blanking its first lit sample.
            at.strokeStart = segments[found->first].baseEnd - shift(at.stroke) - (blanking ? 2 : 1) + beforeExtra;
            at.strokeEnd = segments[found->last].baseEnd + darkEnd - shift(at.stroke) + extraThrough(segments[found->last], extra);
            at.segmentEnd = -1;
        }
        const auto& stroke = strokes[at.stroke];
        const auto dark = [](osci::Point point) {
            point.r = point.g = point.b = 0;
            return point;
        };
        // A fading stroke is dark where it starts and ends, and its first and
        // last lit samples sit half a step in from its ends, so the beam comes
        // up to its light along the stroke rather than standing at its end:
        // no sample is lit where the one before or after it is, which would
        // draw a bead, and however few samples it gets it is never lost.
        // Other strokes dwell lit at their ends, so a closed one's seam (a
        // corner) shows like any corner.
        if (blanking && index == at.strokeStart) { return dark(shapes[segments[stroke.first].firstShape]->nextVector(0)); }
        if (blanking && index == at.strokeEnd) { return dark(shapes[segments[stroke.last].lastShape]->nextVector(1)); }
        // The run of shapes it is in: its samples run on from the one before's
        // last (the first run's from the stroke's first lit sample).
        if (index < at.segmentFrom || index > at.segmentEnd) {
            const auto before = shift(at.stroke);
            const auto found = std::lower_bound(segments.begin() + stroke.first, segments.begin() + stroke.last + 1, index,
                [&](const TraversalSegment& item, std::int64_t value) { return item.baseEnd - before + extraThrough(item, extra) < value; });
            at.segment = static_cast<std::size_t>(found - segments.begin());
            const auto opens = at.segment == stroke.first;
            at.segmentBefore = opens ? at.strokeStart + darkEnd : segments[at.segment - 1].baseEnd - before + extraThrough(segments[at.segment - 1], extra);
            at.segmentFrom = opens ? at.segmentBefore : at.segmentBefore + 1;
            at.segmentEnd = found->baseEnd - before + extraThrough(*found, extra);
            at.shape = found->firstShape;
        }
        const auto& segment = segments[at.segment];
        const auto steps = static_cast<double>(at.segmentEnd - at.segmentBefore);
        const auto step = static_cast<double>(index - at.segmentBefore);
        auto progress = step / steps;
        if (stroke.fades) {
            const auto opens = at.segment == stroke.first, closes = at.segment == stroke.last;
            progress = opens && closes ? (step + .5) / (steps + 1) : opens ? (step + .5) / (steps + .5) : closes ? step / (steps + .5) : progress;
        }
        return pointAlong(segment, segment.lengthStart + (segment.lengthEnd - segment.lengthStart) * progress, at.shape);
    }

    bool empty() const { return shapes.empty() || total <= 0.0; }
    // How long its lines are; and how much of the beam's time they take,
    // in the same units, once each is weighted (see the constructor).
    double length() const { return drawn; }
    double beamLength() const { return total; }
    // The exact geometry, for drawing and picking. Evaluating a shape leaves
    // it unchanged (lengths are cached at construction), as sample() relies on.
    std::size_t shapeCount() const { return shapes.size(); }
    // What its shapes hold beside themselves (the points of a spark's tail).
    void holds(std::size_t bytes) { held = bytes; }
    // How much of the beam's time a shape takes, in the units of its length.
    double beamOf(std::size_t index) const { return index < ends.size() ? ends[index] - (index == 0 ? 0.0 : ends[index - 1]) : 0.0; }
    // How much of it that is for its length (see the constructor).
    double weightOf(std::size_t index) const { return index < given.size() && std::isfinite(given[index]) ? std::max(0.0, given[index]) : 1.0; }
    // Roughly how much memory it holds, for a cache to budget by.
    std::size_t bytes() const {
        // A shape (a line or a curve), its pointer, its end and its rank.
        constexpr std::size_t perShape = 96;
        const auto traversal = [](const Traversal& item) { return item.segments.size() * sizeof(TraversalSegment) + item.strokes.size() * sizeof(TraversalStroke); };
        return sizeof(*this) + held + shapes.size() * perShape + given.size() * sizeof(double) + discontinuities.size() * sizeof(double) + traversal(detailed) + traversal(coarse)
            + meshFaces.vertices.size() * sizeof(osci::Point) + meshFaces.triangles.size() * sizeof(meshFaces.triangles[0]) + facesOfShapes.size() * sizeof(facesOfShapes[0]);
    }
    osci::Shape* shape(std::size_t index) const { return index < shapes.size() ? shapes[index].get() : nullptr; }
    // A mesh's faces, set while it is prepared; empty for line drawings.
    const Mesh& faces() const { return meshFaces; }
    void setFaces(Mesh value) { meshFaces = std::move(value); }
    // The faces each shape lies along (up to two, -1 for none), when the
    // drawing says so itself: lines drawn on a surface, not found from its
    // faces' edges. Empty otherwise.
    const std::vector<std::array<std::int32_t, 2>>& shapeFaces() const { return facesOfShapes; }
    void setShapeFaces(std::vector<std::array<std::int32_t, 2>> value) { facesOfShapes = std::move(value); }

    // This drawing and no other, for as long as the program runs: what a
    // bake's fingerprints know it by (an address can be reused).
    std::uint64_t serial() const { return identity; }

private:
    const std::uint64_t identity = nextSerial();
    Mesh meshFaces;
    std::vector<std::array<std::int32_t, 2>> facesOfShapes;
    bool fading = false, turning = false;
    const std::vector<double> given;
    std::size_t held = 0;
    // A run of a stroke walked as one: shapes joined smoothly, from where the
    // stroke starts or turns a corner to the next.
    struct TraversalSegment {
        std::size_t firstShape, lastShape;
        std::int64_t baseEnd;
        double lengthStart, lengthEnd;
    };
    // A stroke dwells lit where it starts and ends, so a closed one's seam
    // shows like any corner. In a fading drawing an open one, or a closed one
    // whose seam is smooth, fades in and out over a short way at its ends
    // instead, so they draw no dot.
    struct TraversalStroke { std::size_t first, last; bool fades; };
    struct Traversal {
        std::vector<TraversalSegment> segments;
        std::vector<TraversalStroke> strokes;
        std::int64_t minimum = 0;
    };

    // A traversal's fewest samples, with or without each stroke's dark ends.
    static std::int64_t least(const Traversal& traversal, bool blanking) {
        return traversal.minimum == 0 || blanking ? traversal.minimum : traversal.minimum - 2 * static_cast<std::int64_t>(traversal.strokes.size());
    }
    std::int64_t extraThrough(const TraversalSegment& segment, std::int64_t extra) const {
        if (segment.lengthEnd == total) { return extra; }
        const auto apportioned = (static_cast<long double>(segment.lengthEnd) * static_cast<long double>(extra)) / static_cast<long double>(total);
        // Compare before conversion, including on platforms where long double
        // has only double precision and INT64_MAX rounds up to 2^63.
        if (apportioned >= static_cast<long double>(extra)) { return extra; }
        if (apportioned <= 0) { return 0; }
        return static_cast<std::int64_t>(apportioned);
    }
    // The point `distance` along the drawing, within a run's shapes: in the
    // shape `hint`, as a rule (the one the last point was in), which it is
    // then left at.
    osci::Point pointAlong(const TraversalSegment& segment, double distance) const {
        auto hint = segment.firstShape;
        return pointAlong(segment, distance, hint);
    }
    osci::Point pointAlong(const TraversalSegment& segment, double distance, std::size_t& hint) const {
        const auto startOf = [&](std::size_t shape) { return shape == 0 ? 0.0 : ends[shape - 1]; };
        auto index = hint;
        if (index < segment.firstShape || index > segment.lastShape || !(distance > startOf(index) && distance <= ends[index])) {
            const auto found = std::lower_bound(ends.begin() + static_cast<std::ptrdiff_t>(segment.firstShape), ends.begin() + static_cast<std::ptrdiff_t>(segment.lastShape) + 1, distance);
            index = found == ends.begin() + static_cast<std::ptrdiff_t>(segment.lastShape) + 1 ? segment.lastShape : static_cast<std::size_t>(found - ends.begin());
            while (index < segment.lastShape && !(ends[index] > startOf(index))) { ++index; }
        }
        hint = index;
        const auto from = startOf(index), length = ends[index] - from;
        const auto progress = length > 0 ? std::clamp((distance - from) / length, 0.0, 1.0) : 0.0;
        return shapes[index]->nextVector(static_cast<float>(progress));
    }
    // Whether a stroke turns sharply from one shape to the next, so the beam
    // must be there at a sample of its own to draw the corner.
    bool corner(std::size_t from, std::size_t to) const {
        constexpr float step = 1.0e-3f;
        const auto direction = [](osci::Point a, osci::Point b) {
            const auto x = static_cast<double>(b.x) - a.x, y = static_cast<double>(b.y) - a.y, z = static_cast<double>(b.z) - a.z;
            const auto length = std::sqrt(x * x + y * y + z * z);
            return length > 1.0e-12 ? std::array<double, 3> {x / length, y / length, z / length} : std::array<double, 3> {};
        };
        const auto leaving = direction(shapes[from]->nextVector(1 - step), shapes[from]->nextVector(1));
        const auto arriving = direction(shapes[to]->nextVector(0), shapes[to]->nextVector(step));
        // Turning by more than about 25 degrees.
        return leaving[0] * arriving[0] + leaving[1] * arriving[1] + leaving[2] * arriving[2] < .9;
    }
    // Whether a stroke from `firstShape` (starting at `start`) to `lastShape`
    // (ending at `end`) fades in and out at its ends: in a fading drawing an
    // open one does, and a closed one whose seam is smooth (a circle's, not a
    // square's corner), where dwelling lit would draw a dot.
    bool fades(osci::Point end, std::size_t lastShape, osci::Point start, std::size_t firstShape) const {
        if (!fading) { return false; }
        return !connected(end, start) || !corner(lastShape, firstShape);
    }
    // The fewest lit samples that look like a stroke: its ends if it's
    // straight, one between if it bends, and a square of them if it closes,
    // as its ends are then one place and would draw a dot.
    std::int64_t litNeeded(const TraversalStroke& stroke) const {
        const auto first = detailed.segments[stroke.first].firstShape, last = detailed.segments[stroke.last].lastShape;
        if (connected(shapes[first]->nextVector(0), shapes[last]->nextVector(1))) { return 5; }
        return first == last ? 2 : 3;
    }
    void prepareTraversal() {
        if (!(total > 0) || !std::isfinite(total)
            || shapes.size() > static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max() / 4)) { return; }
        osci::Point previous, strokeStart;
        bool havePrevious = false;
        std::size_t previousShape = 0, strokeFirstShape = 0;
        for (std::size_t index = 0; index < shapes.size(); ++index) {
            const auto before = index == 0 ? 0.0 : ends[index - 1];
            if (!(ends[index] > before)) { continue; }
            const auto start = shapes[index]->nextVector(0);
            const auto end = shapes[index]->nextVector(1);
            if (!connected(start, start) || !connected(end, end)) {
                detailed = {};
                coarse = {};
                return;
            }
            if (!havePrevious || !connected(previous, start)) {
                if (havePrevious) { detailed.strokes.back().fades = fades(previous, previousShape, strokeStart, strokeFirstShape); }
                detailed.strokes.push_back({detailed.segments.size(), detailed.segments.size(), false});
                detailed.segments.push_back({index, index, 0, before, ends[index]});
                strokeStart = start;
                strokeFirstShape = index;
            } else if (turning || corner(previousShape, index)) {
                detailed.segments.push_back({index, index, 0, before, ends[index]});
            } else {
                // Joined smoothly: the run goes on through it.
                detailed.segments.back().lastShape = index;
                detailed.segments.back().lengthEnd = ends[index];
            }
            detailed.strokes.back().last = detailed.segments.size() - 1;
            previous = end;
            previousShape = index;
            havePrevious = true;
        }
        if (!havePrevious) { return; }
        detailed.strokes.back().fades = fades(previous, previousShape, strokeStart, strokeFirstShape);
        // Coarse: each stroke one run, end to end.
        for (const auto& stroke : detailed.strokes) {
            const auto& first = detailed.segments[stroke.first];
            const auto& last = detailed.segments[stroke.last];
            coarse.strokes.push_back({coarse.segments.size(), coarse.segments.size(), stroke.fades});
            coarse.segments.push_back({first.firstShape, last.lastShape, 0, first.lengthStart, last.lengthEnd});
        }
        // A dark start, a lit start, each run's end and a dark end.
        for (auto* traversal : {&detailed, &coarse}) {
            std::int64_t reserved = 0;
            for (const auto& stroke : traversal->strokes) {
                reserved += 2;
                for (auto segment = stroke.first; segment <= stroke.last; ++segment) { traversal->segments[segment].baseEnd = reserved++; }
                ++reserved;
            }
            traversal->minimum = reserved;
        }
        // Its strokes longest first, for when even their ends do not fit.
        ranked.resize(coarse.segments.size());
        for (std::size_t index = 0; index < ranked.size(); ++index) { ranked[index] = index; }
        std::stable_sort(ranked.begin(), ranked.end(), [&](std::size_t a, std::size_t b) {
            return coarse.segments[a].lengthEnd - coarse.segments[a].lengthStart > coarse.segments[b].lengthEnd - coarse.segments[b].lengthStart;
        });
        rankedLengths.assign(ranked.size() + 1, 0.0);
        rankedSamples.assign(ranked.size() + 1, 0);
        for (std::size_t index = 0; index < ranked.size(); ++index) {
            const auto& segment = coarse.segments[ranked[index]];
            rankedLengths[index + 1] = rankedLengths[index] + (segment.lengthEnd - segment.lengthStart);
            rankedSamples[index + 1] = rankedSamples[index] + 2 + litNeeded(detailed.strokes[ranked[index]]);
        }
    }

    // Fewer samples than its strokes' ends need: as many whole strokes as
    // fit, longest first, each dark where it starts and ends and lit between
    // as often as its shape needs (see litNeeded), and samples to spare
    // shared by length among them. Which strokes are drawn depends only on
    // their lengths, so it holds still from cycle to cycle rather than
    // tracing every stroke too thinly to show and letting short ones blink.
    osci::Point sampleLongest(std::int64_t index, std::int64_t count) const {
        if (ranked.empty() || count < 3 || index < 0 || index >= count) { return osci::Point(0, 0, 0, 0, 0, 0); }
        const auto fitting = std::upper_bound(rankedSamples.begin(), rankedSamples.end(), count) - rankedSamples.begin() - 1;
        const auto kept = std::max<std::int64_t>(1, fitting);
        const auto extra = std::max<std::int64_t>(0, count - rankedSamples[static_cast<std::size_t>(kept)]);
        const auto keptLength = rankedLengths[static_cast<std::size_t>(kept)];
        const auto startOf = [&](std::int64_t rank) {
            const auto share = keptLength > 0 ? static_cast<std::int64_t>(rankedLengths[static_cast<std::size_t>(rank)] / keptLength * static_cast<double>(extra)) : 0;
            return rankedSamples[static_cast<std::size_t>(rank)] + std::min(extra, share);
        };
        // The kept stroke the sample falls in.
        std::int64_t low = 0, high = kept - 1;
        while (low < high) {
            const auto middle = (low + high + 1) / 2;
            if (startOf(middle) <= index) { low = middle; } else { high = middle - 1; }
        }
        const auto first = startOf(low), samples = (low + 1 == kept ? count : startOf(low + 1)) - first;
        const auto stroke = ranked[static_cast<std::size_t>(low)];
        const auto& segment = coarse.segments[stroke];
        const auto step = index - first;
        if (step == 0 || step == samples - 1) {
            auto point = step == 0 ? shapes[segment.firstShape]->nextVector(0) : shapes[segment.lastShape]->nextVector(1);
            point.r = point.g = point.b = 0;
            return point;
        }
        // A fading one's lit samples sit half a step in from its ends, as ever.
        const auto inside = coarse.strokes[stroke].fades || samples < 4;
        const auto progress = inside ? (static_cast<double>(step) - .5) / static_cast<double>(samples - 2) : static_cast<double>(step - 1) / static_cast<double>(samples - 3);
        return pointAlong(segment, segment.lengthStart + (segment.lengthEnd - segment.lengthStart) * progress);
    }

    static bool connected(const osci::Point& a, const osci::Point& b) {
        // Absolute tolerance accommodates float evaluation at a shared curve
        // endpoint. A relative tolerance would hide large jumps for far-away
        // geometry, so it deliberately does not scale with world coordinates.
        constexpr double tolerance = 1.0e-6;
        const auto same = [](float a, float b) {
            return std::isfinite(a) && std::isfinite(b) && std::abs(static_cast<double>(a) - b) <= tolerance;
        };
        return same(a.x, b.x) && same(a.y, b.y) && same(a.z, b.z);
    }
    bool crossesDiscontinuity(double phase, double span) const {
        if (discontinuities.empty()) { return false; }
        if (span >= 0.5) { return true; }
        const auto intersects = [&](double low, double high) {
            const auto found = std::lower_bound(discontinuities.begin(), discontinuities.end(), low);
            return found != discontinuities.end() && *found <= high;
        };
        const auto low = phase - span, high = phase + span;
        if (intersects(std::max(0.0, low), std::min(1.0, high))) { return true; }
        if (low < 0 && intersects(1.0 + low, 1.0)) { return true; }
        return high >= 1.0 && intersects(0.0, high - 1.0);
    }
    Traversal detailed, coarse;
    std::vector<std::unique_ptr<osci::Shape>> shapes;
    std::vector<double> ends;
    std::vector<double> discontinuities;
    std::size_t lastPositive = 0;
    double total = 0.0, drawn = 0.0;
    std::vector<std::size_t> ranked;
    std::vector<double> rankedLengths;
    // How many samples the longest strokes need between them, up to each.
    std::vector<std::int64_t> rankedSamples;
};

}
