#pragma once

#include "PreparedDrawing.h"
#include <clipper2/clipper.h>
#include <algorithm>
#include <vector>

namespace motion::fill {
namespace detail {
// A region (an outline and its holes, none crossing) as trapezoids, two
// triangles each: cut at every vertex's height, each slab is filled between
// the edges crossing it, taken in pairs from the left. A trapezoid grows up
// through the slabs for as long as the same two edges bound it, so a big
// outline with many holes isn't cut again at every one of their corners.
inline void slabs(const std::vector<const Clipper2Lib::PathD*>& rings, PreparedDrawing::Mesh& mesh) {
    struct Edge {
        double x0, y0, x1, y1;
        // Where it crosses the middle of the current slab.
        double x = 0.0;
        // While this is a left edge: the edge on the right of the trapezoid
        // open beside it, where that began, and the last slab it was paired in.
        const Edge* right = nullptr;
        double bottom = 0.0;
        std::size_t paired = 0;
    };
    std::vector<Edge> edges;
    std::vector<double> heights;
    for (const auto* ring : rings) {
        for (std::size_t index = 0; index < ring->size(); ++index) {
            const auto& a = (*ring)[index];
            const auto& b = (*ring)[(index + 1) % ring->size()];
            heights.push_back(a.y);
            if (a.y == b.y) { continue; }
            edges.push_back(a.y < b.y ? Edge {a.x, a.y, b.x, b.y} : Edge {b.x, b.y, a.x, a.y});
        }
    }
    std::sort(heights.begin(), heights.end());
    heights.erase(std::unique(heights.begin(), heights.end()), heights.end());
    std::sort(edges.begin(), edges.end(), [](const auto& a, const auto& b) { return a.y0 < b.y0; });
    const auto xAt = [](const Edge& edge, double y) { return edge.x0 + (edge.x1 - edge.x0) * (y - edge.y0) / (edge.y1 - edge.y0); };
    const auto vertex = [&](double x, double y) {
        mesh.vertices.emplace_back(static_cast<float>(x), static_cast<float>(y), 0.0f);
        return static_cast<std::uint32_t>(mesh.vertices.size() - 1);
    };
    const auto close = [&](Edge& left, double top) {
        const auto& right = *left.right;
        const auto bottom = left.bottom;
        const auto leftLow = xAt(left, bottom), rightLow = xAt(right, bottom), rightHigh = xAt(right, top), leftHigh = xAt(left, top);
        const auto a = vertex(leftLow, bottom), b = vertex(rightLow, bottom), c = vertex(rightHigh, top), d = vertex(leftHigh, top);
        if (rightLow > leftLow) { mesh.triangles.push_back({a, b, c}); }
        if (rightHigh > leftHigh) { mesh.triangles.push_back({a, c, d}); }
        left.right = nullptr;
    };
    // The edges crossing the slab, left to right. They never cross each
    // other, so from one slab to the next only new edges move.
    std::vector<Edge*> active;
    std::vector<Edge*> lefts, previousLefts;
    std::size_t next = 0;
    for (std::size_t slab = 0; slab + 1 < heights.size(); ++slab) {
        const auto low = heights[slab], high = heights[slab + 1];
        const auto stamp = slab + 1;
        const auto before = active.size();
        while (next < edges.size() && edges[next].y0 <= low) { active.push_back(&edges[next++]); }
        const auto added = active.size() - before;
        std::erase_if(active, [low](const Edge* edge) { return edge->y1 <= low; });
        for (auto* edge : active) { edge->x = xAt(*edge, 0.5 * (low + high)); }
        // Many new edges at once (corners on one height) are sorted afresh.
        if (added > 16) { std::sort(active.begin(), active.end(), [](const Edge* a, const Edge* b) { return a->x < b->x; }); }
        for (std::size_t index = 1; index < active.size(); ++index) {
            auto* edge = active[index];
            auto place = index;
            while (place > 0 && active[place - 1]->x > edge->x) {
                active[place] = active[place - 1];
                --place;
            }
            active[place] = edge;
        }
        lefts.clear();
        for (std::size_t pair = 0; pair + 1 < active.size(); pair += 2) {
            auto* left = active[pair];
            const auto* right = active[pair + 1];
            if (left->right != right) {
                if (left->right != nullptr) { close(*left, low); }
                left->right = right;
                left->bottom = low;
            }
            left->paired = stamp;
            lefts.push_back(left);
        }
        // Edges that were on the left of a trapezoid and aren't now: it ends here.
        for (auto* edge : previousLefts) {
            if (edge->paired != stamp && edge->right != nullptr) { close(*edge, low); }
        }
        std::swap(lefts, previousLefts);
    }
    for (auto* edge : previousLefts) {
        if (edge->right != nullptr) { close(*edge, heights.back()); }
    }
}

// Whether a hole lies inside an outline. They never cross, so one of the
// hole's points answers, unless it sits on the outline; then the next does,
// and with every corner on it (a hole touching its outline at each corner)
// the middle of an edge.
inline bool encloses(const Clipper2Lib::PathD& outline, const Clipper2Lib::PathD& hole) {
    const auto answer = [&outline](const Clipper2Lib::PointD& point) {
        return Clipper2Lib::PointInPolygon(point, outline);
    };
    for (const auto& point : hole) {
        const auto where = answer(point);
        if (where != Clipper2Lib::PointInPolygonResult::IsOn) { return where == Clipper2Lib::PointInPolygonResult::IsInside; }
    }
    for (std::size_t index = 0; index < hole.size(); ++index) {
        const auto& a = hole[index];
        const auto& b = hole[(index + 1) % hole.size()];
        const auto where = answer(Clipper2Lib::PointD((a.x + b.x) * 0.5, (a.y + b.y) * 0.5));
        if (where != Clipper2Lib::PointInPolygonResult::IsOn) { return where == Clipper2Lib::PointInPolygonResult::IsInside; }
    }
    // Wholly on it: the outline it was cut from.
    return true;
}

// The union's outlines, each with the holes directly inside it, filled one
// at a time. Clipper's own tree finds the same owners by testing each hole
// against the outlines around it point by point, which takes minutes when
// thousands of holes are cut in one huge outline (a traced circuit board).
// Here an outline whose bounds alone enclose a hole owns it untested, and
// otherwise the smaller outlines around it are tried first: an island in a
// hole is smaller than the outline that hole is cut in.
inline void regions(const Clipper2Lib::PathsD& rings, PreparedDrawing::Mesh& mesh) {
    struct Outline { const Clipper2Lib::PathD* ring; Clipper2Lib::RectD bounds; double area; std::vector<const Clipper2Lib::PathD*> holes; };
    std::vector<Outline> outlines;
    std::vector<std::pair<const Clipper2Lib::PathD*, Clipper2Lib::RectD>> holes;
    for (const auto& ring : rings) {
        const auto area = Clipper2Lib::Area(ring);
        if (area > 0) {
            outlines.push_back({&ring, Clipper2Lib::GetBounds(ring), area, {}});
        } else if (area < 0) {
            holes.emplace_back(&ring, Clipper2Lib::GetBounds(ring));
        }
    }
    std::sort(outlines.begin(), outlines.end(), [](const auto& a, const auto& b) { return a.area < b.area; });
    std::vector<std::size_t> around;
    for (const auto& [hole, bounds] : holes) {
        around.clear();
        for (std::size_t index = 0; index < outlines.size(); ++index) {
            if (outlines[index].bounds.Contains(bounds)) { around.push_back(index); }
        }
        if (around.empty()) { continue; }
        // A hole always lies in some outline, so the last needs no test.
        auto owner = around.back();
        for (std::size_t candidate = 0; candidate + 1 < around.size(); ++candidate) {
            if (encloses(*outlines[around[candidate]].ring, *hole)) {
                owner = around[candidate];
                break;
            }
        }
        outlines[owner].holes.push_back(hole);
    }
    std::vector<const Clipper2Lib::PathD*> region;
    for (const auto& outline : outlines) {
        region.assign(1, outline.ring);
        region.insert(region.end(), outline.holes.begin(), outline.holes.end());
        slabs(region, mesh);
    }
}
}

// The area a flat drawing's closed outlines enclose (non-zero, as SVG and
// text fill), as triangles: what it hides behind it. Open strokes enclose
// nothing.
inline PreparedDrawing::Mesh of(const PreparedDrawing& drawing) {
    PreparedDrawing::Mesh mesh;
    mesh.planar = true;
    Clipper2Lib::PathsD outlines;
    Clipper2Lib::PathD current;
    osci::Point first, last;
    const auto nearby = [](const osci::Point& a, const osci::Point& b) { return std::abs(a.x - b.x) < 1.0e-4f && std::abs(a.y - b.y) < 1.0e-4f; };
    const auto finish = [&] {
        // Closed, with an area: back where it began.
        if (current.size() >= 4 && nearby(first, last)) {
            current.pop_back();
            outlines.push_back(std::move(current));
        }
        current.clear();
    };
    for (std::size_t index = 0; index < drawing.shapeCount(); ++index) {
        auto* shape = drawing.shape(index);
        if (shape == nullptr || !(shape->length() > 0)) { continue; }
        const auto start = shape->nextVector(0);
        if (current.empty() || !nearby(start, last)) {
            finish();
            first = start;
            current.push_back({start.x, start.y});
        }
        const auto steps = dynamic_cast<osci::Line*>(shape) != nullptr ? 1 : 12;
        for (int step = 1; step <= steps; ++step) {
            const auto point = shape->nextVector(static_cast<float>(step) / steps);
            current.push_back({point.x, point.y});
        }
        last = shape->nextVector(1);
    }
    finish();
    if (outlines.empty()) { return mesh; }
    // One region at a time: an outline with its holes, from the union.
    Clipper2Lib::ClipperD clipper(5);
    clipper.AddSubject(outlines);
    Clipper2Lib::PathsD rings;
    if (!clipper.Execute(Clipper2Lib::ClipType::Union, Clipper2Lib::FillRule::NonZero, rings)) { return mesh; }
    detail::regions(rings, mesh);
    return mesh;
}
}
