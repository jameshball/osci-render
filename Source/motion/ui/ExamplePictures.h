#pragma once

#include <JuceHeader.h>
#include <span>
#include "MenuIcons.h"
#include "SourcePreview.h"
#include "../import/SourceDecoding.h"

namespace motion::ui {
// The examples that ship with osci-motion, by kind, as the Add source menu
// lists them. Each kind names its files: other embedded files share these
// extensions (the third-party licences are .txt).
inline constexpr std::array<const char*, 10> modelExamples {"cube.obj", "diamond.obj", "dodecahedron.obj", "humanoid_quad.obj", "icosahedron.obj", "lamp.obj", "shuttle.obj", "suzanne.obj", "teapot.obj", "tetrahedron.obj"};
inline constexpr std::array<const char*, 11> luaExamples {"donut.lua", "graph.lua", "gravity.lua", "helix.lua", "human.lua", "hypercube.lua", "mushroom.lua", "planet.lua", "shape_generator.lua", "spiral.lua", "squiggles.lua"};
inline constexpr std::array<const char*, 12> lottieExamples {"android_wave.lottie", "blinking_eye.lottie", "cat.lottie", "dice.lottie", "heart.lottie", "hello.lottie", "lottie_logo_1.lottie", "lottie_logo_2.lottie", "pin_jump.lottie", "spinning_squares.lottie", "switch.lottie", "wave.lottie"};
inline constexpr std::array<const char*, 5> fractalExamples {"binary_tree.lsystem", "dragon_curve.lsystem", "hilbert_curve.lsystem", "koch_snowflake.lsystem", "sierpinski_triangle.lsystem"};
inline constexpr std::array<const char*, 5> textExamples {"greek.txt", "helloworld.txt", "osci-render.txt", "paperclip.txt", "sosci.txt"};

struct ExampleKind {
    const char* title;
    const char* extension;
    std::span<const char* const> files;

    bool contains(const juce::String& file) const {
        return std::any_of(files.begin(), files.end(), [&](const char* name) { return file == name; });
    }
};
inline constexpr std::array<ExampleKind, 5> exampleKinds {{{"3D models", ".obj", modelExamples}, {"Lua scripts", ".lua", luaExamples}, {"Lottie animations", ".lottie", lottieExamples}, {"Fractals", ".lsystem", fractalExamples}, {"Text", ".txt", textExamples}}};

namespace examples {
// An example's file name as it shipped: "Spinning_cube.lua".
inline juce::String fileName(const juce::String& resource) { return BinaryData::getNamedResourceOriginalFilename(resource.toRawUTF8()); }
// As menus and the start screen name it: "Spinning cube".
inline juce::String displayName(const juce::String& resource) { return fileName(resource).upToLastOccurrenceOf(".", false, false).replaceCharacter('_', ' '); }
// The resources whose file name ends with this extension, in resource order.
// Only for kinds no other embedded file shares, as example projects.
inline std::vector<juce::String> resources(const char* extension) {
    std::vector<juce::String> found;
    for (int index = 0; index < BinaryData::namedResourceListSize; ++index) {
        if (fileName(BinaryData::namedResourceList[index]).endsWithIgnoreCase(extension)) { found.push_back(BinaryData::namedResourceList[index]); }
    }
    return found;
}
// A kind's examples, in resource order.
inline std::vector<juce::String> resources(const ExampleKind& kind) {
    std::vector<juce::String> found;
    for (int index = 0; index < BinaryData::namedResourceListSize; ++index) {
        if (kind.contains(fileName(BinaryData::namedResourceList[index]))) { found.push_back(BinaryData::namedResourceList[index]); }
    }
    jassert(found.size() == kind.files.size()); // every named example is embedded
    return found;
}
}

// Each example's picture, made once the editor opens, on a thread of its own
// at low priority: decoded as it would be imported (a script run for just
// long enough to draw) and its middle frame traced as the library traces a
// source, a model seen turned to show its sides. Pictures not yet made, or
// that could not be, are simply missing.
class ExamplePictures final : private juce::Thread {
public:
    ExamplePictures() : juce::Thread("Example pictures") { startThread(juce::Thread::Priority::low); }
    ~ExamplePictures() override {
        cancel.store(true);
        stopThread(4000);
    }

    // Drawn white on clear, as menu_icons::pictureMask draws them.
    std::optional<juce::Image> picture(const juce::String& resource) const {
        const juce::SpinLock::ScopedLockType lock(guard);
        const auto found = pictures.find(resource);
        return found != pictures.end() ? std::optional<juce::Image>(found->second) : std::nullopt;
    }

    // A model seen from a little above and to the side, as a generated solid
    // is; y stays up.
    static juce::Point<float> turned(const osci::Point& point) {
        constexpr double turn = -0.6, tilt = 0.45;
        const auto x = point.x * std::cos(turn) + point.z * std::sin(turn);
        const auto z = -point.x * std::sin(turn) + point.z * std::cos(turn);
        return {static_cast<float>(x), static_cast<float>(point.y * std::cos(tilt) - z * std::sin(tilt))};
    }

private:
    void run() override {
        for (int index = 0; index < BinaryData::namedResourceListSize && !threadShouldExit(); ++index) {
            const juce::String resource = BinaryData::namedResourceList[index];
            const juce::String file = BinaryData::getNamedResourceOriginalFilename(resource.toRawUTF8());
            const auto kind = std::find_if(exampleKinds.begin(), exampleKinds.end(), [&](const ExampleKind& item) { return item.contains(file); });
            if (kind == exampleKinds.end()) { continue; }
            int size = 0;
            const auto* data = BinaryData::getNamedResource(resource.toRawUTF8(), size);
            if (data == nullptr || size <= 0) { continue; }
            Asset asset;
            asset.name = file;
            asset.extension = juce::String(kind->extension);
            asset.data.append(data, static_cast<std::size_t>(size));
            // A script runs for two frames a second apart: its picture is the
            // second, once it has started moving.
            asset.bakeSettings.duration = 2;
            asset.bakeSettings.frameRate = 1;
            if (decodeAsset(asset, &cancel).failed() || asset.source == nullptr || asset.source->frameCount() == 0) { continue; }
            const auto model = asset.extension == ".obj";
            auto image = menu_icons::pictureMask(traceSource(*asset.source, asset.source->frameCount() / 2, model ? 6000 : 3000, model ? &turned : nullptr), pixels);
            const juce::SpinLock::ScopedLockType lock(guard);
            pictures[resource] = std::move(image);
        }
    }

    // Twice the width a menu draws an icon at on a high density display.
    static constexpr int pixels = 64;
    std::atomic<bool> cancel {false};
    juce::SpinLock guard;
    std::map<juce::String, juce::Image> pictures;
};
}
