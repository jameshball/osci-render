#pragma once

#include "../model/CompositionExpansion.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <vector>

// Clips that overlap on a track, as they blend: found while a composition is
// prepared, wherever in it they are.
namespace motion {
// How far through a blend its picture is, 0 to 1: it eases in and out.
inline double easeBlend(double progress) {
    const auto p = std::clamp(progress, 0.0, 1.0);
    return p * p * (3 - 2 * p);
}

// A clip coming in, or going out, where it blends with another: in main time.
struct BlendEdge {
    double start = 0, end = 0;
    bool in = false;
    double share(double time) const {
        const auto progress = end > start ? (time - start) / (end - start) : 1.0;
        return easeBlend(in ? progress : 1 - progress);
    }
    // For sound: as loud together as each is alone.
    double loudness(double time) const {
        const auto progress = end > start ? std::clamp((time - start) / (end - start), 0.0, 1.0) : 1.0;
        return std::sin((in ? progress : 1 - progress) * std::numbers::pi / 2);
    }
};

// A stage's blends with the clips either side of it, and which each is: the
// placements holding it, then the two clips, so every clip under either side
// finds the same one.
struct StageBlend {
    BlendEdge edge;
    ClipBlend how;
    std::vector<Id> key;
    // Out of nothing, or into it: no clip is 0.
    bool alone() const { return key.back() == 0 || key[key.size() - 2] == 0; }
};

// Every blend the stages of a leaf take part in, outermost first, and where
// each comes out of nothing or goes to it. A blend
// that started before what holds it, or ends after, keeps its own length.
inline std::vector<StageBlend> stageBlends(const std::vector<CompositionStage>& stages) {
    std::vector<StageBlend> found;
    std::vector<Id> path;
    for (const auto& stage : stages) {
        if (stage.track->clips.size() > 1) {
            for (const auto& overlap : stage.track->overlaps(stage.tempo)) {
                const auto in = overlap.to == stage.clip->id;
                if (!in && overlap.from != stage.clip->id) { continue; }
                const auto to = std::find_if(stage.track->clips.begin(), stage.track->clips.end(), [&overlap](const Clip& clip) { return clip.id == overlap.to; });
                StageBlend blend {{stage.scopeClock.projectTime(overlap.start), stage.scopeClock.projectTime(overlap.end), in}, to->blend, path};
                blend.key.push_back(overlap.from);
                blend.key.push_back(overlap.to);
                found.push_back(std::move(blend));
            }
        }
        if (stage.clip->fadeIn.length > 0 || stage.clip->fadeOut.length > 0) {
            for (const auto& fade : stage.track->fades(stage.tempo)) {
                if (fade.clip != stage.clip->id) { continue; }
                StageBlend blend {{stage.scopeClock.projectTime(fade.start), stage.scopeClock.projectTime(fade.end), fade.in}, fade.how, path};
                blend.key.push_back(fade.in ? 0 : fade.clip);
                blend.key.push_back(fade.in ? fade.clip : 0);
                found.push_back(std::move(blend));
            }
        }
        path.push_back(stage.clip->id);
    }
    return found;
}

namespace hidden { struct PlannedMorph; }

// Two clips, each every clip drawn under it, as one turns into the other.
struct PreparedBlend {
    double start = 0, end = 0;
    BlendKind kind = BlendKind::morph;
    int pieces = ClipBlend {}.pieces;
    // How many placements hold it: what is inside blends first.
    std::size_t depth = 0;
    std::vector<std::size_t> from, to;
    // A line of lyrics, which may come from nothing or go to it; and typed,
    // whole letters at a steady pace.
    bool line = false, letters = false;
    // A clip by itself, coming out of nothing or going to it.
    bool single = false;
    bool active(double time) const { return time >= start && time < end && (line || single ? !from.empty() || !to.empty() : !from.empty() && !to.empty()); }
    double share(double time) const {
        const auto progress = (time - start) / (end - start);
        return letters ? std::clamp(progress, 0.0, 1.0) : easeBlend(progress);
    }
    // Turning into nothing, or out of it. It keeps its whole share of the beam,
    // and what there is of it dims to match, so a few letters are no brighter
    // than the line they become.
    bool alone() const { return (line || single) && (from.empty() || to.empty()); }
    // A clip of either side.
    std::size_t any() const { return from.empty() ? to.front() : from.front(); }
    // What a morph is the same in all along (see BlendDrawer), kept from its
    // first frame to its last. As TimeCache, for one thread at a time.
    mutable std::shared_ptr<hidden::PlannedMorph> planned;
};
}
