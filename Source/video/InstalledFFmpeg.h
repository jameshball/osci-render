#pragma once

#include <JuceHeader.h>
#include <osci_render_core/osci_render_core.h>
#include <optional>

// An FFmpeg already on this computer, to use where the app hasn't downloaded
// its own. One that is too old, was built without what the app needs or can't
// reach its files is no use, so each is made to do a little of everything
// first; which one works is remembered, and so are those that don't.
namespace osci::video::installed {
namespace detail {
inline const juce::Identifier chosenKey {"installedFFmpeg"}, refusedKey {"unusableFFmpegs"};

// The program at a path, until it is updated.
inline juce::String nameOf(const juce::File& program) { return program.getFullPathName() + "|" + juce::String(program.getLastModificationTime().toMilliseconds()); }

inline juce::Array<juce::File> places() {
#if JUCE_WINDOWS
    const juce::String program("ffmpeg.exe"), separator(";");
    const auto from = [](const char* variable, const char* inside) { return juce::SystemStats::getEnvironmentVariable(variable, "C:") + inside; };
    const juce::StringArray usual {from("LOCALAPPDATA", "\\Microsoft\\WinGet\\Links"), from("ProgramData", "\\chocolatey\\bin"), from("USERPROFILE", "\\scoop\\shims"), from("ProgramFiles", "\\ffmpeg\\bin"), from("SystemDrive", "\\ffmpeg\\bin")};
#else
    // An app opened from the Dock isn't told where a terminal looks.
    const juce::String program("ffmpeg"), separator(":");
    const juce::StringArray usual {"/opt/homebrew/bin", "/usr/local/bin", "/opt/local/bin", "/usr/bin"};
#endif
    auto folders = juce::StringArray::fromTokens(juce::SystemStats::getEnvironmentVariable("PATH", {}), separator, "\"");
    folders.addArray(usual);
    juce::Array<juce::File> found;
    for (const auto& folder : folders) {
        const auto path = folder.unquoted().trim();
        if (!juce::File::isAbsolutePath(path)) { continue; }
        const auto file = juce::File(path).getChildFile(program);
        if (file.existsAsFile()) { found.addIfNotAlreadyThere(file.getLinkedTarget()); }
    }
    return found;
}

// Whether a command does what it should; none if it was still at it after a
// while, as it may be on a busy computer.
inline std::optional<bool> runs(const juce::StringArray& command, int patienceMs) {
    osci::Subprocess process;
    if (!process.start(command, osci::Subprocess::Output::discard)) { return false; }
    if (!process.wait(patienceMs)) { return std::nullopt; }
    return process.exitedCleanly();
}

// As new as the one the app downloads (6.0). Builds between releases have no
// version, but every one says which libavcodec is in it.
inline bool isNewEnough(const juce::String& said) {
    constexpr int leastCodecs = 60;
    return said.fromFirstOccurrenceOf("libavcodec", false, false).trimStart().getIntValue() >= leastCodecs;
}

// Whether it makes a little video and sound of each kind the app does, in a
// folder the app writes to, and reads one back. None if there was no telling:
// it took too long, or there was nowhere to write.
inline std::optional<bool> works(const juce::File& program, int patienceMs = 15000) {
    const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("ffmpeg check " + juce::Uuid().toString());
    if (folder.createDirectory().failed()) { return std::nullopt; }
    const juce::ScopeGuard tidy {[&folder] { folder.deleteRecursively(); }};
    const auto at = [&folder](const char* name) { return folder.getChildFile(name).getFullPathName(); };
    // Two frames and as much sound: 128 by 128, and 3200 samples of two channels.
    const juce::MemoryBlock picture(128 * 128 * 4 * 2, true), sound(3200 * 2 * sizeof(float), true);
    if (!folder.getChildFile("picture").replaceWithData(picture.getData(), picture.getSize()) || !folder.getChildFile("sound").replaceWithData(sound.getData(), sound.getSize())) { return std::nullopt; }
    juce::StringArray make {program.getFullPathName(), "-nostdin", "-hide_banner", "-loglevel", "error", "-y", "-f", "rawvideo", "-pix_fmt", "rgba", "-s", "128x128", "-r", "30", "-i", at("picture"), "-f", "f32le", "-ar", "48000", "-ac", "2", "-i", at("sound")};
    make.addArray({"-c:v", "libx264", "-pix_fmt", "yuv420p", "-c:a", "aac", at("h264.mp4")});
    make.addArray({"-c:v", "libx265", "-pix_fmt", "yuv420p", "-an", at("h265.mp4")});
    make.addArray({"-c:v", "libvpx-vp9", "-pix_fmt", "yuv420p", "-an", at("vp9.mp4")});
    make.addArray({"-c:v", "prores_ks", "-pix_fmt", "yuva444p10le", "-c:a", "pcm_s16le", at("prores.mov")});
    const auto made = runs(make, patienceMs);
    if (made != true) { return made; }
    const auto read = runs({program.getFullPathName(), "-nostdin", "-hide_banner", "-loglevel", "error", "-y", "-i", at("h264.mp4"), "-vf", "scale=64:64", "-pix_fmt", "rgba", "-f", "rawvideo", at("read")}, patienceMs);
    if (read != true) { return read; }
    if (folder.getChildFile("read").getSize() != 64 * 64 * 4 * 2) { return false; }
    // Asked last: by now it is known to answer.
    juce::ChildProcess version;
    if (!version.start(juce::StringArray {program.getFullPathName(), "-version"})) { return false; }
    const auto said = version.readAllProcessOutput();
    version.waitForProcessToFinish(1000);
    return isNewEnough(said);
}
}

// The one found to work before, if it's still there and hasn't changed.
inline juce::File remembered(const osci::SettingsStore& settings) {
    const auto name = settings.getString(detail::chosenKey.toString());
    const auto path = name.upToLastOccurrenceOf("|", false, false);
    if (path.isEmpty() || !juce::File::isAbsolutePath(path)) { return {}; }
    const juce::File program(path);
    return program.existsAsFile() && detail::nameOf(program) == name ? program : juce::File();
}

// One that works, looked for if none is remembered; none if there isn't one.
// Takes up to a second or so the first time.
inline juce::File find(osci::SettingsStore& settings) {
    const auto known = remembered(settings);
    if (known != juce::File()) { return known; }
    auto refused = juce::StringArray::fromLines(settings.getString(detail::refusedKey.toString()));
    juce::File chosen;
    for (const auto& program : detail::places()) {
        const auto name = detail::nameOf(program);
        if (refused.contains(name)) { continue; }
        const auto working = detail::works(program);
        juce::Logger::writeToLog("FFmpeg on this computer, " + program.getFullPathName() + (!working.has_value() ? ": too slow to answer this time" : *working ? ": used" : ": too old, or without what's needed"));
        // Slow once isn't broken: it's tried again next time.
        if (!working.has_value()) { continue; }
        if (*working) {
            chosen = program;
            settings.set(detail::chosenKey.toString(), name);
            break;
        }
        refused.add(name);
    }
    settings.set(detail::refusedKey.toString(), refused.joinIntoString("\n"));
    settings.save();
    return chosen;
}

// It let a real job down: not used again, unless it's updated.
inline void refuse(osci::SettingsStore& settings, const juce::File& program) {
    auto refused = juce::StringArray::fromLines(settings.getString(detail::refusedKey.toString()));
    refused.addIfNotAlreadyThere(detail::nameOf(program));
    settings.set(detail::refusedKey.toString(), refused.joinIntoString("\n"));
    settings.set(detail::chosenKey.toString(), juce::String());
    settings.save();
}
}
