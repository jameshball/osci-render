#pragma once

#include <JuceHeader.h>

namespace osci {

inline bool isJucewrightAutomationLaunch() {
#if (DEBUG || OSCI_PROFILING) && JUCE_MODULE_AVAILABLE_jucewright
    return juce::JUCEApplicationBase::isStandaloneApp()
        && juce::SystemStats::getEnvironmentVariable("JUCEWRIGHT_AUTOMATION", {}).isNotEmpty();
#else
    return false;
#endif
}

// Under UI automation, file dialogs are JUCE's own browser inside the app window,
// so tests can drive them and nothing opens over whatever else is on screen.
// Otherwise it's the usual native dialog.
inline std::unique_ptr<juce::FileChooser> makeFileChooser(const juce::String& title, const juce::File& initialFileOrDirectory, const juce::String& filePatterns, juce::Component* parent) {
    const bool automation = isJucewrightAutomationLaunch();
    return std::make_unique<juce::FileChooser>(title, initialFileOrDirectory, filePatterns, !automation, false, automation ? parent : nullptr);
}

} // namespace osci
