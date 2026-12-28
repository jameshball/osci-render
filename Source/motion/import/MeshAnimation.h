#pragma once

#include "../model/PlainText.h"
#include "Scene3D.h"
#include "../model/AssetKinds.h"
#include "../model/PreparedDrawing.h"
#include "../model/Vec3.h"
#include <JuceHeader.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <numbers>
#include <optional>
#include <tuple>
#include <unordered_map>
#include <vector>

// An animated 3D object as one source: a mesh for each of its frames, which
// may bend (the same faces, moved), be a different mesh each time (smoke, or
// anything cut by another shape) or be still. Any format a scene comes from
// is brought down to this. A file is "OSCIMESH", then a zlib stream of:
//   uint32 the header's length, and a JSON header {"version": 1, "fps": 24,
//   "frames": [0, 1, 1, ...] (which mesh each frame shows, -1 for none),
//   "origin": [x, y, z], "step": the size of one step of a point,
//   "meshes": [{"points": n, "triangles": n, "lines": n}, ...]};
//   then each mesh's points and, unless it says "same" (as the mesh before
//   it), the corners of its triangles, then of its lines.
// Points are whole steps from the origin, 0 to 65535 each way (y up): each
// written as how far it is from the point before it (or of a mesh the same
// as the last, from where it was in that), the low bytes of all of them,
// then the high. Corners are written as how far each is from the last, seven
// bits a byte. All of it is small numbers, which compress well.
namespace motion::meshanimation {
using scene3d::Mesh;
inline constexpr const char* extension = ".oscimesh";
inline constexpr std::array<char, 8> signature {'O', 'S', 'C', 'I', 'M', 'E', 'S', 'H'};
inline constexpr std::size_t maximumPoints = 4000000, maximumTriangles = 4000000, maximumTotal = 400000000;
// Where a surface turns more sharply than this there is an edge to draw.
inline constexpr double sharpAngle = 30;
// Edges that run on for less than this share of the object's size are its
// texture, not its shape, and aren't drawn.
inline constexpr double shortestEdge = .035;

struct Animation {
    double frameRate = 0;
    std::vector<int> frames;
    std::vector<Mesh> meshes;
    // Which meshes have the faces and lines of the one before.
    std::vector<bool> same;
};

inline Vec3 at(const std::array<float, 3>& point) { return {point[0], point[1], point[2]}; }

struct PointHash {
    std::size_t operator()(const std::array<float, 3>& key) const {
        std::uint64_t hash = 0;
        for (const auto value : key) { hash = (hash ^ std::bit_cast<std::uint32_t>(value == 0 ? 0.0f : value)) * 0x9E3779B97F4A7C15ull; hash ^= hash >> 29; }
        return static_cast<std::size_t>(hash);
    }
};
// For each point, the first at the same place: points there are one, however
// many faces list it as their own.
inline std::vector<std::uint32_t> placesOf(const std::vector<std::array<float, 3>>& points) {
    std::unordered_map<std::array<float, 3>, std::uint32_t, PointHash> places;
    places.reserve(points.size());
    std::vector<std::uint32_t> result(points.size());
    for (std::uint32_t index = 0; index < points.size(); ++index) { result[index] = places.try_emplace(points[index], index).first->second; }
    return result;
}

struct SharpEdges {
    std::vector<std::array<std::uint32_t, 2>> edges;
    // How much of the sharp edges' length runs on far enough to be drawn: near
    // 1 for something made, near 0 for something like smoke or rock.
    double kept = 1;
};

// The lines that say what shape a mesh is wherever it is seen from: its open
// edges, and those where it turns by more than `degrees`. Not the ones that
// only divide a flat or gently curved surface, so a model of a million
// triangles draws as cleanly as one of ten, nor those that run on for less
// than `shortest` of its size. Where it curves away from the eye is its
// outline, which depends on the view and is found as it's drawn.
inline SharpEdges sharpEdges(const Mesh& mesh, double degrees, double shortest) {
    const auto placeOf = placesOf(mesh.points);
    struct Side {
        std::uint32_t from, to, face;
        bool operator<(const Side& other) const { return std::tie(from, to, face) < std::tie(other.from, other.to, other.face); }
    };
    std::vector<Side> sides;
    sides.reserve(mesh.triangles.size() * 3);
    for (std::uint32_t face = 0; face < mesh.triangles.size(); ++face) {
        const auto& triangle = mesh.triangles[face];
        const std::array corners {placeOf[triangle[0]], placeOf[triangle[1]], placeOf[triangle[2]]};
        if (corners[0] == corners[1] || corners[1] == corners[2] || corners[2] == corners[0]) { continue; }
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
        // they meet is judged by where each lies, not by their normals.
        auto sharp = end - start == 1;
        if (!sharp) {
            const auto from = at(mesh.points[sides[start].from]);
            const auto along = at(mesh.points[sides[start].to]) - from;
            const auto away = [&](std::uint32_t face) {
                for (const auto corner : mesh.triangles[face]) {
                    const auto place = placeOf[corner];
                    if (place == sides[start].from || place == sides[start].to) { continue; }
                    const auto out = at(mesh.points[place]) - from;
                    return (out - along * (out.dot(along) / std::max(along.dot(along), 1.0e-300))).normalized(1.0e-12);
                }
                return std::optional<Vec3> {};
            };
            const auto one = away(sides[start].face);
            // Between two of its faces it is flat unless they turn; between
            // more (surfaces meeting along an edge), unless some two go
            // straight on and the rest lie on them.
            for (auto other = start + 1; other < end && !sharp; ++other) {
                const auto second = away(sides[other].face);
                sharp = one.has_value() && second.has_value() && -one->dot(*second) < smooth && (end - start == 2 || one->dot(*second) < .9999);
            }
        }
        if (sharp) { edges.push_back({sides[start].from, sides[start].to}); }
        start = end;
    }
    SharpEdges found;
    if (edges.empty() || !(shortest > 0)) {
        found.edges = std::move(edges);
        return found;
    }
    // Edges that go on from one another, within 45 degrees, are one line: how
    // long each is, all together.
    std::array<float, 3> least = mesh.points[edges.front()[0]], most = least;
    for (const auto& point : mesh.points) {
        for (std::size_t axis = 0; axis < 3; ++axis) {
            least[axis] = std::min(least[axis], point[axis]);
            most[axis] = std::max(most[axis], point[axis]);
        }
    }
    const auto size = (at(most) - at(least)).length();
    std::vector<std::pair<std::uint32_t, std::uint32_t>> ends;
    ends.reserve(edges.size() * 2);
    for (std::uint32_t edge = 0; edge < edges.size(); ++edge) {
        ends.emplace_back(edges[edge][0], edge);
        ends.emplace_back(edges[edge][1], edge);
    }
    std::sort(ends.begin(), ends.end());
    std::vector<std::uint32_t> line(edges.size());
    for (std::uint32_t edge = 0; edge < line.size(); ++edge) { line[edge] = edge; }
    const auto root = [&line](std::uint32_t edge) {
        while (line[edge] != edge) { edge = line[edge] = line[line[edge]]; }
        return edge;
    };
    const auto leaving = [&](std::uint32_t place, std::uint32_t edge) {
        const auto other = edges[edge][0] == place ? edges[edge][1] : edges[edge][0];
        return (at(mesh.points[other]) - at(mesh.points[place])).normalized(1.0e-300).value_or(Vec3 {});
    };
    for (std::size_t start = 0; start < ends.size();) {
        auto end = start + 1;
        while (end < ends.size() && ends[end].first == ends[start].first) { ++end; }
        for (auto a = start; a < std::min(end, start + 16); ++a) {
            for (auto b = a + 1; b < std::min(end, start + 16); ++b) {
                if (leaving(ends[a].first, ends[a].second).dot(leaving(ends[b].first, ends[b].second)) < -.707) { line[root(ends[a].second)] = root(ends[b].second); }
            }
        }
        start = end;
    }
    std::vector<double> lengths(edges.size(), 0);
    double all = 0, kept = 0;
    const auto lengthOf = [&](std::uint32_t edge) { return (at(mesh.points[edges[edge][1]]) - at(mesh.points[edges[edge][0]])).length(); };
    for (std::uint32_t edge = 0; edge < edges.size(); ++edge) { lengths[root(edge)] += lengthOf(edge); }
    for (std::uint32_t edge = 0; edge < edges.size(); ++edge) {
        const auto length = lengthOf(edge);
        all += length;
        if (lengths[root(edge)] < size * shortest) { continue; }
        kept += length;
        found.edges.push_back(edges[edge]);
    }
    found.kept = all > 0 ? kept / all : 1;
    return found;
}

namespace detail {
inline std::uint32_t folded(std::int32_t value) { return (static_cast<std::uint32_t>(value) << 1) ^ static_cast<std::uint32_t>(value >> 31); }
inline std::int32_t unfolded(std::uint32_t value) { return static_cast<std::int32_t>(value >> 1) ^ -static_cast<std::int32_t>(value & 1); }
template <std::size_t size>
void writeCorners(juce::OutputStream& stream, const std::vector<std::array<std::uint32_t, size>>& items) {
    std::int32_t last = 0;
    std::vector<char> bytes;
    bytes.reserve(items.size() * size * 2);
    for (const auto& item : items) {
        for (const auto corner : item) {
            auto value = folded(static_cast<std::int32_t>(corner) - last);
            last = static_cast<std::int32_t>(corner);
            for (; value >= 128; value >>= 7) { bytes.push_back(static_cast<char>(value | 128)); }
            bytes.push_back(static_cast<char>(value));
        }
    }
    stream.write(bytes.data(), bytes.size());
}
}

// Its meshes as a file, each to the nearest step: a 65535th of the object's
// largest size, over all its frames. None when it has nothing to draw.
// `said` is told how much of it is written, 0 to 1.
inline juce::MemoryBlock write(const Animation& animation, const std::function<void(double)>& said = {}) {
    std::array<float, 3> least {}, most {};
    bool any = false;
    for (const auto& mesh : animation.meshes) {
        for (const auto& point : mesh.points) {
            for (std::size_t axis = 0; axis < 3; ++axis) {
                least[axis] = any ? std::min(least[axis], point[axis]) : point[axis];
                most[axis] = any ? std::max(most[axis], point[axis]) : point[axis];
            }
            any = true;
        }
    }
    if (!any) { return {}; }
    const auto step = std::max({static_cast<double>(most[0]) - least[0], static_cast<double>(most[1]) - least[1], static_cast<double>(most[2]) - least[2], 1.0e-9}) / 65535;
    auto* header = new juce::DynamicObject();
    const juce::var described(header);
    header->setProperty("version", 1);
    header->setProperty("fps", animation.frameRate);
    juce::Array<juce::var> frames, meshes;
    for (const auto frame : animation.frames) { frames.add(frame); }
    header->setProperty("frames", frames);
    header->setProperty("origin", juce::Array<juce::var> {static_cast<double>(least[0]), static_cast<double>(least[1]), static_cast<double>(least[2])});
    header->setProperty("step", step);
    for (std::size_t index = 0; index < animation.meshes.size(); ++index) {
        const auto& mesh = animation.meshes[index];
        auto* item = new juce::DynamicObject();
        item->setProperty("points", static_cast<juce::int64>(mesh.points.size()));
        item->setProperty("triangles", static_cast<juce::int64>(mesh.triangles.size()));
        item->setProperty("lines", static_cast<juce::int64>(mesh.lines.size()));
        if (animation.same[index]) { item->setProperty("same", true); }
        meshes.add(juce::var(item));
    }
    header->setProperty("meshes", meshes);
    juce::MemoryBlock data(signature.data(), signature.size());
    {
        juce::MemoryOutputStream output(data, true);
        juce::GZIPCompressorOutputStream stream(output, 6, 0);
        const auto text = juce::JSON::toString(described, true, 17);
        stream.writeInt(static_cast<int>(text.getNumBytesAsUTF8()));
        stream.write(text.toRawUTF8(), text.getNumBytesAsUTF8());
        std::vector<std::array<std::int32_t, 3>> last, now;
        std::vector<char> low, high;
        for (std::size_t index = 0; index < animation.meshes.size(); ++index) {
            if (said) { said(static_cast<double>(index) / static_cast<double>(animation.meshes.size())); }
            const auto& mesh = animation.meshes[index];
            now.resize(mesh.points.size());
            low.clear();
            high.clear();
            for (std::size_t axis = 0; axis < 3; ++axis) {
                std::int32_t before = 0;
                for (std::size_t point = 0; point < mesh.points.size(); ++point) {
                    now[point][axis] = static_cast<std::int32_t>(std::clamp(std::llround((static_cast<double>(mesh.points[point][axis]) - least[axis]) / step), 0ll, 65535ll));
                    const auto change = detail::folded(static_cast<std::int16_t>(now[point][axis] - (animation.same[index] ? last[point][axis] : before)));
                    before = now[point][axis];
                    low.push_back(static_cast<char>(change & 255));
                    high.push_back(static_cast<char>((change >> 8) & 255));
                }
            }
            stream.write(low.data(), low.size());
            stream.write(high.data(), high.size());
            if (!animation.same[index]) {
                detail::writeCorners(stream, mesh.triangles);
                detail::writeCorners(stream, mesh.lines);
            }
            std::swap(last, now);
        }
    }
    return data;
}

// Reads a file's header, then hands over each of its meshes in turn.
inline juce::Result read(const juce::MemoryBlock& data, Animation& animation) {
    const auto invalid = [] { return juce::Result::fail("This 3D object is damaged or incomplete."); };
    if (data.getSize() <= signature.size() || std::memcmp(data.getData(), signature.data(), signature.size()) != 0) { return juce::Result::fail("This isn't a 3D object osci-motion can read."); }
    juce::MemoryInputStream packed(static_cast<const char*>(data.getData()) + signature.size(), data.getSize() - signature.size(), false);
    juce::GZIPDecompressorInputStream unpacked(&packed, false, juce::GZIPDecompressorInputStream::zlibFormat);
    juce::BufferedInputStream stream(&unpacked, 1 << 18, false);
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
    if (!fill(text.data(), text.size()) || juce::JSON::parse(plainText(text.data(), text.size()), header).failed()) { return invalid(); }
    if (static_cast<int>(header["version"]) != 1) { return juce::Result::fail("This 3D object was made by a newer osci-motion."); }
    const auto* frames = header["frames"].getArray();
    const auto* meshes = header["meshes"].getArray();
    const auto* origin = header["origin"].getArray();
    const auto step = static_cast<double>(header["step"]);
    animation.frameRate = static_cast<double>(header["fps"]);
    if (frames == nullptr || meshes == nullptr || origin == nullptr || origin->size() != 3 || frames->isEmpty() || static_cast<std::size_t>(frames->size()) > maximumSourceFrames || meshes->size() > frames->size()
        || !std::isfinite(step) || step <= 0 || !std::isfinite(animation.frameRate) || animation.frameRate <= 0 || animation.frameRate > 1000) { return invalid(); }
    std::array<double, 3> least {};
    for (int axis = 0; axis < 3; ++axis) {
        least[static_cast<std::size_t>(axis)] = static_cast<double>((*origin)[axis]);
        if (!std::isfinite(least[static_cast<std::size_t>(axis)])) { return invalid(); }
    }
    for (const auto& frame : *frames) {
        const auto mesh = static_cast<int>(frame);
        if (mesh < -1 || mesh >= meshes->size()) { return invalid(); }
        animation.frames.push_back(mesh);
    }
    std::size_t total = 0;
    std::vector<std::array<std::int32_t, 3>> last, now;
    std::vector<std::uint8_t> bytes;
    for (const auto& described : *meshes) {
        const auto counted = [&](const char* name, std::size_t most) {
            const auto count = static_cast<juce::int64>(described[name]);
            return count >= 0 && static_cast<std::uint64_t>(count) <= most ? std::optional(static_cast<std::size_t>(count)) : std::nullopt;
        };
        const auto points = counted("points", maximumPoints), triangles = counted("triangles", maximumTriangles), lines = counted("lines", maximumTriangles);
        const auto same = static_cast<bool>(described["same"]);
        if (!points.has_value() || !triangles.has_value() || !lines.has_value() || (same && (animation.meshes.empty() || animation.meshes.back().points.size() != *points))) { return invalid(); }
        total += *points + *triangles + *lines;
        if (total > maximumTotal) { return juce::Result::fail("This 3D object is too large to open."); }
        bytes.resize(*points * 6);
        if (!fill(bytes.data(), bytes.size())) { return invalid(); }
        Mesh mesh;
        mesh.points.resize(*points);
        now.resize(*points);
        for (std::size_t axis = 0; axis < 3; ++axis) {
            std::int32_t before = 0;
            for (std::size_t point = 0; point < *points; ++point) {
                const auto from = axis * *points + point;
                const auto change = detail::unfolded(static_cast<std::uint32_t>(bytes[from]) | (static_cast<std::uint32_t>(bytes[from + *points * 3]) << 8));
                before = ((same ? last[point][axis] : before) + change) & 65535;
                now[point][axis] = before;
                mesh.points[point][axis] = static_cast<float>(least[axis] + before * step);
            }
        }
        std::swap(last, now);
        if (same) {
            mesh.triangles = animation.meshes.back().triangles;
            mesh.lines = animation.meshes.back().lines;
        } else {
            const auto corners = [&](auto& items, std::size_t count) {
                items.resize(count);
                std::int32_t before = 0;
                for (auto& item : items) {
                    for (auto& corner : item) {
                        std::uint32_t value = 0;
                        for (int shift = 0;; shift += 7) {
                            std::uint8_t byte = 0;
                            if (shift > 28 || stream.read(&byte, 1) != 1) { return false; }
                            value |= static_cast<std::uint32_t>(byte & 127) << shift;
                            if (byte < 128) { break; }
                        }
                        before = static_cast<std::int32_t>(static_cast<std::uint32_t>(before) + static_cast<std::uint32_t>(detail::unfolded(value)));
                        if (before < 0 || static_cast<std::size_t>(before) >= mesh.points.size()) { return false; }
                        corner = static_cast<std::uint32_t>(before);
                    }
                }
                return true;
            };
            if (!corners(mesh.triangles, *triangles) || !corners(mesh.lines, *lines)) { return invalid(); }
        }
        animation.meshes.push_back(std::move(mesh));
        animation.same.push_back(same);
    }
    return juce::Result::ok();
}

// Something grown or simulated (smoke, rock, cloth) rather than made: it
// turns sharply all over, and hardly any of those turns run on into an edge.
// Of what is made, nearly all do.
inline constexpr double roughAngle = 50;
inline bool isRough(const Mesh& mesh) { return !mesh.triangles.empty() && sharpEdges(mesh, roughAngle, shortestEdge).kept < .5; }
// The edges there are to draw of a mesh: of a rough one, its few long ridges
// rather than the thousands of turns it is all made of.
inline std::vector<std::array<std::uint32_t, 2>> edgesOf(const Mesh& mesh) {
    return isRough(mesh) ? sharpEdges(mesh, roughAngle, shortestEdge * 3).edges : sharpEdges(mesh, sharpAngle, shortestEdge).edges;
}

inline osci::Point pointOf(const std::array<float, 3>& at) { return {at[0], at[1], at[2]}; }

// A mesh as it is drawn: its sharp edges and loose lines, and every face to
// hide what is behind them, take light and have patterns laid on.
inline std::shared_ptr<const PreparedDrawing> drawingOf(const Mesh& mesh) {
    std::vector<std::unique_ptr<osci::Shape>> shapes;
    const auto add = [&](const std::array<std::uint32_t, 2>& line) { shapes.push_back(std::make_unique<osci::Line>(pointOf(mesh.points[line[0]]), pointOf(mesh.points[line[1]]))); };
    for (const auto& edge : edgesOf(mesh)) { add(edge); }
    for (const auto& line : mesh.lines) { add(line); }
    auto drawing = std::make_shared<PreparedDrawing>(std::move(shapes));
    if (!mesh.triangles.empty()) {
        PreparedDrawing::Mesh faces;
        faces.vertices.reserve(mesh.points.size());
        for (const auto& point : mesh.points) { faces.vertices.push_back(pointOf(point)); }
        faces.triangles = mesh.triangles;
        drawing->setFaces(std::move(faces));
    }
    return drawing;
}
}
