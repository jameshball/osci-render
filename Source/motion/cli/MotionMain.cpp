#include <JuceHeader.h>
#include "MotionCli.h"

#if JUCE_WINDOWS
#include <windows.h>
#include <cstdio>
#include <io.h>
#endif

// The app's entry point. With a command (osci-motion render ...) it runs that
// and ends, before there is a window, an audio device or settings; otherwise
// it is the app, as JUCE starts it.

juce::JUCEApplicationBase* juce_CreateApplication();

#if JUCE_WINDOWS
namespace {
// Windows gives a windowed app no console of its own. Output already going
// somewhere (a pipe, a file, osci-motion.com's) is left alone.
void useParentConsole() {
    if (AttachConsole(ATTACH_PARENT_PROCESS) == 0) { return; }
    FILE* ignored = nullptr;
    if (_fileno(stdout) < 0) { freopen_s(&ignored, "CONOUT$", "w", stdout); }
    if (_fileno(stderr) < 0) { freopen_s(&ignored, "CONOUT$", "w", stderr); }
}
}

int __stdcall WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    const juce::ArgumentList arguments("osci-motion", juce::JUCEApplicationBase::getCommandLineParameterArray());
    if (motion::cli::isCommand(arguments)) {
        useParentConsole();
        return motion::cli::run(arguments);
    }
    juce::JUCEApplicationBase::createInstance = &juce_CreateApplication;
    return juce::JUCEApplicationBase::main();
}
#else
int main(int argc, char* argv[]) {
    const juce::ArgumentList arguments(argc, argv);
    if (motion::cli::isCommand(arguments)) { return motion::cli::run(arguments); }
    juce::JUCEApplicationBase::createInstance = &juce_CreateApplication;
    return juce::JUCEApplicationBase::main(argc, const_cast<const char**>(argv));
}
#endif
