#pragma once

#include "HiddenLineDepth.h"
#include <osci_render_core/osci_render_core.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>
#include <unordered_map>
#include <vector>

// Lines a surface shows, simplified for a beam. A dense model's edges and
// outline reach here as thousands of scraps, and a beam spends its time
// between them rather than on them: all of them drawn is a dim haze. Joined
// end to end they are strokes, and the strokes too short to say anything are
// left out, so those that show the shape are bright. What is left out fades
// rather than vanishes, so nothing blinks as the scene moves.
namespace motion::hidden::strokes {
// A straight piece of a line that shows: its ends in its clip's own space and
// on screen.
struct Piece {
    osci::Point from, to;
    Screen start, end;
    // On a surface's outline, which curves as the surface does however
    // coarsely it is made, rather than along an edge.
    bool curves = false;
    // How far behind it is what it stands before, 0 (at it) to 1 (far off, or
    // nothing): how much an outline says.
    double before = 1;
    // Laid on a surface (a spiral, slices), which curves with it a little:
    // its corners are cut close, so it still turns at an edge.
    bool laid = false;
};
// A straight stretch of a stroke, over the pieces from `first` to `last` (as
// they come along it, either way round), how bright it is drawn, and whether
// it starts a stroke.
struct Stretch {
    osci::Point from, to;
    std::size_t first = 0, last = 0;
    bool firstReversed = false, lastReversed = false, starts = false;
    double brightness = 1;
};
// A line as it is drawn, and how long it is on screen.
struct Stroke {
    std::vector<Stretch> stretches;
    Screen start, end;
    double length = 0;
    // How much it says, to choose what is drawn when the beam can't draw it
    // all: an edge of something made as much as it is long; an outline as much
    // as it stands out from what is behind it. Past a length all say as much,
    // so which are drawn doesn't turn on how strokes happen to join, which
    // changes from frame to frame.
    double worth = 0;
    // How much of the beam's time it is given (see shareOut).
    double share = 1;
    static double worthOf(double length, bool edge, double before) { return std::min(length, .3) * (edge ? 1.5 : .45 + .55 * before); }
    // The samples a beam needs to draw it at all: its ends lit and dark, and
    // its corners (see PreparedDrawing::corner; it sweeps through a gentler
    // turn, which costs it little).
    double samples() const {
        double needed = 4;
        for (std::size_t index = 1; index < stretches.size(); ++index) {
            const auto along = [](const Stretch& stretch) { return Vec3 {stretch.to.x - stretch.from.x, stretch.to.y - stretch.from.y, stretch.to.z - stretch.from.z}; };
            const auto a = along(stretches[index - 1]), b = along(stretches[index]);
            needed += a.dot(b) < .9 * std::sqrt(a.dot(a) * b.dot(b)) ? 1 : .35;
        }
        return needed;
    }
};
struct Limits {
    // Strokes shorter than half of this are left out, and ones as long are
    // drawn in full (all in the screen's units: it is 2 across).
    double shortest = 0;
    // Ends this near, going the same way, are joined.
    double gap = 0;
    // How far a stroke may be moved to draw it in fewer stretches.
    double tolerance = 0;
    // `amount` 0..1, as the Simplify property has it.
    static Limits of(double amount) { return {.shortest = .3 * amount * amount + .04 * amount, .gap = .03 * amount, .tolerance = .001 + .006 * amount}; }
};

namespace detail {
struct Direction {
    double x = 0, y = 0;
};
inline double distance(const Screen& a, const Screen& b) { return std::hypot(b.x - a.x, b.y - a.y); }
inline Direction heading(const Screen& from, const Screen& to) {
    const auto length = distance(from, to);
    return length > 1.0e-12 ? Direction {(to.x - from.x) / length, (to.y - from.y) / length} : Direction {};
}
// Which points of a path to keep so it strays no further than `tolerance`.
inline void keepCorners(const std::vector<Screen>& path, std::size_t first, std::size_t last, double tolerance, std::vector<char>& kept) {
    std::vector<std::pair<std::size_t, std::size_t>> pending {{first, last}};
    while (!pending.empty()) {
        const auto [low, high] = pending.back();
        pending.pop_back();
        double furthest = tolerance;
        std::size_t found = 0;
        const auto along = heading(path[low], path[high]);
        const auto length = distance(path[low], path[high]);
        for (auto index = low + 1; index < high; ++index) {
            const auto x = path[index].x - path[low].x, y = path[index].y - path[low].y;
            const auto share = std::clamp(x * along.x + y * along.y, 0.0, length);
            const auto stray = std::hypot(x - along.x * share, y - along.y * share);
            if (stray > furthest) {
                furthest = stray;
                found = index;
            }
        }
        if (found == 0) { continue; }
        kept[found] = 1;
        pending.push_back({low, found});
        pending.push_back({found, high});
    }
}
}

// The pieces of outlines that run along an edge drawn anyway, left out: the
// two would be one thick line, or a pair of lines where the surface has one
// edge.
inline void dropDoubled(std::vector<Piece>& pieces, std::vector<std::size_t>& from) {
    constexpr double cell = 3 * DepthBuffer::pixel;
    std::unordered_map<std::int64_t, std::vector<detail::Direction>> edges;
    const auto cellOf = [](double value) { return static_cast<std::int64_t>(std::floor(value / cell)); };
    const auto key = [](std::int64_t x, std::int64_t y) { return x * 1000003 + y; };
    const auto along = [&](const Piece& piece, auto&& visit) {
        const auto length = detail::distance(piece.start, piece.end);
        const auto steps = static_cast<int>(std::clamp(std::ceil(length / cell), 1.0, 1000.0));
        for (int step = 0; step <= steps; ++step) {
            const auto share = static_cast<double>(step) / steps;
            visit(piece.start.x + (piece.end.x - piece.start.x) * share, piece.start.y + (piece.end.y - piece.start.y) * share);
        }
        return steps + 1;
    };
    const auto onScreen = [](const Piece& piece) { return std::max({std::abs(piece.start.x), std::abs(piece.start.y), std::abs(piece.end.x), std::abs(piece.end.y)}) < 4; };
    for (const auto& piece : pieces) {
        if (piece.curves || !onScreen(piece)) { continue; }
        const auto heading = detail::heading(piece.start, piece.end);
        along(piece, [&](double x, double y) { edges[key(cellOf(x), cellOf(y))].push_back(heading); });
    }
    if (edges.empty()) { return; }
    std::size_t kept = 0;
    for (std::size_t index = 0; index < pieces.size(); ++index) {
        const auto& piece = pieces[index];
        if (piece.curves && onScreen(piece)) {
            const auto heading = detail::heading(piece.start, piece.end);
            int covered = 0;
            const auto steps = along(piece, [&](double x, double y) {
                for (std::int64_t across = -1; across <= 1; ++across) {
                    for (std::int64_t up = -1; up <= 1; ++up) {
                        const auto found = edges.find(key(cellOf(x) + across, cellOf(y) + up));
                        if (found == edges.end()) { continue; }
                        if (std::any_of(found->second.begin(), found->second.end(), [&](const auto& edge) { return std::abs(edge.x * heading.x + edge.y * heading.y) > .9; })) {
                            ++covered;
                            return;
                        }
                    }
                }
            });
            if (covered * 2 > steps) { continue; }
        }
        pieces[kept] = pieces[index];
        from[kept] = from[index];
        ++kept;
    }
    pieces.resize(kept);
    from.resize(kept);
}

// The pieces joined end to end, as far as they go on from one another.
inline std::vector<Stroke> join(std::span<const Piece> pieces, const Limits& limits) {
    constexpr auto none = std::numeric_limits<std::uint32_t>::max();
    // Ends are numbered two to a piece: where it starts, then where it ends.
    const auto ends = static_cast<std::uint32_t>(pieces.size() * 2);
    const auto screenAt = [&](std::uint32_t end) -> const Screen& { return (end & 1) == 0 ? pieces[end / 2].start : pieces[end / 2].end; };
    const auto pointAt = [&](std::uint32_t end) -> const osci::Point& { return (end & 1) == 0 ? pieces[end / 2].from : pieces[end / 2].to; };
    // The way a stroke leaves a piece by one of its ends.
    const auto leaving = [&](std::uint32_t end) { return detail::heading(screenAt(end ^ 1), screenAt(end)); };
    std::vector<std::uint32_t> mate(ends, none);

    // Pieces that meet at a point go on from one another: a pair straight on,
    // and where more than two meet, the straightest pairs first.
    struct Hash {
        std::size_t operator()(const std::array<std::int64_t, 3>& key) const { return static_cast<std::size_t>((key[0] * 73856093) ^ (key[1] * 19349663) ^ (key[2] * 83492791)); }
    };
    std::unordered_map<std::array<std::int64_t, 3>, std::vector<std::uint32_t>, Hash> meetings;
    meetings.reserve(ends);
    for (std::uint32_t end = 0; end < ends; ++end) {
        const auto& at = pointAt(end);
        const auto rounded = [](float value) { return static_cast<std::int64_t>(std::llround(static_cast<double>(value) * 2.0e5)); };
        meetings[{rounded(at.x), rounded(at.y), rounded(at.z)}].push_back(end);
    }
    struct Pair {
        double cost;
        std::uint32_t a, b;
        bool operator<(const Pair& other) const { return std::tie(cost, a, b) < std::tie(other.cost, other.a, other.b); }
    };
    std::vector<Pair> pairs;
    const auto turn = [&](std::uint32_t a, std::uint32_t b) {
        const auto out = leaving(a), in = leaving(b);
        return 1 + out.x * in.x + out.y * in.y;
    };
    for (std::uint32_t end = 0; end < ends; ++end) {
        const auto& at = pointAt(end);
        const auto rounded = [](float value) { return static_cast<std::int64_t>(std::llround(static_cast<double>(value) * 2.0e5)); };
        const auto& here = meetings[{rounded(at.x), rounded(at.y), rounded(at.z)}];
        // Each meeting once, by its first end, so the order never depends on
        // how the map keeps them.
        if (here.front() != end || here.size() < 2) { continue; }
        pairs.clear();
        const auto most = std::min<std::size_t>(here.size(), 24);
        for (std::size_t a = 0; a < most; ++a) {
            for (std::size_t b = a + 1; b < most; ++b) {
                if (here[a] / 2 == here[b] / 2) { continue; }
                const auto cost = turn(here[a], here[b]);
                if (here.size() == 2 || cost < .6) { pairs.push_back({cost, here[a], here[b]}); }
            }
        }
        std::sort(pairs.begin(), pairs.end());
        for (const auto& pair : pairs) {
            if (mate[pair.a] == none && mate[pair.b] == none) {
                mate[pair.a] = pair.b;
                mate[pair.b] = pair.a;
            }
        }
    }
    // Ends left loose are joined over a small gap to one going the same way.
    if (limits.gap > 0) {
        std::unordered_map<std::int64_t, std::vector<std::uint32_t>> cells;
        const auto cellOf = [&](double value) { return static_cast<std::int64_t>(std::floor(value / limits.gap)); };
        const auto cellKey = [](std::int64_t x, std::int64_t y) { return x * 1000003 + y; };
        for (std::uint32_t end = 0; end < ends; ++end) {
            if (mate[end] == none) { cells[cellKey(cellOf(screenAt(end).x), cellOf(screenAt(end).y))].push_back(end); }
        }
        pairs.clear();
        for (std::uint32_t end = 0; end < ends; ++end) {
            if (mate[end] != none) { continue; }
            const auto& at = screenAt(end);
            for (std::int64_t x = -1; x <= 1; ++x) {
                for (std::int64_t y = -1; y <= 1; ++y) {
                    const auto cell = cells.find(cellKey(cellOf(at.x) + x, cellOf(at.y) + y));
                    if (cell == cells.end()) { continue; }
                    // A dense thing seen small has any number of them.
                    for (const auto other : std::span(cell->second).first(std::min<std::size_t>(cell->second.size(), 24))) {
                        if (other <= end || other / 2 == end / 2) { continue; }
                        const auto apart = detail::distance(at, screenAt(other));
                        const auto bent = turn(end, other);
                        if (apart > limits.gap || bent > .5) { continue; }
                        // The gap itself must go on the way they do.
                        const auto across = detail::heading(at, screenAt(other)), out = leaving(end);
                        if (apart > limits.gap * .25 && across.x * out.x + across.y * out.y < .5) { continue; }
                        pairs.push_back({apart / limits.gap + bent, end, other});
                    }
                }
            }
        }
        std::sort(pairs.begin(), pairs.end());
        for (const auto& pair : pairs) {
            if (mate[pair.a] == none && mate[pair.b] == none) {
                mate[pair.a] = pair.b;
                mate[pair.b] = pair.a;
            }
        }
    }

    // Along each stroke, from a loose end if it has one.
    std::vector<Stroke> found;
    // A point of a stroke as it is drawn, and the piece it is on.
    struct Drawn {
        Screen at;
        osci::Point point;
        std::uint32_t piece;
        // How far to either side its corner may be cut: 0 for an edge's.
        double cut;
    };
    std::vector<Drawn> line, eased;
    std::vector<char> walked(pieces.size(), 0), kept;
    std::vector<Screen> path;
    std::vector<osci::Point> points;
    std::vector<std::uint32_t> along;
    const auto walk = [&](std::uint32_t from) {
        path.clear();
        points.clear();
        along.clear();
        // Each point of the path, and the piece arriving at it.
        double length = 0;
        for (auto end = from; end != none && walked[end / 2] == 0;) {
            walked[end / 2] = 1;
            const auto across = end ^ 1;
            if (path.empty() || detail::distance(path.back(), screenAt(end)) > 1.0e-9) {
                if (!path.empty()) { along.push_back(end); }
                path.push_back(screenAt(end));
                points.push_back(pointAt(end));
            }
            length += detail::distance(screenAt(end), screenAt(across));
            along.push_back(end);
            path.push_back(screenAt(across));
            points.push_back(pointAt(across));
            end = mate[across];
        }
        if (path.size() < 2 || length < limits.shortest * .5) { return; }
        kept.assign(path.size(), 0);
        kept.front() = kept.back() = 1;
        // A closed stroke is drawn from its first point to the one furthest
        // from it and back, so it keeps its shape.
        std::size_t middle = 0;
        double furthest = limits.tolerance;
        for (std::size_t index = 1; index + 1 < path.size() && detail::distance(path.front(), path.back()) <= limits.tolerance; ++index) {
            const auto away = detail::distance(path.front(), path[index]);
            if (away > furthest) {
                furthest = away;
                middle = index;
            }
        }
        if (middle > 0) {
            kept[middle] = 1;
            detail::keepCorners(path, 0, middle, limits.tolerance, kept);
            detail::keepCorners(path, middle, path.size() - 1, limits.tolerance, kept);
        } else {
            detail::keepCorners(path, 0, path.size() - 1, limits.tolerance, kept);
        }
        // `along` has the piece leaving each point but the last.
        line.clear();
        for (std::size_t index = 0; index < path.size(); ++index) {
            if (kept[index] == 0) { continue; }
            const auto after = along[std::min(index, along.size() - 1)], before = along[index > 0 ? index - 1 : 0];
            const auto cutOf = [](const Piece& piece) { return piece.curves ? std::numeric_limits<double>::infinity() : piece.laid ? 6 * DepthBuffer::pixel : 0.0; };
            line.push_back({path[index], points[index], after, std::min(cutOf(pieces[after / 2]), cutOf(pieces[before / 2]))});
        }
        // An outline's corners are cut, twice over (Chaikin 1974), so it curves
        // as the surface it goes round does; a laid line's are, but closer.
        for (int pass = 0; pass < 2 && line.size() > 2; ++pass) {
            const auto between = [](const Drawn& a, const Drawn& b, double share) {
                const auto part = static_cast<float>(share);
                Drawn drawn = share < .5 ? a : b;
                drawn.at = {a.at.x + (b.at.x - a.at.x) * share, a.at.y + (b.at.y - a.at.y) * share, a.at.w + (b.at.w - a.at.w) * share};
                drawn.point = osci::Point(a.point.x + (b.point.x - a.point.x) * part, a.point.y + (b.point.y - a.point.y) * part, a.point.z + (b.point.z - a.point.z) * part);
                drawn.piece = a.piece;
                drawn.cut = std::min(a.cut, b.cut);
                return drawn;
            };
            eased.assign(1, line.front());
            for (std::size_t index = 1; index + 1 < line.size(); ++index) {
                const auto& before = line[index - 1];
                const auto& at = line[index];
                const auto& after = line[index + 1];
                if (!(at.cut > 0)) {
                    eased.push_back(at);
                    continue;
                }
                const auto share = [&at](const Drawn& other) { return std::min(.25, at.cut / std::max(detail::distance(at.at, other.at), 1.0e-9)); };
                eased.push_back(between(before, at, 1 - share(before)));
                eased.push_back(between(at, after, share(after)));
            }
            eased.push_back(line.back());
            std::swap(line, eased);
        }
        Stroke stroke {{}, line.front().at, line.back().at, length};
        double outline = 0, before = 0;
        for (const auto& point : line) {
            const auto& piece = pieces[point.piece / 2];
            outline += piece.curves ? 1 : 0;
            before += piece.curves ? piece.before : 0;
        }
        stroke.worth = Stroke::worthOf(length, outline * 2 <= static_cast<double>(line.size()), outline > 0 ? before / outline : 0);
        for (std::size_t index = 0; index + 1 < line.size(); ++index) {
            const auto first = line[index].piece, last = index + 2 < line.size() ? line[index + 1].piece : along.back();
            stroke.stretches.push_back({line[index].point, line[index + 1].point, first / 2, last / 2, (first & 1) != 0, (last & 1) != 0, stroke.stretches.empty()});
        }
        found.push_back(std::move(stroke));
    };
    for (std::uint32_t end = 0; end < ends; ++end) {
        if (mate[end] == none && walked[end / 2] == 0) { walk(end); }
    }
    for (std::uint32_t end = 0; end < ends; end += 2) {
        if (walked[end / 2] == 0) { walk(end); }
    }

    return found;
}

// Shares the beam's time out: the strokes worth most drawn in full, as many
// as `samples` go round, and the last of them dimmer the further over it all
// is, so none comes or goes at once. Of those worth the same, always the same
// ones, by where on their surface they start. One there isn't time for leaves
// it to the next, but the first is always drawn, and leaves some to others.
inline void shareOut(const std::vector<Stroke*>& strokes, double samples) {
    double needed = 0;
    for (const auto* stroke : strokes) { needed += stroke->samples(); }
    if (needed <= samples) { return; }
    std::vector<std::pair<Stroke*, std::array<float, 3>>> order;
    order.reserve(strokes.size());
    for (auto* stroke : strokes) {
        const auto& from = stroke->stretches.front().from;
        const auto& to = stroke->stretches.back().to;
        const std::array<float, 3> a {from.x, from.y, from.z}, b {to.x, to.y, to.z};
        order.emplace_back(stroke, std::min(a, b));
    }
    std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first->worth != b.first->worth ? a.first->worth > b.first->worth : a.second < b.second; });
    const auto fading = std::min(needed - samples, samples * .3);
    double used = 0;
    for (const auto& [stroke, from] : order) {
        const auto own = stroke->samples();
        const auto left = (samples - used - own) / std::max(fading, 1.0e-9);
        const auto first = stroke == order.front().first;
        stroke->share = first ? 1.0 : std::clamp(left, 0.0, 1.0);
        if (stroke->share > 0) { used += first ? std::min(own, samples * .6) : own; }
    }
}

