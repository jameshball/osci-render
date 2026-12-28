#pragma once

#include "SungWords.h"
#include "CompositionRenderer.h"
#include "HiddenLineScene.h"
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
// A solid's lines come and go as it turns, so there are no pieces to keep to:
// it bends as a whole instead (see bend()).
//
// To draw, the first is rubbed out from its start as the second is drawn. To
// fade, both are drawn as they are, one dimming as the other brightens.
class BlendDrawer {
public:
    explicit BlendDrawer(const PreparedComposition& composition) : composition(composition) {}

    // The blend at `time`, from each clip's drawing in `frame` (with hidden
    // lines removed, and lit), or as its source has it.
    std::shared_ptr<const PreparedDrawing> draw(const PreparedBlend& blend, const Frame& frame, double time) const {
        const auto share = blend.share(time);
        const auto from = strokesOf(blend.from, &frame, time), to = strokesOf(blend.to, &frame, time);
        Lines lines;
        lines.xyOnly = composition.scope.xyOnly;
        // Where brightness is only the beam's time, less of it does as much.
        const auto even = blend.alone() && !lines.xyOnly;
        if (blend.letters) {
            addLetters(lines, from, 1 - share, even);
            addLetters(lines, to, share, even);
        } else if (blend.kind == BlendKind::draw) {
            addPart(lines, from, share, 1, even ? 1 - share : 1);
            addPart(lines, to, 0, share, even ? share : 1);
        } else if (blend.kind == BlendKind::fade) {
            for (const auto& stroke : from) { addLine(lines, stroke.points, 1 - share); }
            for (const auto& stroke : to) { addLine(lines, stroke.points, share); }
        } else if (blend.single) {
            open(lines, blend, from.empty() ? to : from, from.empty() ? share : 1 - share);
        } else {
            morph(lines, blend, from, to, time, share);
        }
        return std::make_shared<const PreparedDrawing>(std::move(lines.shapes), true, lines.weights);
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
        // The beam's time from its stroke's start to here, in the units of its
        // length: some of what a clip draws takes more than its length, or less.
        double spent = 0;
        osci::Point drawn(float gain) const {
            return osci::Point(static_cast<float>(at.x), static_cast<float>(at.y), static_cast<float>(at.z), colour[0] * gain, colour[1] * gain, colour[2] * gain);
        }
    };
    static Point between(const Point& a, const Point& b, double share) { return {a.at + (b.at - a.at) * share, mixed(a.colour, b.colour, static_cast<float>(share)), a.spent + (b.spent - a.spent) * share}; }
    // The point `place` along a line whose points are each `along` it.
    static Point pointAlong(const std::vector<Point>& points, const std::vector<double>& along, double place) {
        const auto next = std::upper_bound(along.begin(), along.end(), place);
        if (next == along.begin()) { return points.front(); }
        if (next == along.end()) { return points.back(); }
        const auto index = static_cast<std::size_t>(next - along.begin());
        const auto step = along[index] - along[index - 1];
        return between(points[index - 1], points[index], step > 0 ? (place - along[index - 1]) / step : 0.0);
    }

    // A line drawn without lifting the beam, and how far along it each point is.
    struct Stroke {
        std::vector<Point> points;
        std::vector<double> along;
        bool closed = false;
        // Which letter it is part of, of lyrics.
        std::size_t letter = 0;
        double length() const { return along.empty() ? 0.0 : along.back(); }
        double spent() const { return points.empty() ? 0.0 : points.back().spent; }
        // `taking`: the beam's time from the last to this, if not as long as it is.
        void add(Point point, std::optional<double> taking = std::nullopt) {
            const auto step = points.empty() ? 0.0 : (point.at - points.back().at).length();
            if (!points.empty() && !(step > touching * .1)) {
                // The beam stays where it is, as it does on a spark's head.
                points.back().spent += points.size() > 1 ? taking.value_or(0) : 0.0;
                return;
            }
            point.spent = spent() + (points.empty() ? 0.0 : taking.value_or(step));
            along.push_back(length() + step);
            points.push_back(point);
        }
        Point at(double distance) const { return pointAlong(points, along, distance); }
    };

