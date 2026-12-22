#pragma once

#include "BlenderProgram.h"
#include "FbxReader.h"
#include "SceneFile.h"
#include <array>

// The files a whole 3D scene can come from.
namespace motion::scene3d {
inline constexpr std::array<const char*, 11> sceneExtensions {".fbx", ".osciscene", ".blend", ".abc", ".glb", ".gltf", ".usd", ".usda", ".usdc", ".usdz", ".ply"};
inline bool isScene(const juce::File& file) {
    return std::any_of(sceneExtensions.begin(), sceneExtensions.end(), [&](const char* extension) { return file.hasFileExtension(extension); });
}
inline bool needsBlender(const juce::File& file) { return isScene(file) && !file.hasFileExtension(".fbx") && !file.hasFileExtension(sceneFileExtension); }
inline juce::String sceneWildcard() {
    juce::StringArray patterns;
    for (const auto* extension : sceneExtensions) { patterns.add("*" + juce::String(extension)); }
    return patterns.joinIntoString(";");
}

// Reads a scene, by way of `blender` when it takes one, `converted` holding
// what it made of it: that must outlive the scene.
inline juce::Result read(const juce::File& file, const std::optional<juce::File>& blender, const juce::File& converted, Scene& scene, const std::atomic<bool>& cancel, const std::function<void(int, int)>& said) {
    if (!file.existsAsFile()) { return juce::Result::fail("There is no file at " + file.getFullPathName() + "."); }
    if (file.hasFileExtension(".fbx")) { return readFbx(file, scene, &cancel, said); }
    if (file.hasFileExtension(sceneFileExtension)) { return SceneFile::read(file, scene); }
    if (!blender.has_value()) { return juce::Result::fail("This file needs Blender, which isn't on this computer."); }
    const auto made = blender::convert(*blender, file, converted, cancel, said);
    return made.failed() ? made : SceneFile::read(converted, scene);
}
}
