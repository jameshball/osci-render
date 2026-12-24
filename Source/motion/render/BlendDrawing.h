#pragma once

#include "CompositionRenderer.h"
#include "HiddenLineShapes.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <numeric>
#include <optional>
#include <vector>

namespace motion::hidden {
// Draws clips part way through turning into others (see PreparedBlend), in
// the scene.
//
// To morph, both pictures' lines are cut into as many pieces as each other,
// each piece of the first is paired with one of the second near it and lying
// the same way, and each goes straight there. Short pieces that each take the
// short way read as both pictures at once, where one long line bent into
// another is a tangle half way. Every corner either piece has is kept, so it
// starts as exactly the first picture and ends as exactly the second.
//
// To draw, the first is rubbed out from its start as the second is drawn.
class BlendDrawer {
public:
    explicit BlendDrawer(const PreparedComposition& composition) : composition(composition) {}

    // The blend at `time`, from each clip's drawing in `frame` (with hidden
    // lines removed, and lit), or as its source has it.
    std::shared_ptr<const PreparedDrawing> draw(const PreparedBlend& blend, const Frame& frame, double time) const {
        const auto share = blend.share(time);
        const auto from = strokesOf(blend.from, &frame, time), to = strokesOf(blend.to, &frame, time);
        std::vector<std::unique_ptr<osci::Shape>> shapes;
        if (blend.kind == BlendKind::draw) {
            addPart(shapes, from, share, 1);
            addPart(shapes, to, 0, share);
        } else {
            morph(shapes, blend, from, to, share);
        }
        return std::make_shared<const PreparedDrawing>(std::move(shapes), true);
    }

private:
    // The most pieces either picture is cut into. One with more lines than
    // this keeps its longest for the morph; the rest fade where they are.
    static constexpr std::size_t mostPieces = 400;
    // With up to this many pieces, where closed lines are cut is chosen too.
    static constexpr std::size_t fewPieces = 60;
    static constexpr double touching = 1.0e-5;

    struct Point {
        Vec3 at;
        std::array<float, 3> colour;
        osci::Point drawn(float gain = 1) const {
            return osci::Point(static_cast<float>(at.x), static_cast<float>(at.y), static_cast<float>(at.z), colour[0] * gain, colour[1] * gain, colour[2] * gain);
        }
    };
    static Point between(const Point& a, const Point& b, double share) { return {a.at + (b.at - a.at) * share, mixed(a.colour, b.colour, static_cast<float>(share))}; }

    // A line drawn without lifting the beam, and how far along it each point is.
    struct Stroke {
        std::vector<Point> points;
        std::vector<double> along;
        bool closed = false;
        double length() const { return along.empty() ? 0.0 : along.back(); }
        void add(const Point& point) {
            const auto step = points.empty() ? 0.0 : (point.at - points.back().at).length();
            if (!points.empty() && !(step > touching * .1)) { return; }
            along.push_back(length() + step);
            points.push_back(point);
        }
        Point at(double distance) const {
            const auto next = std::upper_bound(along.begin(), along.end(), distance);
            if (next == along.begin()) { return points.front(); }
            if (next == along.end()) { return points.back(); }
            const auto index = static_cast<std::size_t>(next - along.begin());
            const auto step = along[index] - along[index - 1];
            return between(points[index - 1], points[index], step > 0 ? (distance - along[index - 1]) / step : 0.0);
        }
    };

    std::optional<Point> place(const PreparedClip& clip, const osci::Point& raw, double time) const {
        const auto point = composition.applyCompositionEffects(clip.processPoint(raw, time), time);
        if (!point.isFinite()) { return std::nullopt; }
        return Point {{point.x, point.y, point.z}, {std::max(0.0f, point.r), std::max(0.0f, point.g), std::max(0.0f, point.b)}};
    }

