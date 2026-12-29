#pragma once

#include "Scene3D.h"

namespace motion::scene3d {
// Reads an STL model, as text or not: one still object, named for its file.
juce::Result readStl(const juce::File& file, Scene& scene);
}