    std::optional<Point> place(const PreparedClip& clip, const osci::Point& raw, double time) const {
        const auto torn = composition.torn.empty() ? composition.torn.end() : composition.torn.find(static_cast<std::size_t>(&clip - composition.clips.data()));
        const auto point = composition.applyCompositionEffects((torn != composition.torn.end() ? torn->second : clip).processPoint(raw, time), time);
        if (!point.isFinite()) { return std::nullopt; }
        return Point {{point.x, point.y, point.z}, {std::max(0.0f, point.r), std::max(0.0f, point.g), std::max(0.0f, point.b)}};
    }

    // A drawing's shapes as strokes, straight ones by their ends.
    template <typename Place>
    static void addDrawing(std::vector<Stroke>& strokes, const PreparedDrawing& drawing, Place&& place, const std::vector<juce::Rectangle<float>>* letters = nullptr) {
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
            if (stroke.points.empty() && letters != nullptr) { stroke.letter = letterAt(*letters, shape->nextVector(0)); }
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
            // What its drawing gives it, as much bigger or smaller as it is drawn.
            const auto size = (walked + (end.has_value() ? (end->at - previous.at).length() : 0.0)) / shape->length();
            for (int step = 1; step <= steps; ++step) {
                const auto point = place(shape->nextVector(step / static_cast<float>(steps)));
                last = point;
                if (!point.has_value()) { finish(); break; }
                stroke.add(*point, drawing.beamOf(index) * size / steps);
            }
        }
        finish();
    }

    // The lit runs of a frame of points.
    template <typename Place>
    static void addPoints(std::vector<Stroke>& strokes, const PreparedPointFrames& frames, std::size_t frame, Place&& place) {
        const auto count = frames.pointsPerFrame();
        const auto* points = frames.frame(frame);
        if (points == nullptr) { return; }
        Stroke stroke;
        const auto finish = [&] {
            if (stroke.points.size() > 1) { strokes.push_back(std::move(stroke)); }
            stroke = {};
        };
        for (std::size_t index = 0; index <= count; ++index) {
            const auto& raw = points[index % count];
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
            const auto at = clip.source->frameIndex(clip.sourceTime(time));
            const auto* drawing = shown != nullptr ? shown : clip.source->drawingAt(at);
            if (drawing != nullptr) {
                addDrawing(strokes, *drawing, placed, clip.letters.get());
            } else if (clip.source->pointFrames() != nullptr) {
                addPoints(strokes, *clip.source->pointFrames(), at, placed);
            }
        }
        return strokes;
    }

    // What is drawn, and how much of the beam's time each part of it takes for
    // its length (see litWeight): a line on its way out is drawn quickly, so
    // the others get the time.
    struct Lines {
        bool xyOnly = false;
        std::vector<std::unique_ptr<osci::Shape>> shapes;
        std::vector<double> weights;
    };
    // Shapes for a run of points, end to end.
    static void addLine(Lines& lines, const std::vector<Point>& points, double gain = 1) {
        if (gain < .01) { return; }
        for (std::size_t index = 1; index < points.size(); ++index) {
            const auto length = (points[index].at - points[index - 1].at).length();
            if (length > touching * .1) {
                lines.shapes.push_back(std::make_unique<ColouredLine>(points[index - 1].drawn(static_cast<float>(gain)), points[index].drawn(static_cast<float>(gain))));
                lines.weights.push_back(litWeight(gain, lines.xyOnly) * std::abs(points[index].spent - points[index - 1].spent) / length);
            }
        }
    }
    // The part of all the strokes between two shares of their length.
    static void addPart(Lines& lines, const std::vector<Stroke>& strokes, double low, double high, double gain) {
        double total = 0, before = 0;
        for (const auto& stroke : strokes) { total += stroke.length(); }
        for (const auto& stroke : strokes) {
            const auto from = std::max(0.0, low * total - before), to = std::min(stroke.length(), high * total - before);
            if (to > from) { addLine(lines, cut(stroke, from, to).points, gain); }
            before += stroke.length();
        }
    }

    // The first letters, up to a share of them, whole; `even`: as bright as
    // all of them would be.
    static void addLetters(Lines& lines, const std::vector<Stroke>& strokes, double share, bool even) {
        std::size_t last = 0;
        for (const auto& stroke : strokes) { last = std::max(last, stroke.letter); }
        const auto shown = std::ceil(share * static_cast<double>(last + 1) - 1.0e-6);
        double all = 0, some = 0;
        for (const auto& stroke : strokes) {
            all += stroke.length();
            if (static_cast<double>(stroke.letter) < shown) { some += stroke.length(); }
        }
        for (const auto& stroke : strokes) {
            if (static_cast<double>(stroke.letter) < shown) { addLine(lines, stroke.points, even && all > 0 ? some / all : 1); }
        }
    }

    // A piece of a stroke: its points, and how far through it (0 to 1) each
    // is. Past a closed stroke's end it goes on from its start.
    struct Piece {
        std::vector<Point> points;
        std::vector<double> along;
        Point at(double share) const { return pointAlong(points, along, share); }
        void reverse() {
            std::reverse(points.begin(), points.end());
            std::reverse(along.begin(), along.end());
            for (auto& value : along) { value = 1 - value; }
        }
    };
    static Piece cut(const Stroke& stroke, double from, double to) {
        Piece piece;
        const auto length = stroke.length(), span = to - from;
        // Past its end, it goes on from its start.
        const auto add = [&](Point point, double distance, bool past) {
            if (past) { point.spent += stroke.spent(); }
            piece.points.push_back(point);
            piece.along.push_back(span > 0 ? std::clamp((distance - from) / span, 0.0, 1.0) : 0.0);
        };
        add(stroke.at(from >= length ? from - length : from), from, from >= length);
        for (const auto turn : {0.0, length}) {
            for (std::size_t index = 0; index < stroke.points.size(); ++index) {
                const auto distance = stroke.along[index] + turn;
                if (distance > from + touching && distance < to - touching) { add(stroke.points[index], distance, turn > 0); }
            }
            if (to <= length) { break; }
        }
        add(stroke.at(to > length + touching ? to - length : to), to, to > length + touching);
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

    // Of what each `goes` to, any two that would do better between them the
    // other way round swap, until none would.
    template <typename Cost>
    static void swapPairs(std::vector<std::size_t>& goes, int rounds, const Cost& cost) {
        for (int round = 0; round < rounds; ++round) {
            bool swapped = false;
            for (std::size_t a = 0; a < goes.size(); ++a) {
                for (std::size_t b = a + 1; b < goes.size(); ++b) {
                    if (cost(a, goes[b]) + cost(b, goes[a]) < cost(a, goes[a]) + cost(b, goes[b]) - 1.0e-9) {
                        std::swap(goes[a], goes[b]);
                        swapped = true;
                    }
                }
            }
            if (!swapped) { break; }
        }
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
        swapPairs(plan.goes, 30, [&](std::size_t a, std::size_t b) { return apart(starts[a], ends[b]); });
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

    // How far lines near each of a set of places go: as the places do, blended
    // smoothly between them.
    struct Pull {
        struct Place { Vec3 at, goes; };
        std::vector<Place> places;
        Vec3 at(const Vec3& point) const {
            Vec3 sum;
            double weights = 0;
            for (const auto& place : places) {
                const auto away = point - place.at;
                const auto weight = std::exp(-away.dot(away) / (2 * reach * reach)) + 1.0e-9;
                sum = sum + place.goes * weight;
                weights += weight;
            }
            return sum / weights;
        }
        // 0 to 1: when a line there comes or goes, each in its own time but
        // the same time all through the blend.
        double turn(const Vec3& point) const {
            std::size_t nearest = 0;
            for (std::size_t index = 1; index < places.size(); ++index) {
                const auto here = point - places[index].at, best = point - places[nearest].at;
                if (here.dot(here) < best.dot(best)) { nearest = index; }
            }
            return std::fmod(static_cast<double>(nearest) * .6180339887, 1.0);
        }
        static constexpr double reach = .11;
    };
    // `strokes` moved `moved` of the way they are pulled, each with its own
    // part of what `shown` of them are.
    static void addPulled(Lines& lines, const std::vector<Stroke>& strokes, const Pull& pull, double moved, double shown) {
        // How long each line takes to come or go, of the whole blend.
        constexpr double taking = .75;
        for (const auto& stroke : strokes) {
            const auto risen = std::clamp((shown - pull.turn(stroke.at(stroke.length() / 2).at) * (1 - taking)) / taking, 0.0, 1.0);
            const auto gain = risen * risen * (3 - 2 * risen);
            if (gain < .01) { continue; }
            const auto pulled = [&](Point point) {
                point.at = point.at + pull.at(point.at) * moved;
                return point;
            };
            std::vector<Point> points {pulled(stroke.points.front())};
            for (std::size_t index = 1; index < stroke.points.size(); ++index) {
                const auto &a = stroke.points[index - 1], &b = stroke.points[index];
                addBent(points, a, b, points.back(), pulled(b), pulled, stroke.along[index] - stroke.along[index - 1]);
            }
            addLine(lines, points, gain);
        }
    }
    // The line from `a` to `b` once pulled, from `start` to `end`: in as many
    // parts as it bends.
    template <typename Pulled>
    static void addBent(std::vector<Point>& points, const Point& a, const Point& b, const Point& start, const Point& end, const Pulled& pulled, double length) {
        if (length > .03) {
            const auto half = between(a, b, .5), bent = pulled(half);
            if (length > .3 || (bent.at - between(start, end, .5).at).length() > .003) {
                const auto from = start;
                addBent(points, a, half, from, bent, pulled, length / 2);
                addBent(points, half, b, bent, end, pulled, length / 2);
                return;
            }
        }
        points.push_back(end);
    }
    // Both pictures whole, each bent towards the other: the first goes from as
    // it is to about the second's shape as its lines go out, and the second
    // comes from about the first's as its lines come up. Where each part goes is
    // worked out from the clips' own lines, hidden ones too, which are the same
    // ones all through however the clips turn. False when they aren't.
    bool bend(Lines& lines, const PreparedBlend& blend, PlannedMorph& planned, const std::vector<Stroke>& from, const std::vector<Stroke>& to, double time, double share) const;
    // Whether any of them is a solid, some of whose lines are always behind it:
    // asked of the clips, so that where nothing is hidden it blends the same way.
    bool turns(const std::vector<std::size_t>& clips) const {
        return std::any_of(clips.begin(), clips.end(), [&](std::size_t index) {
            const auto& clip = composition.clips[index];
            const auto* drawing = clip.source != nullptr && clip.mayBeSolid() ? clip.source->drawingAt(0) : nullptr;
            return drawing != nullptr && !drawing->faces().empty() && !drawing->faces().planar;
        });
    }
    static bool alike(const std::vector<Stroke>& a, const std::vector<Stroke>& b) {
        return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](const Stroke& x, const Stroke& y) { return x.closed == y.closed; });
    }
    // Places spread evenly along all of a picture's lines: which stroke, and
    // what share of its length along it.
    using Mark = std::pair<std::size_t, double>;
    static constexpr std::size_t marks = 220;
    static std::vector<Mark> marksOf(const std::vector<Stroke>& strokes) {
        double total = 0, before = 0;
        for (const auto& stroke : strokes) { total += stroke.length(); }
        std::vector<Mark> found;
        std::size_t index = 0;
        for (std::size_t mark = 0; mark < marks; ++mark) {
            const auto at = (static_cast<double>(mark) + .5) / static_cast<double>(marks) * total;
            while (index + 1 < strokes.size() && before + strokes[index].length() < at) { before += strokes[index++].length(); }
            found.push_back({index, strokes[index].length() > 0 ? std::clamp((at - before) / strokes[index].length(), 0.0, 1.0) : 0.0});
        }
        return found;
    }
    // Which place of the second each of the first goes to, all together going
    // about as little as they can: nearest first, then any two that would both
    // do better the other way round swap. Each picture's middle counts as the
    // same place, so one off to the side doesn't fold up.
    static std::vector<std::size_t> matched(std::vector<Vec3> from, std::vector<Vec3> to) {
        const auto centre = [](std::vector<Vec3>& places) {
            Vec3 middle;
            for (const auto& place : places) { middle = middle + place / static_cast<double>(places.size()); }
            for (auto& place : places) { place = place - middle; }
        };
        centre(from);
        centre(to);
        const auto count = from.size();
        const auto cost = [&](std::size_t a, std::size_t b) { const auto way = to[b] - from[a]; return way.dot(way); };
        std::vector<std::size_t> goes(count, count);
        std::vector<char> taken(count, 0);
        for (std::size_t a = 0; a < count; ++a) {
            std::size_t best = count;
            for (std::size_t b = 0; b < count; ++b) {
                if (taken[b] == 0 && (best == count || cost(a, b) < cost(a, best))) { best = b; }
            }
            goes[a] = best;
            taken[best] = 1;
        }
        swapPairs(goes, 40, cost);
        return goes;
    }

    // A picture opening out of a dot in its middle, `share` of the way: in
    // pieces, each setting off in its own time. A solid's lines come and go as
    // it turns, so it opens all at once.
    void open(Lines& lines, const PreparedBlend& blend, std::vector<Stroke> strokes, double share) const {
        if (strokes.empty()) { return; }
        const auto whole = turns(blend.from) || turns(blend.to);
        Vec3 low = strokes.front().points.front().at, high = low;
        double total = 0;
        for (const auto& stroke : strokes) {
            total += stroke.length();
            for (const auto& point : stroke.points) {
                low = {std::min(low.x, point.at.x), std::min(low.y, point.at.y), std::min(low.z, point.at.z)};
                high = {std::max(high.x, point.at.x), std::max(high.y, point.at.y), std::max(high.z, point.at.z)};
            }
        }
        const auto dot = (low + high) / 2;
        // How long each piece takes to get where it goes, of the whole.
        constexpr double taking = .6;
        const auto opened = [&](std::vector<Point> points, double turn) {
            const auto along = whole ? share : easeBlend((share - turn * (1 - taking)) / taking);
            for (auto& point : points) { point.at = dot + (point.at - dot) * along; }
            return points;
        };
        std::vector<std::vector<Point>> made;
        if (whole || strokes.size() >= mostPieces) {
            for (const auto& stroke : strokes) { made.push_back(opened(stroke.points, std::fmod(static_cast<double>(made.size()) * .6180339887, 1.0))); }
        } else {
            for (const auto& each : cuts(strokes, std::clamp(static_cast<std::size_t>(std::max(1, blend.pieces)), strokes.size(), mostPieces), 0)) {
                made.push_back(opened(pieceOf(strokes, each).points, std::fmod(static_cast<double>(made.size()) * .6180339887, 1.0)));
            }
        }
        // As bright as all of it will be, or the dot would burn.
        double drawn = 0;
        for (const auto& points : made) {
            for (std::size_t index = 1; index < points.size(); ++index) { drawn += (points[index].at - points[index - 1].at).length(); }
        }
        const auto gain = std::min(1.0, share * 8) * (.6 + .4 * std::min(1.0, total > 0 ? drawn / total : 0.0));
        for (const auto& points : made) { addLine(lines, points, gain); }
    }

    void morph(Lines& lines, const PreparedBlend& blend, std::vector<Stroke> from, std::vector<Stroke> to, double time, double share) const;
    PlannedMorph& plannedFor(const PreparedBlend& blend, double time) const;

    friend struct PlannedMorph;
    const PreparedComposition& composition;
};

