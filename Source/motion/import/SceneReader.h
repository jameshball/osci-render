#pragma once

#include "BlenderProgram.h"
#include "FbxReader.h"
#include "GltfReader.h"
#include "SceneFile.h"
#include "StlReader.h"
#include <array>

// The files a whole 3D scene can come from.
namespace motion::scene3d {
inline constexpr std::array<const char*, 12> sceneExtensions {".fbx", ".osciscene", ".blend", ".abc", ".glb", ".gltf", ".usd", ".usda", ".usdc", ".usdz", ".ply", ".stl"};
inline bool isScene(const juce::File& file) {
    return std::any_of(sceneExtensions.begin(), sceneExtensions.end(), [&](const char* extension) { return file.hasFileExtension(extension); });
}
inline bool needsBlender(const juce::File& file) {
    if (file.hasFileExtension(".glb;.gltf")) { return gltfNeedsBlender(file); }
    return isScene(file) && !file.hasFileExtension(".fbx;.stl") && !file.hasFileExtension(sceneFileExtension);
}
inline juce::String sceneWildcard() {
    juce::StringArray patterns;
    for (const auto* extension : sceneExtensions) { patterns.add("*" + juce::String(extension)); }
    return patterns.joinIntoString(";");
}

// Reads a scene that needs no other program to.
inline juce::Result readAlone(const juce::File& file, Scene& scene, const std::atomic<bool>* cancel = nullptr, const std::function<void(int, int)>& said = {}) {
    if (file.hasFileExtension(".fbx")) { return readFbx(file, scene, cancel, said); }
    if (file.hasFileExtension(".glb;.gltf")) { return readGltf(file, scene, cancel, said); }
    if (file.hasFileExtension(".stl")) { return readStl(file, scene); }
    return SceneFile::read(file, scene);
}

// Reads a scene, by way of `blender` when it takes one, `converted` holding
// what it made of it: that must outlive the scene.
inline juce::Result read(const juce::File& file, const std::optional<juce::File>& blender, const juce::File& converted, Scene& scene, const std::atomic<bool>& cancel, const std::function<void(int, int)>& said) {
    if (!file.existsAsFile()) { return juce::Result::fail("There is no file at " + file.getFullPathName() + "."); }
    if (!needsBlender(file)) { return readAlone(file, scene, &cancel, said); }
    if (!blender.has_value()) { return juce::Result::fail("This file needs Blender, which isn't on this computer."); }
    const auto made = blender::convert(*blender, file, converted, cancel, said);
    return made.failed() ? made : SceneFile::read(converted, scene);
}
}