    // A drawing's shapes as strokes, straight ones by their ends.
    template <typename Place>
    static void addDrawing(std::vector<Stroke>& strokes, const PreparedDrawing& drawing, Place&& place) {
        Stroke stroke;
        std::optional<Point> last;
        const auto finish = [&] {
            if (stroke.points.size() > 1) {
                stroke.closed = stroke.points.size() > 3 && (stroke.points.front().at - stroke.points.back().at).length() < touching;
                strokes.push_back(std::move(stroke));
            }
            stroke = {};
        };
        for (std::size_t index = 0; index < drawing.shapeCount(); ++index) {
            auto* shape = drawing.shape(index);
            if (shape == nullptr || !(shape->length() > 0)) { continue; }
            const auto start = place(shape->nextVector(0));
            if (!start.has_value()) { finish(); last.reset(); continue; }
            if (!last.has_value() || (start->at - last->at).length() > touching) { finish(); }
            stroke.add(*start);
            constexpr int probes = 8;
            const auto end = place(shape->nextVector(1));
            double stray = 0, walked = 0;
            auto previous = *start;
            for (int probe = 1; end.has_value() && probe < probes; ++probe) {
                const auto share = probe / static_cast<float>(probes);
                const auto point = place(shape->nextVector(share));
                if (!point.has_value()) { stray = 1; break; }
                const auto straight = between(*start, *end, share);
                stray = std::max(stray, (point->at - straight.at).length());
                for (std::size_t channel = 0; channel < 3; ++channel) { stray = std::max(stray, std::abs(point->colour[channel] - straight.colour[channel]) * .02); }
                walked += (point->at - previous.at).length();
                previous = *point;
            }
            const auto steps = stray < 1.0e-4 ? 1 : static_cast<int>(std::clamp(std::ceil(walked * 40), 8.0, 96.0));
            for (int step = 1; step <= steps; ++step) {
                const auto point = place(shape->nextVector(step / static_cast<float>(steps)));
                last = point;
                if (!point.has_value()) { finish(); break; }
                stroke.add(*point);
            }
        }
        finish();
    }

    // The lit runs of a frame of points.
    template <typename Place>
    static void addPoints(std::vector<Stroke>& strokes, const PreparedPointFrames& frames, std::size_t frame, Place&& place) {
        const auto count = frames.pointsPerFrame();
        Stroke stroke;
        const auto finish = [&] {
            if (stroke.points.size() > 1) { strokes.push_back(std::move(stroke)); }
            stroke = {};
        };
        for (std::size_t index = 0; index <= count; ++index) {
            const auto& raw = frames.data()[frame * count + index % count];
            const auto lit = raw.r != 0 || raw.g != 0 || raw.b != 0;
            const auto point = lit ? place(osci::Point(raw.x, raw.y, raw.z, raw.r, raw.g, raw.b)) : std::nullopt;
            if (point.has_value()) { stroke.add(*point); } else { finish(); }
        }
        if (strokes.empty() && !stroke.points.empty()) { stroke.closed = true; }
        finish();
    }

    std::vector<Stroke> strokesOf(const std::vector<std::size_t>& clips, const Frame* frame, double time) const {
        std::vector<Stroke> strokes;
        const auto inScene = [](const osci::Point& raw) { return std::optional(Point {{raw.x, raw.y, raw.z}, {std::max(0.0f, raw.r), std::max(0.0f, raw.g), std::max(0.0f, raw.b)}}); };
        for (const auto index : clips) {
            const auto& clip = composition.clips[index];
            if (!clip.active(time) || !clip.visible(time) || clip.source == nullptr) { continue; }
            const auto placed = [&](const osci::Point& raw) { return place(clip, raw, time); };
            // Two inside it that are part way through a blend of their own.
            if (frame != nullptr) {
                for (const auto& blend : frame->blends) {
                    if (blend.clip == index) { addDrawing(strokes, *blend.drawing, inScene); }
                }
            }
            const auto* shown = frame != nullptr ? frame->drawing(index) : nullptr;
            const auto at = clip.source->frameIndex(clip.localTime(time));
            const auto* drawing = shown != nullptr ? shown : clip.source->drawingAt(at);
            if (drawing != nullptr) {
                addDrawing(strokes, *drawing, placed);
            } else if (clip.source->pointFrames() != nullptr) {
                addPoints(strokes, *clip.source->pointFrames(), at, placed);
            }
        }
        return strokes;
    }