// Both pictures of a morph half way through it, their own lines, hidden ones
// too, and what goes where, worked out from them: the same for all its frames.
struct PlannedMorph {
    std::vector<BlendDrawer::Stroke> from, to;
    // Those of them there are pieces enough for.
    std::vector<BlendDrawer::Stroke> fromLongest, toLongest;
    // Which piece goes to which, for lines that are the same ones all along.
    std::optional<BlendDrawer::Plan> pieces;
    // Which place on the second each on the first goes to, for one that bends.
    std::vector<BlendDrawer::Mark> fromMarks, toMarks;
    std::vector<std::size_t> goes;
};

inline PlannedMorph& BlendDrawer::plannedFor(const PreparedBlend& blend, double time) const {
    if (blend.planned == nullptr) {
        // Those that are over are done with: long lyrics have hundreds.
        for (const auto& other : composition.blends) {
            if (!other.active(time)) { other.planned.reset(); }
        }
        const auto middle = (blend.start + blend.end) / 2;
        auto planned = std::make_shared<PlannedMorph>();
        planned->from = strokesOf(blend.from, nullptr, middle);
        planned->to = strokesOf(blend.to, nullptr, middle);
        planned->fromLongest = planned->from;
        planned->toLongest = planned->to;
        takeRest(planned->fromLongest, mostPieces);
        takeRest(planned->toLongest, mostPieces);
        blend.planned = std::move(planned);
    }
    return *blend.planned;
}

