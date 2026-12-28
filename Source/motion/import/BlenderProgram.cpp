#include "BlenderProgram.h"
#include "../model/PlainText.h"

#include <condition_variable>
#include <mutex>
#include <thread>

namespace motion::blender {
namespace {
#if JUCE_WINDOWS
constexpr const char* programName = "blender.exe";
#elif JUCE_MAC
constexpr const char* programName = "Blender";
#else
constexpr const char* programName = "blender";
#endif

// Folders named for their version ("Blender 5.2"), the newest first.
void newestFirst(juce::Array<juce::File>& folders) {
    std::sort(folders.begin(), folders.end(), [](const juce::File& a, const juce::File& b) { return a.getFileName().compareNatural(b.getFileName()) > 0; });
}

juce::Array<juce::File> usualPlaces() {
    juce::Array<juce::File> places;
    const auto home = juce::File::getSpecialLocation(juce::File::userHomeDirectory);
    const auto within = [&places](const juce::File& folder, const juce::String& named) {
        auto found = folder.findChildFiles(juce::File::findDirectories, false, named);
        newestFirst(found);
        places.addArray(found);
    };
#if JUCE_WINDOWS
    for (const auto* variable : {"ProgramFiles", "ProgramW6432"}) {
        const auto folder = juce::SystemStats::getEnvironmentVariable(variable, {});
        if (folder.isEmpty()) { continue; }
        within(juce::File(folder).getChildFile("Blender Foundation"), "Blender*");
        places.add(juce::File(folder).getChildFile("Steam/steamapps/common/Blender"));
    }
    const auto steam = juce::SystemStats::getEnvironmentVariable("ProgramFiles(x86)", {});
    if (steam.isNotEmpty()) { places.add(juce::File(steam).getChildFile("Steam/steamapps/common/Blender")); }
    // Whatever opens .blend files: where a copy unpacked anywhere says it is.
    const auto kind = juce::WindowsRegistry::getValue("HKEY_CLASSES_ROOT\\.blend\\");
    const auto command = juce::WindowsRegistry::getValue("HKEY_CLASSES_ROOT\\" + (kind.isNotEmpty() ? kind : juce::String("blendfile")) + "\\shell\\open\\command\\");
    const auto opener = juce::StringArray::fromTokens(command, " ", "\"")[0].unquoted();
    if (juce::File::isAbsolutePath(opener)) { places.add(juce::File(opener).getParentDirectory()); }
    juce::ignoreUnused(home);
#elif JUCE_MAC
    for (const auto& folder : {juce::File("/Applications"), home.getChildFile("Applications")}) {
        places.add(folder.getChildFile("Blender.app"));
        within(folder, "Blender*");
    }
    places.add(home.getChildFile("Library/Application Support/Steam/steamapps/common/Blender/Blender.app"));
#else
    for (const auto& folder : juce::StringArray::fromTokens(juce::SystemStats::getEnvironmentVariable("PATH", {}), ":", {})) {
        if (juce::File::isAbsolutePath(folder)) { places.add(juce::File(folder)); }
    }
    for (const auto* folder : {"/usr/bin", "/usr/local/bin", "/snap/bin"}) { places.add(juce::File(folder)); }
    for (const auto& folder : {home, home.getChildFile("Downloads"), home.getChildFile("Applications"), juce::File("/opt")}) { within(folder, "blender*"); }
    places.add(home.getChildFile(".steam/steam/steamapps/common/Blender"));
#endif
    return places;
}

const char* script() { return BinaryData::scene_py; }
}

std::optional<juce::File> programIn(const juce::File& picked) {
    for (const auto& candidate : {picked, picked.getChildFile(programName), picked.getChildFile("Contents/MacOS/Blender")}) {
        if (candidate.existsAsFile() && candidate.getFileName().equalsIgnoreCase(programName)) { return candidate; }
    }
    return std::nullopt;
}

std::optional<juce::File> find(const juce::File& chosen) {
    if (chosen != juce::File()) {
        if (const auto program = programIn(chosen)) { return program; }
    }
    for (const auto& place : usualPlaces()) {
        if (const auto program = programIn(place)) { return program; }
    }
    return std::nullopt;
}

juce::Result convert(const juce::File& program, const juce::File& file, const juce::File& scene, const std::atomic<bool>& cancel, const std::function<void(int, int)>& said) {
    const juce::TemporaryFile code(".py");
    if (!code.getFile().replaceWithText(juce::String::fromUTF8(script()))) { return juce::Result::fail("Couldn't write to the temporary folder. Check there is free disk space."); }
    juce::ChildProcess process;
    if (!process.start({program.getFullPathName(), "-b", "--factory-startup", "--disable-autoexec", "-P", code.getFile().getFullPathName(), "--", file.getFullPathName(), scene.getFullPathName()}, juce::ChildProcess::wantStdOut)) {
        return juce::Result::fail("Couldn't start Blender (" + program.getFullPathName() + ").");
    }
    // Reading what it says waits for it to say something: stopping it is
    // another thread's work.
    std::mutex mutex;
    std::condition_variable ended;
    bool done = false;
    std::thread watcher([&] {
        std::unique_lock lock(mutex);
        while (!ended.wait_for(lock, std::chrono::milliseconds(100), [&] { return done; })) {
            if (cancel.load()) {
                process.kill();
                return;
            }
        }
    });
    if (said) { said(0, 0); }
    bool finished = false;
    juce::String failure;
    std::string line;
    const auto heard = [&](const juce::String& words) {
        if (words.startsWith("OSCI PROGRESS ")) {
            const auto numbers = juce::StringArray::fromTokens(words.substring(14), " ", {});
            if (said && numbers.size() == 2) { said(numbers[0].getIntValue(), numbers[1].getIntValue()); }
        } else if (words.startsWith("OSCI DONE")) {
            finished = true;
        } else if (words.startsWith("OSCI FAILED")) {
            failure = words.substring(12).trim();
        }
    };
    // A letter at a time: more are waited for until there are that many.
    for (char letter = 0; process.readProcessOutput(&letter, 1) == 1;) {
        if (letter != '\n' && letter != '\r') {
            // Nothing it says to us is long.
            if (line.size() < 4096) { line.push_back(letter); }
            continue;
        }
        heard(plainText(line.data(), line.size()));
        line.clear();
    }
    // Done talking, it is done: waited for, so the system lets go of it.
    process.waitForProcessToFinish(5000);
    {
        const std::lock_guard lock(mutex);
        done = true;
    }
    ended.notify_one();
    watcher.join();
    // What it was still writing, should it have been stopped.
    juce::File(scene.getFullPathName() + ".unfinished").deleteFile();
    if (cancel.load()) {
        scene.deleteFile();
        return juce::Result::fail("Import cancelled.");
    }
    if (finished && scene.existsAsFile()) { return juce::Result::ok(); }
    scene.deleteFile();
    return juce::Result::fail(failure.isNotEmpty() ? "Blender couldn't open " + file.getFileName() + ": " + failure
        : "Blender stopped while opening " + file.getFileName() + ". Check it opens in Blender itself, and that Blender is 4.2 or newer.");
}
}