    // Shapes for a run of points, end to end.
    static void addLine(std::vector<std::unique_ptr<osci::Shape>>& shapes, const std::vector<Point>& points, float gain = 1) {
        for (std::size_t index = 1; index < points.size(); ++index) {
            if ((points[index].at - points[index - 1].at).length() > touching * .1) { shapes.push_back(std::make_unique<ColouredLine>(points[index - 1].drawn(gain), points[index].drawn(gain))); }
        }
    }
    // The part of all the strokes between two shares of their length.
    static void addPart(std::vector<std::unique_ptr<osci::Shape>>& shapes, const std::vector<Stroke>& strokes, double low, double high) {
        double total = 0, before = 0;
        for (const auto& stroke : strokes) { total += stroke.length(); }
        for (const auto& stroke : strokes) {
            const auto from = std::max(0.0, low * total - before), to = std::min(stroke.length(), high * total - before);
            if (to > from) { addLine(shapes, cut(stroke, from, to).points); }
            before += stroke.length();
        }
    }

    // A piece of a stroke: its points, and how far through it (0 to 1) each
    // is. Past a closed stroke's end it goes on from its start.
    struct Piece {
        std::vector<Point> points;
        std::vector<double> along;
        Point at(double share) const {
            const auto next = std::upper_bound(along.begin(), along.end(), share);
            if (next == along.begin()) { return points.front(); }
            if (next == along.end()) { return points.back(); }
            const auto index = static_cast<std::size_t>(next - along.begin());
            const auto step = along[index] - along[index - 1];
            return between(points[index - 1], points[index], step > 0 ? (share - along[index - 1]) / step : 0.0);
        }
        void reverse() {
            std::reverse(points.begin(), points.end());
            std::reverse(along.begin(), along.end());
            for (auto& value : along) { value = 1 - value; }
        }
    };
    static Piece cut(const Stroke& stroke, double from, double to) {
        Piece piece;
        const auto length = stroke.length(), span = to - from;
        const auto add = [&](const Point& point, double distance) {
            piece.points.push_back(point);
            piece.along.push_back(span > 0 ? std::clamp((distance - from) / span, 0.0, 1.0) : 0.0);
        };
        add(stroke.at(from >= length ? from - length : from), from);
        for (const auto turn : {0.0, length}) {
            for (std::size_t index = 0; index < stroke.points.size(); ++index) {
                const auto distance = stroke.along[index] + turn;
                if (distance > from + touching && distance < to - touching) { add(stroke.points[index], distance); }
            }
            if (to <= length) { break; }
        }
        add(stroke.at(to > length + touching ? to - length : to), to);
        return piece;
    }

    // Where the pieces of a picture are cut: which stroke, and from and to
    // what share of its length.
    struct Cut {
        std::size_t stroke;
        double from, to;
    };
    // `count` pieces of about the same length, at least one a stroke; closed
    // strokes start `turn` of a piece round.
    static std::vector<Cut> cuts(const std::vector<Stroke>& strokes, std::size_t count, double turn) {
        std::vector<std::size_t> shares(strokes.size(), 1);
        double total = 0;
        for (const auto& stroke : strokes) { total += stroke.length(); }
        // Each piece more goes to the stroke whose pieces are longest.
        const auto spare = count - strokes.size();
        std::size_t given = 0;
        for (std::size_t index = 0; index < strokes.size() && total > 0; ++index) {
            const auto more = static_cast<std::size_t>(std::floor(static_cast<double>(spare) * strokes[index].length() / total));
            shares[index] += more;
            given += more;
        }
        for (; given < spare; ++given) {
            std::size_t longest = 0;
            for (std::size_t index = 1; index < strokes.size(); ++index) {
                if (strokes[index].length() / static_cast<double>(shares[index]) > strokes[longest].length() / static_cast<double>(shares[longest]) + 1.0e-9) { longest = index; }
            }
            ++shares[longest];
        }
        std::vector<Cut> made;
        made.reserve(count);
        for (std::size_t index = 0; index < strokes.size(); ++index) {
            const auto each = 1.0 / static_cast<double>(shares[index]);
            const auto start = strokes[index].closed ? turn * each : 0.0;
            for (std::size_t piece = 0; piece < shares[index]; ++piece) { made.push_back({index, start + each * static_cast<double>(piece), start + each * static_cast<double>(piece + 1)}); }
        }
        return made;
    }
    static Piece pieceOf(const std::vector<Stroke>& strokes, const Cut& cutAt) {
        const auto& stroke = strokes[cutAt.stroke];
        return cut(stroke, cutAt.from * stroke.length(), cutAt.to * stroke.length());
    }

