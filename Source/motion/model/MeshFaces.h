#pragma once

#include "PreparedDrawing.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <set>
#include <span>
#include <tuple>
#include <vector>

namespace motion::mesh {
// One face of a mesh, its corners in order, as triangles: `add` gets each. A
// fan from its first corner where that covers it, as it does any face that
// bulges all the way round; one with a notch is cut corner by corner.
template <typename Add>
void splitFace(std::span<const std::uint32_t> corners, const std::vector<osci::Point>& vertices, const Add& add) {
    const auto fan = [&] { for (std::size_t corner = 2; corner < corners.size(); ++corner) { add(corners[0], corners[corner - 1], corners[corner]); } };
    // More than this would take too long to cut.
    constexpr std::size_t mostCorners = 4096;
    if (corners.size() < 4 || corners.size() > mostCorners) { return fan(); }
    // Flat, seen from the side it faces most.
    std::array<double, 3> facing {};
    for (std::size_t corner = 0; corner < corners.size(); ++corner) {
        const auto& a = vertices[corners[corner]];
        const auto& b = vertices[corners[(corner + 1) % corners.size()]];
        facing[0] += (static_cast<double>(a.y) - b.y) * (static_cast<double>(a.z) + b.z);
        facing[1] += (static_cast<double>(a.z) - b.z) * (static_cast<double>(a.x) + b.x);
        facing[2] += (static_cast<double>(a.x) - b.x) * (static_cast<double>(a.y) + b.y);
    }
    const auto size = std::hypot(facing[0], facing[1], facing[2]);
    const auto axis = static_cast<std::size_t>(std::max_element(facing.begin(), facing.end(), [](double a, double b) { return std::abs(a) < std::abs(b); }) - facing.begin());
    std::vector<std::array<double, 2>> flat;
    flat.reserve(corners.size());
    for (const auto corner : corners) {
        const std::array<double, 3> place {vertices[corner].x, vertices[corner].y, vertices[corner].z};
        std::array<double, 2> seen {place[(axis + 1) % 3], place[(axis + 2) % 3]};
        if (facing[axis] < 0) { std::swap(seen[0], seen[1]); }
        flat.push_back(seen);
    }
    // Twice a triangle's area: less than nothing if it turns the wrong way.
    const auto area = [&](std::size_t a, std::size_t b, std::size_t c) { return (flat[b][0] - flat[a][0]) * (flat[c][1] - flat[a][1]) - (flat[b][1] - flat[a][1]) * (flat[c][0] - flat[a][0]); };
    const auto none = size * 1.0e-6;
    auto covers = true;
    for (std::size_t corner = 2; corner < corners.size() && covers; ++corner) { covers = area(0, corner - 1, corner) >= -none; }
    if (covers) { return fan(); }
    std::vector<std::size_t> left(corners.size());
    for (std::size_t corner = 0; corner < left.size(); ++corner) { left[corner] = corner; }
    std::size_t at = 0, tried = 0;
    while (left.size() > 3 && tried < left.size()) {
        const auto count = left.size();
        const auto a = left[(at + count - 1) % count], b = left[at % count], c = left[(at + 1) % count];
        // A corner can go if it sticks out and nothing else is in it. Corners
        // at the same places as its own are where a hole is joined on.
        const auto inIt = [&](std::size_t other) { return flat[other] != flat[a] && flat[other] != flat[b] && flat[other] != flat[c] && area(a, b, other) >= 0 && area(b, c, other) >= 0 && area(c, a, other) >= 0; };
        const auto straight = std::abs(area(a, b, c)) <= none;
        if (!straight && (area(a, b, c) < 0 || std::any_of(left.begin(), left.end(), inIt))) {
            at = (at + 1) % count;
            ++tried;
            continue;
        }
        if (!straight) { add(corners[a], corners[b], corners[c]); }
        left.erase(left.begin() + static_cast<std::ptrdiff_t>(at % count));
        at %= left.size();
        tried = 0;
    }
    // Three are left, or more of one that crosses itself.
    for (std::size_t corner = 2; corner < left.size(); ++corner) { add(corners[left[0]], corners[left[corner - 1]], corners[left[corner]]); }
}

// The faces a wireframe's lines enclose, for meshes known only by their lines
// (OBJ line elements, parts split from a mesh). Its triangles are faces, and so
// are its four-sided loops with neither diagonal an edge: a cube's six squares.
// A quad whose diagonal is a line is two of its triangles instead.
inline PreparedDrawing::Mesh facesOfLines(const std::vector<std::unique_ptr<osci::Shape>>& shapes) {
    std::vector<osci::Point> points;
    std::map<std::tuple<long long, long long, long long>, int> indices;
    const auto index = [&](const osci::Point& point) {
        const auto key = std::make_tuple(std::llround(point.x * 1.0e4), std::llround(point.y * 1.0e4), std::llround(point.z * 1.0e4));
        const auto found = indices.find(key);
        if (found != indices.end()) { return found->second; }
        points.push_back(point);
        return indices[key] = static_cast<int>(points.size()) - 1;
    };
    std::set<std::pair<int, int>> edges;
    for (const auto& shape : shapes) {
        if (shape == nullptr || dynamic_cast<const osci::Line*>(shape.get()) == nullptr || !(shape->length() > 0)) { continue; }
        const auto a = index(shape->nextVector(0)), b = index(shape->nextVector(1));
        if (a != b) { edges.insert({std::min(a, b), std::max(a, b)}); }
    }
    PreparedDrawing::Mesh faces;
    // Meshes are lines from vertex to vertex; anything else has no faces.
    if (edges.size() < 3 || edges.size() > 200000) { return faces; }
    faces.vertices = points;
    const auto triangle = [&](int a, int b, int c) { faces.triangles.push_back({static_cast<std::uint32_t>(a), static_cast<std::uint32_t>(b), static_cast<std::uint32_t>(c)}); };
    std::vector<std::vector<int>> neighbours(points.size());
    for (const auto& [a, b] : edges) {
        neighbours[static_cast<std::size_t>(a)].push_back(b);
        neighbours[static_cast<std::size_t>(b)].push_back(a);
    }
    for (auto& list : neighbours) { std::sort(list.begin(), list.end()); }
    const auto joined = [&](int a, int b) { return edges.contains({std::min(a, b), std::max(a, b)}); };
    // Triangles: each found once, from its smallest vertex.
    for (const auto& [a, b] : edges) {
        for (const auto c : neighbours[static_cast<std::size_t>(b)]) {
            if (c > b && joined(a, c)) { triangle(a, b, c); }
        }
    }
    // Quads a-b-c-d: a and c share neighbours b and d, with no diagonal.
    std::set<std::array<int, 4>> quads;
    for (std::size_t corner = 0; corner < neighbours.size(); ++corner) {
        const auto& around = neighbours[corner];
        // A dense vertex is not a quad mesh's; skip what would be costly.
        if (around.size() > 64) { continue; }
        for (std::size_t i = 0; i < around.size(); ++i) {
            for (std::size_t j = i + 1; j < around.size(); ++j) {
                const auto a = around[i], c = around[j];
                if (joined(a, c)) { continue; }
                for (const auto d : neighbours[static_cast<std::size_t>(a)]) {
                    const auto b = static_cast<int>(corner);
                    if (d == b || !joined(d, c) || joined(b, d)) { continue; }
                    std::array<int, 4> key {a, b, c, d};
                    std::sort(key.begin(), key.end());
                    if (!quads.insert(key).second) { continue; }
                    triangle(a, b, c);
                    triangle(a, c, d);
                }
            }
        }
    }
    return faces;
}
}
