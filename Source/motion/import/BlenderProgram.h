#pragma once

#include <JuceHeader.h>
#include <atomic>
#include <functional>
#include <optional>

// The Blender on this computer, which opens the 3D files osci-motion doesn't
// read itself. It runs unseen, with no settings, add-ons or scripts but ours.
namespace motion::blender {
// Where it is: where it was last found or chosen, or else wherever it is
// usually put, the newest of them.
std::optional<juce::File> find(const juce::File& chosen);
// The program in what someone picked: itself, or the app or folder it is in.
std::optional<juce::File> programIn(const juce::File& picked);

// Opens a file in it and writes it to `scene` as a scene file (see
// SceneFile). `said(frame, frames)` is told how far it is; 0 frames while it
// is still starting. Blocks: away from the message thread.
juce::Result convert(const juce::File& program, const juce::File& file, const juce::File& scene, const std::atomic<bool>& cancel, const std::function<void(int, int)>& said);
}