    // Which piece of the second picture each of the first goes to.
    struct Plan {
        std::vector<Cut> from, to;
        std::vector<std::size_t> goes;
        double cost = std::numeric_limits<double>::infinity();
    };
    struct Lie {
        Vec3 middle, direction;
    };
    static Lie lieOf(const Piece& piece) {
        const auto along = piece.points.back().at - piece.points.front().at;
        const auto length = along.length();
        return {piece.at(.5).at, length > 1.0e-9 ? along / length : Vec3 {}};
    }
    static double apart(const Lie& a, const Lie& b) {
        const auto way = a.middle - b.middle;
        return way.dot(way) + .03 * (1 - std::abs(a.direction.dot(b.direction)));
    }
    static Plan pair(std::vector<Cut> from, std::vector<Cut> to, const std::vector<Stroke>& first, const std::vector<Stroke>& second) {
        const auto count = from.size();
        std::vector<Lie> starts, ends;
        for (const auto& each : from) { starts.push_back(lieOf(pieceOf(first, each))); }
        for (const auto& each : to) { ends.push_back(lieOf(pieceOf(second, each))); }
        struct Pair {
            double cost;
            std::uint32_t from, to;
        };
        std::vector<Pair> pairs;
        pairs.reserve(count * count);
        for (std::uint32_t a = 0; a < count; ++a) {
            for (std::uint32_t b = 0; b < count; ++b) { pairs.push_back({apart(starts[a], ends[b]), a, b}); }
        }
        std::sort(pairs.begin(), pairs.end(), [](const Pair& a, const Pair& b) { return std::tie(a.cost, a.from, a.to) < std::tie(b.cost, b.from, b.to); });
        Plan plan {std::move(from), std::move(to), std::vector<std::size_t>(count, count), 0};
        std::vector<char> taken(count, 0);
        for (const auto& each : pairs) {
            if (plan.goes[each.from] != count || taken[each.to] != 0) { continue; }
            plan.goes[each.from] = each.to;
            taken[each.to] = 1;
        }
        // Then any two that would both do better the other way round swap.
        for (int round = 0; round < 30; ++round) {
            bool swapped = false;
            for (std::size_t a = 0; a < count; ++a) {
                for (std::size_t b = a + 1; b < count; ++b) {
                    const auto now = apart(starts[a], ends[plan.goes[a]]) + apart(starts[b], ends[plan.goes[b]]);
                    const auto other = apart(starts[a], ends[plan.goes[b]]) + apart(starts[b], ends[plan.goes[a]]);
                    if (other < now - 1.0e-9) {
                        std::swap(plan.goes[a], plan.goes[b]);
                        swapped = true;
                    }
                }
            }
            if (!swapped) { break; }
        }
        for (std::size_t a = 0; a < count; ++a) { plan.cost += apart(starts[a], ends[plan.goes[a]]); }
        return plan;
    }
    static Plan planFor(const std::vector<Stroke>& from, const std::vector<Stroke>& to, std::size_t count) {
        const auto turns = [count](const std::vector<Stroke>& strokes) {
            return count <= fewPieces && std::any_of(strokes.begin(), strokes.end(), [](const Stroke& stroke) { return stroke.closed; }) ? 6 : 1;
        };
        Plan best;
        const auto fromTurns = turns(from), toTurns = turns(to);
        for (int a = 0; a < fromTurns; ++a) {
            for (int b = 0; b < toTurns; ++b) {
                auto plan = pair(cuts(from, count, a / static_cast<double>(fromTurns)), cuts(to, count, b / static_cast<double>(toTurns)), from, to);
                if (plan.cost < best.cost - 1.0e-9) { best = std::move(plan); }
            }
        }
        return best;
    }

