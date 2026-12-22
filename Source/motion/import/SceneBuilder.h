#pragma once

#include "Scene3D.h"
#include "../model/Document.h"
#include <atomic>

// A 3D scene as what it is in a project: a clip for each object, moved by
// keys, and cameras with their cuts.
namespace motion::scene3d {
struct BuiltObject {
    std::shared_ptr<Asset> asset;
    // When it shows, in seconds from the scene's start.
    double start = 0, duration = 0;
    PropertyMap properties;
};
struct BuiltCamera {
    std::string name;
    PropertyMap properties;
};
struct BuiltCut {
    double start = 0, duration = 0;
    std::size_t camera = 0;
};
struct BuiltScene {
    juce::String name;
    double frameRate = 24, duration = 0;
    std::vector<BuiltObject> objects;
    std::vector<BuiltCamera> cameras;
    std::vector<BuiltCut> cuts;
    // Objects left out, and why, to say so.
    juce::StringArray leftOut;
};

// Works a scene out. Slow for a large one: away from the message thread.
juce::Result build(const Scene& scene, const juce::String& name, BuiltScene& built, const std::atomic<bool>* cancel = nullptr, std::atomic<double>* progress = nullptr);

// Adds it to a project from `time`: a group of a track for each object, the
// cameras, and their cuts where no other is. Returns the group.
Id addTo(Project& project, const BuiltScene& built, double time, const std::function<Id()>& newId);
}
