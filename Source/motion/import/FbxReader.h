#pragma once

#include "Scene3D.h"

namespace motion::scene3d {
// Reads an FBX scene, with no other program: its meshes (skinned and shaped
// as they are animated), where everything is, and its cameras.
juce::Result readFbx(const juce::File& file, Scene& scene);
}