    // All but a picture's longest strokes, taken out of it.
    static std::vector<Stroke> takeRest(std::vector<Stroke>& strokes, std::size_t kept) {
        if (strokes.size() <= kept) { return {}; }
        std::vector<std::size_t> order(strokes.size());
        std::iota(order.begin(), order.end(), std::size_t {0});
        std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return strokes[a].length() > strokes[b].length(); });
        std::vector<char> keeps(strokes.size(), 0);
        for (std::size_t index = 0; index < kept; ++index) { keeps[order[index]] = 1; }
        std::vector<Stroke> rest, longest;
        for (std::size_t index = 0; index < strokes.size(); ++index) { (keeps[index] != 0 ? longest : rest).push_back(std::move(strokes[index])); }
        strokes = std::move(longest);
        return rest;
    }

    void morph(std::vector<std::unique_ptr<osci::Shape>>& shapes, const PreparedBlend& blend, std::vector<Stroke> from, std::vector<Stroke> to, double share) const {
        // With nothing to turn from, or into, what there is fades.
        const auto matched = !from.empty() && !to.empty();
        const auto fading = takeRest(from, matched ? mostPieces : 0), rising = takeRest(to, matched ? mostPieces : 0);
        for (const auto& stroke : fading) { addLine(shapes, stroke.points, static_cast<float>(1 - share)); }
        if (matched) {
            const auto count = std::clamp(std::max({static_cast<std::size_t>(std::max(1, blend.pieces)), from.size(), to.size()}), std::size_t {1}, mostPieces);
            // Planned as both are half way through, so pieces keep to the
            // same places however the clips move meanwhile; as they are now
            // only where their lines are not the same ones all through.
            const auto middle = (blend.start + blend.end) / 2;
            auto fromThen = strokesOf(blend.from, nullptr, middle), toThen = strokesOf(blend.to, nullptr, middle);
            takeRest(fromThen, mostPieces);
            takeRest(toThen, mostPieces);
            const auto alike = [](const std::vector<Stroke>& a, const std::vector<Stroke>& b) {
                return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](const Stroke& x, const Stroke& y) { return x.closed == y.closed; });
            };
            const auto steady = alike(from, fromThen) && alike(to, toThen);
            const auto plan = steady ? planFor(fromThen, toThen, count) : planFor(from, to, count);
            // In the order, and the way round, of whichever picture is
            // nearer, so lines that were or will be whole draw as one.
            const auto later = share > .5;
            std::vector<std::size_t> order(count);
            std::iota(order.begin(), order.end(), std::size_t {0});
            if (later) { std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return plan.goes[a] < plan.goes[b]; }); }
            for (const auto index : order) {
                auto a = pieceOf(from, plan.from[index]), b = pieceOf(to, plan.to[plan.goes[index]]);
                // The short way round, as judged when it was planned.
                const auto ways = steady ? lieOf(pieceOf(fromThen, plan.from[index])).direction.dot(lieOf(pieceOf(toThen, plan.to[plan.goes[index]])).direction) : lieOf(a).direction.dot(lieOf(b).direction);
                if (ways < 0) { (later ? a : b).reverse(); }
                std::vector<double> stops = a.along;
                stops.insert(stops.end(), b.along.begin(), b.along.end());
                std::sort(stops.begin(), stops.end());
                stops.erase(std::unique(stops.begin(), stops.end(), [](double x, double y) { return std::abs(x - y) < 1.0e-6; }), stops.end());
                std::vector<Point> points;
                points.reserve(stops.size());
                for (const auto stop : stops) { points.push_back(between(a.at(stop), b.at(stop), share)); }
                addLine(shapes, points);
            }
        }
        for (const auto& stroke : rising) { addLine(shapes, stroke.points, static_cast<float>(share)); }
    }

    const PreparedComposition& composition;
};
}
