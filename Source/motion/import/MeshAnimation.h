#pragma once

#include "../model/AssetKinds.h"
#include "../model/PreparedDrawing.h"
#include "../model/Vec3.h"
#include <JuceHeader.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <numbers>
#include <optional>
#include <unordered_map>
#include <vector>

// An animated 3D object as one source: a mesh for each of its frames, which
// may bend (the same faces, moved), be a different mesh each time (smoke, or
// anything cut by another shape) or be still. Any format a scene comes from
// is brought down to this. A file is
//   "OSCIMESH", then a zlib stream of: uint32 the header's length, a JSON
//   header {"version": 1, "fps": 24, "frames": [0, 1, 1, ...] (which mesh
//   each frame shows, or -1 for none), "meshes": [{"points", "triangles"}]},
//   then each mesh's float32 x, y, z of its points (y up, facing +z) and the
//   three uint32 corners of its triangles. A mesh without "triangles" has
//   those of the mesh before it.
namespace motion::meshanimation {
inline constexpr const char* extension = ".oscimesh";
inline constexpr std::array<char, 8> signature {'O', 'S', 'C', 'I', 'M', 'E', 'S', 'H'};
inline constexpr std::size_t maximumPoints = 1000000, maximumTriangles = 2000000, maximumBytes = std::size_t {2048} * 1024 * 1024;
// Where a surface turns more sharply than this there is an edge to draw.
inline constexpr double sharpAngle = 30;

struct Mesh {
    std::vector<Vec3> points;
    std::vector<std::array<std::uint32_t, 3>> triangles;
};

struct Animation {
    double frameRate = 0;
    std::vector<int> frames;
    std::vector<Mesh> meshes;
};

// The lines that say what shape a mesh is wherever it is seen from: its open
// edges, and those where it turns by more than `degrees`. Not the ones that
// only divide a flat or gently curved surface, so a model of a million
// triangles draws as cleanly as one of ten. Where it curves away from the eye
// is its outline, which depends on the view and is found as it's drawn.
inline std::vector<std::array<std::uint32_t, 2>> sharpEdges(const Mesh& mesh, double degrees) {
    // Points at one place are one, however many faces list it as their own.
    struct Hash {
        std::size_t operator()(const std::array<std::int64_t, 3>& key) const {
            auto hash = static_cast<std::uint64_t>(key[0]) * 0x9E3779B97F4A7C15ull;
            hash = (hash ^ (hash >> 29) ^ static_cast<std::uint64_t>(key[1])) * 0xBF58476D1CE4E5B9ull;
            hash = (hash ^ (hash >> 32) ^ static_cast<std::uint64_t>(key[2])) * 0x94D049BB133111EBull;
            return static_cast<std::size_t>(hash ^ (hash >> 31));
        }
    };
    std::unordered_map<std::array<std::int64_t, 3>, std::uint32_t, Hash> places;
    places.reserve(mesh.points.size());
    std::vector<std::uint32_t> placeOf(mesh.points.size());
    for (std::uint32_t index = 0; index < mesh.points.size(); ++index) {
        const auto& point = mesh.points[index];
        placeOf[index] = places.try_emplace({std::llround(point.x * 1.0e5), std::llround(point.y * 1.0e5), std::llround(point.z * 1.0e5)}, index).first->second;
    }
    struct Side {
        std::uint32_t from, to, face;
        bool operator<(const Side& other) const { return std::tie(from, to, face) < std::tie(other.from, other.to, other.face); }
    };
    std::vector<Side> sides;
    std::vector<Vec3> normals(mesh.triangles.size());
    sides.reserve(mesh.triangles.size() * 3);
    for (std::uint32_t face = 0; face < mesh.triangles.size(); ++face) {
        const auto& triangle = mesh.triangles[face];
        const std::array corners {placeOf[triangle[0]], placeOf[triangle[1]], placeOf[triangle[2]]};
        const auto normal = (mesh.points[corners[1]] - mesh.points[corners[0]]).cross(mesh.points[corners[2]] - mesh.points[corners[0]]).normalized(1.0e-300);
        if (!normal.has_value() || corners[0] == corners[1] || corners[1] == corners[2] || corners[2] == corners[0]) { continue; }
        normals[face] = *normal;
        for (std::size_t corner = 0; corner < 3; ++corner) {
            const auto a = corners[corner], b = corners[(corner + 1) % 3];
            sides.push_back({std::min(a, b), std::max(a, b), face});
        }
    }
    std::sort(sides.begin(), sides.end());
    const auto smooth = std::cos(degrees * std::numbers::pi / 180);
    std::vector<std::array<std::uint32_t, 2>> edges;
    for (std::size_t start = 0; start < sides.size();) {
        auto end = start + 1;
        while (end < sides.size() && sides[end].from == sides[start].from && sides[end].to == sides[start].to) { ++end; }
        // Faces either side may be wound against each other, so how sharply
        // they meet is judged by where each lies, not by their normals alone.
        auto sharp = end - start != 2;
        if (!sharp) {
            const auto along = mesh.points[sides[start].to] - mesh.points[sides[start].from];
            const auto away = [&](std::uint32_t face) {
                for (const auto corner : mesh.triangles[face]) {
                    const auto place = placeOf[corner];
                    if (place == sides[start].from || place == sides[start].to) { continue; }
                    const auto out = mesh.points[place] - mesh.points[sides[start].from];
                    return (out - along * (out.dot(along) / along.dot(along))).normalized(1.0e-300);
                }
                return std::optional<Vec3> {};
            };
            const auto one = away(sides[start].face), other = away(sides[start + 1].face);
            sharp = one.has_value() && other.has_value() && -one->dot(*other) < smooth;
        }
        if (sharp) { edges.push_back({sides[start].from, sides[start].to}); }
        start = end;
    }
    return edges;
}

inline juce::Result read(const juce::MemoryBlock& data, Animation& animation) {
    const auto invalid = [] { return juce::Result::fail("This animated model is damaged or incomplete."); };
    if (data.getSize() <= signature.size() || std::memcmp(data.getData(), signature.data(), signature.size()) != 0) { return juce::Result::fail("This isn't an animated model osci-motion can read."); }
    juce::MemoryInputStream packed(static_cast<const char*>(data.getData()) + signature.size(), data.getSize() - signature.size(), false);
    juce::GZIPDecompressorInputStream stream(&packed, false, juce::GZIPDecompressorInputStream::zlibFormat);
    const auto fill = [&stream](void* destination, std::size_t bytes) {
        auto* at = static_cast<char*>(destination);
        while (bytes > 0) {
            const auto count = stream.read(at, static_cast<int>(std::min<std::size_t>(bytes, 1 << 20)));
            if (count <= 0) { return false; }
            at += count;
            bytes -= static_cast<std::size_t>(count);
        }
        return true;
    };
    std::uint32_t headerBytes = 0;
    if (!fill(&headerBytes, 4) || headerBytes == 0 || headerBytes > 16 * 1024 * 1024) { return invalid(); }
    std::string text(headerBytes, '\0');
    juce::var header;
    if (!fill(text.data(), text.size()) || juce::JSON::parse(juce::String::fromUTF8(text.data(), static_cast<int>(text.size())), header).failed()) { return invalid(); }
    const auto* frames = header["frames"].getArray();
    const auto* meshes = header["meshes"].getArray();
    if (static_cast<int>(header["version"]) != 1) { return juce::Result::fail("This animated model was made for a newer osci-motion."); }
    animation.frameRate = static_cast<double>(header["fps"]);
    if (frames == nullptr || meshes == nullptr || frames->isEmpty() || !std::isfinite(animation.frameRate) || animation.frameRate <= 0) { return invalid(); }
    for (const auto& frame : *frames) {
        const auto mesh = static_cast<int>(frame);
        if (mesh < -1 || mesh >= meshes->size()) { return invalid(); }
        animation.frames.push_back(mesh);
    }
    std::size_t total = 0;
    for (const auto& described : *meshes) {
        const auto points = static_cast<juce::int64>(described["points"]), triangles = static_cast<juce::int64>(described["triangles"]);
        const auto same = !described.hasProperty("triangles");
        if (points < 0 || triangles < 0 || points > static_cast<juce::int64>(maximumPoints) || triangles > static_cast<juce::int64>(maximumTriangles) || (same && animation.meshes.empty())) { return invalid(); }
        total += static_cast<std::size_t>(points) * 12 + static_cast<std::size_t>(triangles) * 12;
        if (total > maximumBytes) { return juce::Result::fail("This animated model is too large. Shorten it or simplify its meshes."); }
        Mesh mesh;
        std::vector<float> values(static_cast<std::size_t>(points) * 3);
        if (!fill(values.data(), values.size() * sizeof(float))) { return invalid(); }
        if (!std::all_of(values.begin(), values.end(), [](float value) { return std::isfinite(value); })) { return invalid(); }
        mesh.points.reserve(static_cast<std::size_t>(points));
        for (std::size_t index = 0; index < values.size(); index += 3) { mesh.points.push_back({values[index], values[index + 1], values[index + 2]}); }
        if (same) {
            mesh.triangles = animation.meshes.back().triangles;
        } else {
            mesh.triangles.resize(static_cast<std::size_t>(triangles));
            if (!fill(mesh.triangles.data(), mesh.triangles.size() * sizeof(mesh.triangles[0]))) { return invalid(); }
        }
        for (const auto& triangle : mesh.triangles) {
            if (std::any_of(triangle.begin(), triangle.end(), [&](std::uint32_t corner) { return corner >= mesh.points.size(); })) { return invalid(); }
        }
        animation.meshes.push_back(std::move(mesh));
    }
    return juce::Result::ok();
}

inline osci::Point pointOf(const Vec3& at) { return {static_cast<float>(at.x), static_cast<float>(at.y), static_cast<float>(at.z)}; }

// A mesh as it is drawn: its sharp edges as lines, and every face to hide
// what is behind them, take light and have patterns laid on.
inline std::shared_ptr<const PreparedDrawing> drawingOf(const Mesh& mesh, double degrees) {
    std::vector<std::unique_ptr<osci::Shape>> lines;
    for (const auto& [from, to] : sharpEdges(mesh, degrees)) { lines.push_back(std::make_unique<osci::Line>(pointOf(mesh.points[from]), pointOf(mesh.points[to]))); }
    auto drawing = std::make_shared<PreparedDrawing>(std::move(lines));
    PreparedDrawing::Mesh faces;
    faces.vertices.reserve(mesh.points.size());
    for (const auto& point : mesh.points) { faces.vertices.push_back(pointOf(point)); }
    faces.triangles = mesh.triangles;
    drawing->setFaces(std::move(faces));
    return drawing;
}
}
