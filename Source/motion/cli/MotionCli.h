#pragma once

#include <JuceHeader.h>

// osci-motion's commands: projects drawn offline without opening the app.
namespace motion::cli {
// Whether the app was started with a command, rather than to be used (with
// nothing, or with files to open).
bool isCommand(const juce::ArgumentList& arguments);
// Runs it. What the process should return.
int run(const juce::ArgumentList& arguments);
}
