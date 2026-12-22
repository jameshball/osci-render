#pragma once

#include "HiddenLineDepth.h"
#include <osci_render_core/osci_render_core.h>
#include <algorithm>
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

// The pieces as strokes, in an order that keeps the jumps between them short.
inline std::vector<Stretch> simplify(std::span<const Piece> pieces, const Limits& limits) {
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
                    for (const auto other : cell->second) {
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
    struct Stroke {
        std::vector<Stretch> stretches;
        Screen start, end;
    };
    std::vector<Stroke> found;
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
            const auto far = end ^ 1;
            if (path.empty() || detail::distance(path.back(), screenAt(end)) > 1.0e-9) {
                if (!path.empty()) { along.push_back(end); }
                path.push_back(screenAt(end));
                points.push_back(pointAt(end));
            }
            length += detail::distance(screenAt(end), screenAt(far));
            along.push_back(end);
            path.push_back(screenAt(far));
            points.push_back(pointAt(far));
            end = mate[far];
        }
        const auto share = limits.shortest > 0 ? std::clamp(length / (limits.shortest * .5) - 1, 0.0, 1.0) : 1.0;
        const auto brightness = share * share * (3 - 2 * share);
        if (path.size() < 2 || !(brightness > 1.0 / 32)) { return; }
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
        Stroke stroke {{}, path.front(), path.back()};
        std::size_t previous = 0;
        for (std::size_t index = 1; index < path.size(); ++index) {
            if (kept[index] == 0) { continue; }
            const auto first = along[previous], last = along[index - 1];
            stroke.stretches.push_back({points[previous], points[index], first / 2, last / 2, (first & 1) != 0, (last & 1) != 0, stroke.stretches.empty(), brightness});
            previous = index;
        }
        found.push_back(std::move(stroke));
    };
    for (std::uint32_t end = 0; end < ends; ++end) {
        if (mate[end] == none && walked[end / 2] == 0) { walk(end); }
    }
    for (std::uint32_t end = 0; end < ends; end += 2) {
        if (walked[end / 2] == 0) { walk(end); }
    }

    // Each next the one starting or ending nearest where the last ended.
    std::vector<Stretch> result;
    std::vector<char> drawn(found.size(), 0);
    Screen at = found.empty() ? Screen {} : found.front().start;
    for (std::size_t count = 0; count < found.size(); ++count) {
        std::size_t next = 0;
        auto nearest = std::numeric_limits<double>::infinity();
        bool backwards = false;
        for (std::size_t index = 0; index < found.size(); ++index) {
            if (drawn[index] != 0) { continue; }
            const auto toStart = detail::distance(at, found[index].start), toEnd = detail::distance(at, found[index].end);
            if (std::min(toStart, toEnd) < nearest) {
                nearest = std::min(toStart, toEnd);
                next = index;
                backwards = toEnd < toStart;
            }
        }
        drawn[next] = 1;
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