inline bool BlendDrawer::bend(Lines& lines, const PreparedBlend& blend, PlannedMorph& planned, const std::vector<Stroke>& from, const std::vector<Stroke>& to, double time, double share) const {
    const auto fromNow = strokesOf(blend.from, nullptr, time), toNow = strokesOf(blend.to, nullptr, time);
    if (fromNow.empty() || toNow.empty() || !alike(fromNow, planned.from) || !alike(toNow, planned.to)) { return false; }
    const auto placesOf = [](const std::vector<Stroke>& strokes, const std::vector<Mark>& marks) {
        std::vector<Vec3> places;
        for (const auto& [stroke, at] : marks) { places.push_back(strokes[stroke].at(at * strokes[stroke].length()).at); }
        return places;
    };
    if (planned.goes.empty()) {
        planned.fromMarks = marksOf(planned.from);
        planned.toMarks = marksOf(planned.to);
        planned.goes = matched(placesOf(planned.from, planned.fromMarks), placesOf(planned.to, planned.toMarks));
    }
    const auto starts = placesOf(fromNow, planned.fromMarks), ends = placesOf(toNow, planned.toMarks);
    Pull out, in;
    for (std::size_t index = 0; index < starts.size(); ++index) {
        const auto way = ends[planned.goes[index]] - starts[index];
        out.places.push_back({starts[index], way});
        in.places.push_back({ends[planned.goes[index]], way * -1.0});
    }
    addPulled(lines, from, out, share, 1 - share);
    addPulled(lines, to, in, 1 - share, share);
    return true;
}

