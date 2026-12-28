#pragma once

#include "SoundInput.h"

// What another app plays, or everything playing but osci-motion, as an input to
// listen to: macOS 14.2 and later (AppSound_mac.mm), and Windows from 20348
// (AppSound_windows.cpp). Nothing is changed for whoever else hears it: no
// output, its rate or its volume.
namespace motion::soundinput::apps {
// How an app's sound is known by its id, and everything's.
inline const juce::String appPrefix = "app|", everything = "everything|";
inline bool isOne(const juce::String& id) { return id.startsWith(appPrefix) || id == everything; }

// Whether this computer can.
bool available();
// The apps playing something now, by name; everything is not among them.
std::vector<Device> playing();
std::unique_ptr<Stream> open(const juce::String& id, Receive receive);
void showPermissionSettings();
}
