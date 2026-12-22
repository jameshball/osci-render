#pragma once

#include "Scene3D.h"
#include <atomic>

namespace motion::scene3d {
// Reads an FBX scene, with no other program: its meshes (skinned and shaped
// as they are animated), where everything is, and its cameras.
// `cancel` stops it; `said` is told how many of its frames are read.
juce::Result readFbx(const juce::File& file, Scene& scene, const std::atomic<bool>* cancel = nullptr, const std::function<void(int, int)>& said = {});
}
