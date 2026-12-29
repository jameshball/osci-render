#pragma once

#include "Scene3D.h"
#include <atomic>

namespace motion::scene3d {
// Reads a GLB or glTF scene, with no other program: its meshes (skinned and
// shaped as they are animated), where everything is, and its cameras.
// `cancel` stops it; `said` is told how many of its frames are read.
juce::Result readGltf(const juce::File& file, Scene& scene, const std::atomic<bool>* cancel = nullptr, const std::function<void(int, int)>& said = {});
// Whether a GLB or glTF file uses something only Blender can read, such as
// Draco's compression. Looks at no more than its description.
bool gltfNeedsBlender(const juce::File& file);
}