// What is drawn of the strokes: those shorter than `shortest`, or with no
// share of the beam, left out, and those nearly so dimmer, in an order that
// keeps the jumps between them short.
inline std::vector<Stretch> drawn(std::vector<Stroke> found, double shortest) {
    std::erase_if(found, [&](Stroke& stroke) {
        const auto share = std::min(shortest > 0 ? std::clamp(stroke.length / shortest * 2 - 1, 0.0, 1.0) : 1.0, stroke.share);
        const auto brightness = share * share * (3 - 2 * share);
        for (auto& stretch : stroke.stretches) { stretch.brightness = brightness; }
        return !(brightness > 1.0 / 32);
    });
    // Each next the one starting or ending nearest where the last ended.
    std::vector<Stretch> result;
    std::vector<char> done(found.size(), 0);
    Screen at = found.empty() ? Screen {} : found.front().start;
    for (std::size_t count = 0; count < found.size(); ++count) {
        std::size_t next = 0;
        auto nearest = std::numeric_limits<double>::infinity();
        bool backwards = false;
        for (std::size_t index = 0; index < found.size(); ++index) {
            if (done[index] != 0) { continue; }
            const auto toStart = detail::distance(at, found[index].start), toEnd = detail::distance(at, found[index].end);
            if (std::min(toStart, toEnd) < nearest) {
                nearest = std::min(toStart, toEnd);
                next = index;
                backwards = toEnd < toStart;
            }
        }
        done[next] = 1;
        auto& stroke = found[next];
        if (backwards) {
            std::reverse(stroke.stretches.begin(), stroke.stretches.end());
            for (auto& stretch : stroke.stretches) {
                std::swap(stretch.from, stretch.to);
                std::swap(stretch.first, stretch.last);
                std::swap(stretch.firstReversed, stretch.lastReversed);
                stretch.firstReversed = !stretch.firstReversed;
                stretch.lastReversed = !stretch.lastReversed;
                stretch.starts = false;
            }
            stroke.stretches.front().starts = true;
            std::swap(stroke.start, stroke.end);
        }
        at = stroke.end;
        result.insert(result.end(), stroke.stretches.begin(), stroke.stretches.end());
    }
    return result;
}
}
