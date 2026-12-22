#include "MeshSimplifier.h"

#include "MeshAnimation.h"
#include "third_party/meshoptimizer/meshoptimizer.h"

namespace motion::scene3d {
void weld(Poses& poses) {
    if (poses.empty()) { return; }
    auto& first = poses.front();
    auto places = meshanimation::placesOf(first.points);
    // Points that only touch in the first pose stay apart.
    for (std::size_t pose = 1; pose < poses.size(); pose = std::max(pose + 1, pose + (poses.size() - 1) / 12)) {
        const auto& points = poses[pose].points;
        for (std::uint32_t point = 0; point < places.size(); ++point) {
            if (points[point] != points[places[point]]) { places[point] = point; }
        }
    }
    for (auto& triangle : first.triangles) {
        for (auto& corner : triangle) { corner = places[corner]; }
    }
    std::erase_if(first.triangles, [](const auto& triangle) { return triangle[0] == triangle[1] || triangle[1] == triangle[2] || triangle[2] == triangle[0]; });
    for (auto& line : first.lines) {
        for (auto& end : line) { end = places[end]; }
    }
    std::erase_if(first.lines, [](const auto& line) { return line[0] == line[1]; });
}

void smooth(Mesh& mesh, int passes) {
    // Each point's neighbours, and those on an open edge, which stay.
    std::vector<std::array<std::uint32_t, 2>> sides;
    sides.reserve(mesh.triangles.size() * 6);
    for (const auto& triangle : mesh.triangles) {
        for (std::size_t corner = 0; corner < 3; ++corner) {
            const auto a = triangle[corner], b = triangle[(corner + 1) % 3];
            sides.push_back({a, b});
            sides.push_back({b, a});
        }
    }
    std::sort(sides.begin(), sides.end());
    std::vector<std::uint32_t> starts(mesh.points.size() + 1, 0), around;
    std::vector<char> held(mesh.points.size(), 0);
    around.reserve(sides.size() / 2);
    std::size_t at = 0;
    for (std::uint32_t point = 0; point < mesh.points.size(); ++point) {
        starts[point] = static_cast<std::uint32_t>(around.size());
        while (at < sides.size() && sides[at][0] == point) {
            auto end = at + 1;
            while (end < sides.size() && sides[end] == sides[at]) { ++end; }
            if (end - at == 1) { held[point] = 1; }
            around.push_back(sides[at][1]);
            at = end;
        }
    }
    starts.back() = static_cast<std::uint32_t>(around.size());
    // In towards its neighbours, then out again a little further (Taubin
    // 1995), so it is smoothed but doesn't shrink.
    auto next = mesh.points;
    for (int pass = 0; pass < passes * 2; ++pass) {
        const auto by = pass % 2 == 0 ? .6f : -.62f;
        for (std::size_t point = 0; point < mesh.points.size(); ++point) {
            const auto from = starts[point], to = starts[point + 1];
            if (from == to || held[point] != 0) { continue; }
            for (std::size_t axis = 0; axis < 3; ++axis) {
                float middle = 0;
                for (auto index = from; index < to; ++index) { middle += mesh.points[around[index]][axis]; }
                next[point][axis] = mesh.points[point][axis] + (middle / static_cast<float>(to - from) - mesh.points[point][axis]) * by;
            }
        }
        std::swap(mesh.points, next);
    }
}

void simplify(Poses& poses, double error, std::size_t mostTriangles) {
    if (poses.empty()) { return; }
    auto& first = poses.front();
    // Small meshes have nothing worth saving.
    constexpr std::size_t small = 600;
    if (first.triangles.size() > small && error > 0) {
        // A surface that moves is simplified where it is flat in every pose:
        // its places in a few of them, spread over the animation, count as
        // much as its place in the first.
        const auto others = std::min<std::size_t>(poses.size() - 1, 8);
        std::vector<float> attributes(first.points.size() * others * 3);
        for (std::size_t other = 0; other < others; ++other) {
            const auto& pose = poses[1 + other * (poses.size() - 1) / others];
            for (std::size_t point = 0; point < pose.points.size(); ++point) {
                for (std::size_t axis = 0; axis < 3; ++axis) { attributes[point * others * 3 + other * 3 + axis] = pose.points[point][axis]; }
            }
        }
        const std::vector<float> weights(others * 3, 1.0f);
        auto* indices = first.triangles.front().data();
        // Its loose lines' ends stay where they are.
        std::vector<unsigned char> held;
        if (!first.lines.empty()) {
            held.assign(first.points.size(), 0);
            for (const auto& line : first.lines) { held[line[0]] = held[line[1]] = 1; }
        }
        auto allowed = error;
        for (int attempt = 0; attempt < 8; ++attempt, allowed *= 2) {
            std::vector<std::array<std::uint32_t, 3>> made(first.triangles.size());
            const auto count = meshopt_simplifyWithAttributes(made.front().data(), indices, first.triangles.size() * 3, first.points.front().data(), first.points.size(), sizeof(first.points.front()),
                others > 0 ? attributes.data() : nullptr, others * 3 * sizeof(float), weights.data(), others * 3, held.empty() ? nullptr : held.data(), 0, static_cast<float>(allowed), meshopt_SimplifyErrorAbsolute, nullptr);
            made.resize(count / 3);
            first.triangles = std::move(made);
            indices = first.triangles.empty() ? nullptr : first.triangles.front().data();
            if (first.triangles.size() <= mostTriangles) { break; }
        }
    }
    constexpr auto unused = std::numeric_limits<std::uint32_t>::max();
    std::vector<std::uint32_t> order(first.points.size(), unused), from;
    const auto use = [&](std::uint32_t& corner) {
        if (order[corner] == unused) {
            order[corner] = static_cast<std::uint32_t>(from.size());
            from.push_back(corner);
        }
        corner = order[corner];
    };
    for (auto& triangle : first.triangles) { std::for_each(triangle.begin(), triangle.end(), use); }
    for (auto& line : first.lines) { std::for_each(line.begin(), line.end(), use); }
    for (auto& pose : poses) {
        std::vector<std::array<float, 3>> points;
        points.reserve(from.size());
        for (const auto point : from) { points.push_back(pose.points[point]); }
        pose.points = std::move(points);
        if (&pose != &first) {
            pose.triangles = first.triangles;
            pose.lines = first.lines;
        }
    }
}
}

#include "third_party/meshoptimizer/allocator.cpp"
#include "third_party/meshoptimizer/simplifier.cpp"
