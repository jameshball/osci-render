#pragma once

#include "JsonDepth.h"
#include "Scene3D.h"
#include "../model/AssetKinds.h"
#include <cmath>
#include <cstring>

// Reads a scene file, as osci-motion's Blender extension writes it (see
// blender/osci_render/scene.py, which says how it is laid out).
namespace motion::scene3d {
inline constexpr const char* sceneFileExtension = ".osciscene";

class SceneFile {
public:
    static juce::Result read(const juce::File& file, Scene& scene) {
        auto opened = std::make_shared<SceneFile>(file);
        const auto result = opened->readHeader(scene, opened);
        return result;
    }
    explicit SceneFile(const juce::File& file) : mapped(file, juce::MemoryMappedFile::readOnly) {}

private:
    // A block of numbers: where it is, its bytes there, and how many.
    struct Block {
        std::int64_t at = 0, bytes = 0, count = 0;
        bool operator==(const Block&) const = default;
    };
    static juce::Result damaged() { return juce::Result::fail("This 3D scene is damaged or incomplete. Export it again."); }

    static std::optional<Block> block(const juce::var& value) {
        const auto* parts = value.getArray();
        if (parts == nullptr || parts->size() != 3) { return std::nullopt; }
        const Block found {static_cast<juce::int64>((*parts)[0]), static_cast<juce::int64>((*parts)[1]), static_cast<juce::int64>((*parts)[2])};
        return found.at >= 0 && found.bytes >= 0 && found.count >= 0 ? std::optional(found) : std::nullopt;
    }
    template <typename Item>
    bool load(const Block& block, std::vector<Item>& into, std::size_t most) const {
        const auto size = static_cast<std::int64_t>(mapped.getSize());
        if (block.at > size || block.bytes > size - block.at || static_cast<std::size_t>(block.count) > most) { return false; }
        const auto wanted = static_cast<std::size_t>(block.count) * sizeof(Item);
        const auto* data = static_cast<const char*>(mapped.getData()) + block.at;
        into.resize(static_cast<std::size_t>(block.count));
        if (!packed) {
            if (static_cast<std::size_t>(block.bytes) != wanted) { return false; }
            if (wanted > 0) { std::memcpy(static_cast<void*>(into.data()), data, wanted); }
            return true;
        }
        juce::MemoryInputStream stored(data, static_cast<std::size_t>(block.bytes), false);
        juce::GZIPDecompressorInputStream stream(&stored, false, juce::GZIPDecompressorInputStream::zlibFormat);
        std::size_t done = 0;
        while (done < wanted) {
            const auto count = stream.read(reinterpret_cast<char*>(into.data()) + done, static_cast<int>(std::min<std::size_t>(wanted - done, 1 << 22)));
            if (count <= 0) { return false; }
            done += static_cast<std::size_t>(count);
        }
        return true;
    }
    bool loadPlaces(const juce::var& value, std::vector<Place>& places) const {
        const auto found = block(value);
        if (!found.has_value() || !load(*found, places, maximumSourceFrames)) { return false; }
        return !places.empty() && std::all_of(places.begin(), places.end(), [](const Place& place) { return std::all_of(place.m.begin(), place.m.end(), [](double number) { return std::isfinite(number); }); });
    }