inline void BlendDrawer::morph(Lines& lines, const PreparedBlend& blend, std::vector<Stroke> from, std::vector<Stroke> to, double time, double share) const {
    // With nothing to turn from, or into, what there is fades.
    const auto matched = !from.empty() && !to.empty();
    const auto fading = takeRest(from, matched ? mostPieces : 0), rising = takeRest(to, matched ? mostPieces : 0);
    for (const auto& stroke : fading) { addLine(lines, stroke.points, 1 - share); }
    if (matched) {
        const auto count = std::clamp(std::max({static_cast<std::size_t>(std::max(1, blend.pieces)), from.size(), to.size()}), std::size_t {1}, mostPieces);
        // Planned as both are half way through, so pieces keep to the
        // same places however the clips move meanwhile; as they are now
        // only where their lines are not the same ones all through.
        auto& planned = plannedFor(blend, time);
        const auto &fromThen = planned.fromLongest, &toThen = planned.toLongest;
        const auto steady = alike(from, fromThen) && alike(to, toThen);
        if ((!steady || turns(blend.from) || turns(blend.to)) && bend(lines, blend, planned, from, to, time, share)) { return; }
        if (steady && !planned.pieces.has_value()) { planned.pieces = planFor(fromThen, toThen, count); }
        const auto now = steady ? Plan {} : planFor(from, to, count);
        const auto& plan = steady ? *planned.pieces : now;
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
            addLine(lines, points);
        }
    }
    for (const auto& stroke : rising) { addLine(lines, stroke.points, share); }
}
}
