#pragma once

#include "Recipe.h"
#include "../export/Stretches.h"

namespace motion::cli {
// The Scope's own picture of a project: the app renders it to video as Export
// does (its beam, glow and persistence), and stills are taken from the video.
// One renderer, never a likeness of it.
struct ScopeRender {
    // FFmpeg as the app downloads it.
    static juce::File ffmpeg() { return appFFmpeg(); }

    // `project` (a recipe is made into one first) rendered to `destination`
    // by another copy of this app: all of it, or with `stills` only the stretches up to them
    // (see Stretches), one after another, a frame of each in seconds.
    // `said`: what the app said of it (its rate among it).
    static juce::Result video(const juce::File& project, const juce::File& destination, const std::vector<double>& stills = {}, juce::String* said = nullptr) {
        const auto app = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
        auto source = project;
        juce::TemporaryFile made(".osci-motion");
        if (Recipe::isRecipe(project)) {
            Project built;
            const auto read = Recipe::read(project, built);
            if (read.failed()) { return read; }
            const auto written = ProjectFile::write(built, made.getFile());
            if (written.failed()) { return written; }
            source = made.getFile();
        }
        // Beside it until it rendered: a failed render leaves what was there.
        const juce::TemporaryFile rendered(destination);
        juce::StringArray command {app.getFullPathName(), "--render-video", rendered.getFile().getFullPathName(), source.getFullPathName()};
        if (!stills.empty()) {
            juce::StringArray times;
            for (const auto time : stills) { times.add(juce::String(time, 6)); }
            command.add("--stills=" + times.joinIntoString(","));
        }
        osci::Subprocess process;
        if (!process.start(command, osci::Subprocess::Output::capture)) {
            return juce::Result::fail("Couldn't start " + app.getFullPathName() + ".");
        }
        const auto output = readAll(process);
        if (said != nullptr) { *said = output; }
        if (!process.exitedCleanly() || !rendered.getFile().existsAsFile()) {
            return juce::Result::fail("The app couldn't render it" + (output.trim().isEmpty() ? juce::String(".") : ":\n" + output.trim()));
        }
        return rendered.overwriteTargetFileWithTemporary() ? juce::Result::ok() : juce::Result::fail("Couldn't write " + destination.getFullPathName() + ".");
    }

    // The frame of `video` at `time`, as an image.
    static juce::Result still(const juce::File& video, double time, const juce::File& image) {
        const auto tool = ffmpeg();
        if (!tool.existsAsFile()) { return juce::Result::fail("FFmpeg isn't at " + tool.getFullPathName() + ": export a video from the app once to download it."); }
        image.deleteFile();
        const juce::StringArray command {tool.getFullPathName(), "-v", "error", "-ss", juce::String(std::max(0.0, time), 3), "-i", video.getFullPathName(), "-frames:v", "1", "-y", image.getFullPathName()};
        osci::Subprocess process;
        if (!process.start(command, osci::Subprocess::Output::capture)) { return juce::Result::fail("Couldn't start FFmpeg."); }
        const auto output = readAll(process);
        if (!process.exitedCleanly() || !image.existsAsFile()) { return juce::Result::fail("FFmpeg couldn't take the frame at " + juce::String(time, 3) + " s: " + output.trim()); }
        return juce::Result::ok();
    }

private:
    // All it says, once it has finished: its exit is known only then, not
    // merely once it has closed its output.
    static juce::String readAll(osci::Subprocess& process) {
        juce::MemoryOutputStream output;
        char buffer[4096];
        for (;;) {
            const auto count = process.read(buffer, sizeof(buffer));
            if (count <= 0) { break; }
            output.write(buffer, static_cast<std::size_t>(count));
        }
        process.wait(-1);
        return output.toString();
    }
};
}
