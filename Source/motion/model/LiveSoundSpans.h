#pragma once

#include "CompositionExpansion.h"
#include <algorithm>
#include <atomic>
#include <memory>
#include <utility>
#include <vector>

namespace motion {
// The live sounds that can be heard on a track, or on any at 0, inside
// compositions too, each with when it's there on the project's own timeline.
struct LiveSoundSpans {
    std::shared_ptr<const Asset> sound;
    std::vector<std::pair<double, double>> spans;
    bool on(double time) const {
        return std::any_of(spans.begin(), spans.end(), [time](const auto& span) { return time >= span.first && time < span.second; });
    }
};
inline std::vector<LiveSoundSpans> liveSoundsOn(const Project& project, Id track, const std::atomic<bool>* cancel = nullptr) {
    std::vector<LiveSoundSpans> found;
    if (std::none_of(project.assets.begin(), project.assets.end(), [](const auto& asset) { return asset != nullptr && asset->liveIdentity != nullptr && asset->audio != nullptr; })) { return found; }
    expandComposition(project, [&](const auto&, const std::vector<CompositionStage>& stages) {
        const auto& leaf = stages.back();
        if (leaf.track->kind != TrackKind::audio) { return; }
        // One track is listened to by itself, whatever else can be heard.
        if (track != 0 && leaf.track->id != track) { return; }
        const auto asset = findAsset(project.assets, leaf.clip->asset);
        if (asset == nullptr || asset->liveIdentity == nullptr) { return; }
        auto at = std::find_if(found.begin(), found.end(), [&](const auto& each) { return each.sound->liveIdentity == asset->liveIdentity; });
        if (at == found.end()) { at = found.insert(found.end(), {asset, {}}); }
        at->spans.emplace_back(leaf.clipClock.start, leaf.clipClock.end());
    }, cancel, track);
    return found;
}
}
