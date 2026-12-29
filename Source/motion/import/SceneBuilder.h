#pragma once

#include "Scene3D.h"
#include "../model/Document.h"
#include <atomic>
#include <set>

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
    SceneObjectLink link;
};
struct BuiltCut {
    double start = 0, duration = 0;
    std::size_t camera = 0;
};
struct BuiltScene {
    juce::String name;
    // The file it is from, and how it was placed.
    juce::String file;
    juce::int64 modified = 0;
    std::optional<SceneFrame> frame;
    double frameRate = 24, duration = 0;
    // A model with no animation, which shows for as long as there's room.
    bool still = false;
    std::vector<BuiltObject> objects;
    std::vector<BuiltCamera> cameras;
    std::vector<BuiltCut> cuts;
    // Objects left out, to say so: ones only there to cut the others to the
    // camera's view, and ones too detailed to keep. And those of whose copies
    // there were too many to bring them all.
    juce::StringArray leftOut, tooLarge, limited;
};

// Works a scene out, placed `as` it was before when it is brought in again.
// Slow for a large one: away from the message thread.
juce::Result build(const Scene& scene, const juce::String& name, BuiltScene& built, const std::atomic<bool>* cancel = nullptr, std::atomic<double>* progress = nullptr, const std::optional<SceneFrame>& as = std::nullopt);

// Adds it to a project from `time`: a group of a track for each object, the
// cameras, and their cuts where no other is. Returns the group.
Id addTo(Project& project, const BuiltScene& built, double time, const std::function<Id()>& newId);

// What bringing a scene in again did, to say so.
struct Updated {
    // Objects new to it, those it no longer has (left as they were), and
    // those whose motion was changed by hand (which keep it).
    juce::StringArray added, missing, kept;
    // Whether its cuts changed, but ones changed by hand here were kept.
    bool keptCuts = false;
};
// Brings a group's scene up to date with its file: each object's meshes and
// how it moves, by its name in the file. What has been done to it here (its
// look, lights on it, effects, and motion changed by hand) stays. Sources
// used `elsewhere`, in other compositions, stay as they are there.
Updated update(Project& project, Id group, const BuiltScene& built, const std::function<Id()>& newId, const std::set<Id>& elsewhere = {});
}
