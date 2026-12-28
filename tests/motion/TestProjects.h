#pragma once

#include "../../Source/motion/import/SourceDecoding.h"
#include <cmath>
#include <numbers>
#include <span>
#include <vector>

// What several of the tests make their projects of.
namespace motion::test {
// A source made by the generator called `kind` ("box").
inline std::shared_ptr<Asset> generatorAsset(Id id, const char* kind) {
    auto asset = std::make_shared<Asset>();
    asset->id = id;
    asset->name = findGenerator(kind)->name.data();
    asset->extension = ".generator";
    asset->data.append(kind, std::strlen(kind));
    const auto decoded = decodeAsset(*asset);
    jassert(decoded.wasOk());
    juce::ignoreUnused(decoded);
    return asset;
}

// A song of these samples, 24000 a second.
inline std::shared_ptr<Asset> songAsset(Id id, const std::vector<float>& samples) {
    auto song = std::make_shared<Asset>();
    song->id = id;
    song->name = "Song";
    song->extension = ".wav";
    const std::array<std::span<const float>, 1> channels {samples};
    song->audio = PreparedAudio::fromPlanar(24000, channels).audio;
    return song;
}

// A kick drum among them, `at` seconds in.
inline void addKick(std::vector<float>& samples, double at, float level = 1) {
    const auto start = static_cast<std::size_t>(at * 24000);
    for (std::size_t index = 0; index < 4800 && start + index < samples.size(); ++index) {
        const auto time = static_cast<double>(index) / 24000;
        samples[start + index] += level * static_cast<float>(.8 * std::exp(-time * 18) * std::sin(2 * std::numbers::pi * (55 * time + 3 * (1 - std::exp(-time * 40)))));
    }
}

// A track of its own for a clip of `asset`, from the start.
inline Track trackOf(Id id, Id clip, const Asset& asset, double seconds) {
    Track track;
    track.id = id;
    if (asset.audio != nullptr) { track.kind = TrackKind::audio; }
    track.clips.push_back(Document::makeClip(clip, asset, 0, seconds));
    return track;
}
}
