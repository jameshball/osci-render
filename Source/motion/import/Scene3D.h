#pragma once

#include <JuceHeader.h>
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

// An animated 3D scene as any format's reader gives it: y up, in the file's
// own units. What it becomes in a project is worked out once, for all of
// them (see SceneBuilder.h).
namespace motion::scene3d {
struct Mesh {
    std::vector<std::array<float, 3>> points;
    std::vector<std::array<std::uint32_t, 3>> triangles;
    // Edges no face has.
    std::vector<std::array<std::uint32_t, 2>> lines;
    bool empty() const { return triangles.empty() && lines.empty(); }
};

// Where something is: a 3x4 matrix, row by row.
struct Place {
    std::array<double, 12> m {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    bool operator==(const Place&) const = default;
};

struct Object {
    juce::String name;
    // Its material's colour (linear), or white.
    std::array<float, 3> colour {1, 1, 1};
    // Where it is and which of its meshes shows (-1: none) on each frame, or
    // one of each for all of them.
    std::vector<Place> places;
    std::vector<int> shown;
    std::size_t meshCount = 0;
    // Reads one of its meshes, in its own space. May be asked for several at
    // once.
    std::function<juce::Result(std::size_t, Mesh&)> mesh;
};

struct Camera {
    juce::String name;
    std::vector<Place> places;
    // Degrees across the longer side of its picture, on each frame or one for
    // all of them; 0 for a camera without perspective, and then how wide what
    // it sees is.
    std::vector<double> fieldOfView, width;
};

struct Cut {
    int frame = 0, camera = 0;
};

struct Scene {
    double frameRate = 24;
    int frames = 1;
    std::vector<Object> objects;
    std::vector<Camera> cameras;
    // Which camera is seen from when, in order; with none, `camera` is.
    std::vector<Cut> cuts;
    int camera = -1;
    // Objects that scatter more copies than could be brought.
    juce::StringArray limited;
};
}