    juce::Result readHeader(Scene& scene, const std::shared_ptr<const SceneFile>& self) {
        constexpr std::size_t start = 16;
        if (mapped.getData() == nullptr || mapped.getSize() < start || std::memcmp(mapped.getData(), "OSCISCN1", 8) != 0) { return juce::Result::fail("This isn't a 3D scene osci-motion can read."); }
        std::uint64_t at = 0;
        std::memcpy(&at, static_cast<const char*>(mapped.getData()) + 8, 8);
        if (at < start || at >= mapped.getSize() || mapped.getSize() - at > 256 * 1024 * 1024) { return damaged(); }
        juce::var header;
        if (nestedTooDeep({static_cast<const char*>(mapped.getData()) + at, mapped.getSize() - static_cast<std::size_t>(at)})) { return damaged(); }
        if (juce::JSON::parse(juce::String::fromUTF8(static_cast<const char*>(mapped.getData()) + at, static_cast<int>(mapped.getSize() - at)), header).failed()) { return damaged(); }
        if (static_cast<int>(header["version"]) != 1) { return juce::Result::fail("This 3D scene was made for a newer osci-motion."); }
        packed = static_cast<bool>(header["packed"]);
        scene.frameRate = static_cast<double>(header["fps"]);
        scene.frames = static_cast<int>(header["frames"]);
        if (!std::isfinite(scene.frameRate) || scene.frameRate <= 0 || scene.frameRate > 1000 || scene.frames < 1) { return damaged(); }
        if (static_cast<std::size_t>(scene.frames) > maximumSourceFrames) { return juce::Result::fail("A 3D scene can have up to 3600 frames; this has " + juce::String(scene.frames) + ". Export a shorter range."); }
        const auto counted = [&](std::size_t count) { return count == 1 || count == static_cast<std::size_t>(scene.frames); };
        const auto* objects = header["objects"].getArray();
        const auto* cameras = header["cameras"].getArray();
        if (objects == nullptr || cameras == nullptr) { return damaged(); }
        for (const auto& described : *objects) {
            Object object;
            object.name = described["name"].toString();
            if (const auto* colour = described["colour"].getArray(); colour != nullptr && colour->size() == 3) {
                for (int channel = 0; channel < 3; ++channel) { object.colour[static_cast<std::size_t>(channel)] = static_cast<float>(static_cast<double>((*colour)[channel])); }
            }
            const auto shown = block(described["shown"]);
            const auto* meshes = described["meshes"].getArray();
            if (!loadPlaces(described["places"], object.places) || !shown.has_value() || !load(*shown, object.shown, maximumSourceFrames) || meshes == nullptr || meshes->isEmpty()) { return damaged(); }
            if (!counted(object.places.size()) || !counted(object.shown.size())) { return damaged(); }
            struct Parts { Block points, triangles, lines; };
            auto parts = std::make_shared<std::vector<Parts>>();
            for (const auto& mesh : *meshes) {
                const auto points = block(mesh["points"]), triangles = block(mesh["triangles"]), lines = block(mesh["lines"]);
                if (!points.has_value() || !triangles.has_value() || !lines.has_value()) { return damaged(); }
                parts->push_back({*points, *triangles, *lines});
            }
            object.meshCount = parts->size();
            if (std::any_of(object.shown.begin(), object.shown.end(), [&](int mesh) { return mesh < -1 || mesh >= static_cast<int>(parts->size()); })) { return damaged(); }
            object.mesh = [self, parts](std::size_t index, Mesh& mesh) {
                if (index >= parts->size()) { return damaged(); }
                const auto& from = (*parts)[index];
                constexpr std::size_t most = 20000000;
                if (!self->load(from.points, mesh.points, most) || !self->load(from.triangles, mesh.triangles, most) || !self->load(from.lines, mesh.lines, most)) { return damaged(); }
                return juce::Result::ok();
            };
            scene.objects.push_back(std::move(object));
        }
        for (const auto& described : *cameras) {
            Camera camera;
            camera.name = described["name"].toString();
            const auto fov = block(described["fov"]), width = block(described["width"]);
            if (!loadPlaces(described["places"], camera.places) || !fov.has_value() || !load(*fov, camera.fieldOfView, maximumSourceFrames) || !width.has_value() || !load(*width, camera.width, maximumSourceFrames) || camera.width.size() != camera.fieldOfView.size() || !counted(camera.places.size()) || !counted(camera.fieldOfView.size())) { return damaged(); }
            const auto usable = [](double value) { return std::isfinite(value) && value >= 0; };
            if (!std::all_of(camera.fieldOfView.begin(), camera.fieldOfView.end(), usable) || !std::all_of(camera.width.begin(), camera.width.end(), usable)) { return damaged(); }
            scene.cameras.push_back(std::move(camera));
        }
        if (const auto* limited = header["limited"].getArray()) {
            for (const auto& name : *limited) { scene.limited.add(name.toString()); }
        }
        scene.camera = static_cast<int>(header["camera"]);
        const auto validCamera = [&](int camera) { return camera >= 0 && camera < static_cast<int>(scene.cameras.size()); };
        if (!validCamera(scene.camera)) { scene.camera = scene.cameras.empty() ? -1 : 0; }
        if (const auto* cuts = header["cuts"].getArray()) {
            for (const auto& cut : *cuts) {
                const Cut found {static_cast<int>(cut[0]), static_cast<int>(cut[1])};
                if (found.frame < 0 || found.frame >= scene.frames || !validCamera(found.camera) || (!scene.cuts.empty() && scene.cuts.back().frame >= found.frame)) { continue; }
                scene.cuts.push_back(found);
            }
        }
        return juce::Result::ok();
    }

    juce::MemoryMappedFile mapped;
    bool packed = false;
};
}
