#pragma once

#include "PreparedClip.h"
#include <map>

// Gives each Jelly the object it's on: how that moves, by its own curves and
// by everything that holds it, and how much room it takes up. What a group or
// a nested composition holds is one object, from its foot to its top.
namespace motion::jelly {
// One clip's or group's curves, at main time.
struct Holder {
    std::array<Curve, objectPropertySpecs.size()> curves;
    std::shared_ptr<const PreparedSpatial> spatial;
    std::optional<ClipTiming> clock;

    Place at(double time) const {
        const auto pose = TransformPose::at(curves, clock.has_value() ? clock->localTime(time) : time, spatial.get());
        Place place;
        for (std::size_t column = 0; column < 3; ++column) {
            place.axes.columns[column] = Vec3 {pose.rotation[0][column], pose.rotation[1][column], pose.rotation[2][column]} * pose.scale[column];
        }
        place.at = {pose.translation[0], pose.translation[1], pose.translation[2]};
        place.anchor = {pose.anchor[0], pose.anchor[1], pose.anchor[2]};
        return place;
    }
    // Whether it is in one place throughout.
    bool still() const { return spatial == nullptr && std::all_of(curves.begin(), curves.end(), [](const Curve& curve) { return curve.steady(); }); }
};

// The most of a drawing's frames, and of the moments of what's in a group,
// looked at to find how much room it takes up: all of them together, or it
// would breathe as they changed.
inline constexpr std::size_t framesMeasured = 24, momentsMeasured = 16;

inline Extent roomOf(const PreparedClip& clip) {
    Extent room;
    if (clip.source == nullptr) {
        // A live source, whose drawing isn't known ahead, fills the usual square.
        room.include({-1, -1, 0});
        room.include({1, 1, 0});
        return room;
    }
    const auto count = clip.source->frameCount();
    for (std::size_t each = 0; each < std::min(count, framesMeasured); ++each) {
        const auto frame = count <= framesMeasured ? each : each * (count - 1) / (framesMeasured - 1);
        const auto* drawing = clip.source->drawingAt(frame);
        if (drawing != nullptr) {
            for (const auto& corner : drawing->faces().vertices) { room.include({corner.x, corner.y, corner.z}); }
        }
        constexpr int samples = 256;
        for (int sample = 0; sample < samples; ++sample) {
            const auto point = clip.source->sampleFrame(frame, static_cast<double>(sample) / samples);
            room.include({point.x, point.y, point.z});
        }
    }
    return room;
}

inline void giveBodies(std::vector<PreparedClip>& clips) {
    struct Object {
        std::vector<Holder> holders; // itself, then what holds it, outward
        Extent room;
        double start = 0, end = 0;
        std::shared_ptr<const Body> body;
    };
    std::map<std::vector<Id>, Object> objects;
    const auto isJelly = [](const PreparedEffect& effect) { return effect.enabled && effect.kind == EffectKind::jelly; };
    // Visits each Jelly on a clip with the level it's on (its clip, its groups
    // outward, then its nested placements' and theirs), and whether it comes
    // after that level has been placed.
    const auto eachJelly = [&](PreparedClip& clip, auto&& visit) {
        std::size_t level = 0;
        const auto all = [&](std::vector<PreparedEffect>& effects, std::size_t at, bool outside, const std::optional<ClipTiming>& clock) {
            for (auto& effect : effects) {
                if (isJelly(effect)) { visit(effect, at, outside, clock); }
            }
        };
        const auto stage = [&](PreparedClipStage& each, bool held) {
            all(each.effects, level, false, each.clock);
            all(each.trackEffects, level, true, each.scopeClock);
            for (auto& group : each.groups) { all(group.effects, ++level, true, each.scopeClock); }
            ++level;
            if (held) { all(each.compositionEffects, level, false, each.scopeClock); }
        };
        stage(clip, !clip.ancestors.empty());
        for (std::size_t index = 0; index < clip.ancestors.size(); ++index) { stage(clip.ancestors[index], index + 1 < clip.ancestors.size()); }
    };
    // A level's name: every placement it's in, from the outermost, then itself.
    const auto levelsOf = [](const PreparedClip& clip) {
        std::vector<const PreparedClipStage*> stages {&clip};
        for (const auto& ancestor : clip.ancestors) { stages.push_back(&ancestor); }
        std::vector<std::pair<std::vector<Id>, Holder>> levels;
        for (std::size_t index = 0; index < stages.size(); ++index) {
            std::vector<Id> path;
            for (auto outer = stages.size(); outer > index + 1; --outer) { path.push_back(stages[outer - 1]->id); }
            const auto add = [&](Id id, const auto& curves, const auto& spatial, const std::optional<ClipTiming>& clock) {
                auto name = path;
                name.push_back(id);
                levels.push_back({std::move(name), {curves, spatial, clock}});
            };
            add(stages[index]->id, stages[index]->curves, stages[index]->spatial, stages[index]->clock);
            for (const auto& group : stages[index]->groups) { add(group.id, group.curves, group.spatial, stages[index]->scopeClock); }
        }
        return levels;
    };
    bool any = false;
    for (auto& clip : clips) { clip.eachEffect([&](const PreparedEffect& effect) { any = any || isJelly(effect); }); }
    if (!any) { return; }
    for (auto& clip : clips) {
        const auto levels = levelsOf(clip);
        std::vector<std::size_t> used;
        eachJelly(clip, [&](PreparedEffect&, std::size_t level, bool, const auto&) { used.push_back(level); });
        const auto room = used.empty() ? Extent {} : roomOf(clip);
        for (const auto level : used) {
            auto& object = objects[levels[level].first];
            // What it did before it shows still wobbles it: a clip cut in two
            // is as it was. As long before as the slowest takes to settle.
            const auto& clock = levels[level].second.clock;
            constexpr double longest = 12;
            const auto began = clock.has_value() ? clip.start - std::clamp(clock->localTime(clip.start) / std::max(1.0e-6, std::abs(clock->rate)), 0.0, longest) : std::max(0.0, clip.start - longest);
            if (object.holders.empty()) {
                for (auto outer = level; outer < levels.size(); ++outer) { object.holders.push_back(levels[outer].second); }
                object.start = began;
                object.end = clip.end;
            }
            object.start = std::min(object.start, began);
            object.end = std::max(object.end, clip.end);
            if (room.empty()) { continue; }
            if (level == 0 && !clip.music.has_value()) {
                object.room.include(room.low);
                object.room.include(room.high);
                continue;
            }
            for (std::size_t moment = 0; moment < momentsMeasured; ++moment) {
                const auto time = clip.start + (clip.end - clip.start) * static_cast<double>(moment) / momentsMeasured;
                std::array<Vec3, 8> corners;
                for (std::size_t corner = 0; corner < corners.size(); ++corner) {
                    corners[corner] = {(corner & 1) != 0 ? room.high.x : room.low.x, (corner & 2) != 0 ? room.high.y : room.low.y, (corner & 4) != 0 ? room.high.z : room.low.z};
                    if (!clip.music.has_value()) { continue; }
                    const auto put = clip.music->put(osci::Point(static_cast<float>(corners[corner].x), static_cast<float>(corners[corner].y), static_cast<float>(corners[corner].z)), time);
                    corners[corner] = {put.x, put.y, put.z};
                }
                for (std::size_t inner = 0; inner < level; ++inner) {
                    const auto place = levels[inner].second.at(time);
                    for (auto& corner : corners) { corner = place.axes * (corner - place.anchor) + place.at; }
                }
                for (const auto& corner : corners) { object.room.include(corner); }
            }
        }
    }
    for (auto& [name, object] : objects) {
        // What never moves never wobbles: no need to follow it all along to find that out.
        if (std::all_of(object.holders.begin(), object.holders.end(), [](const Holder& holder) { return holder.still(); })) { continue; }
        const auto own = [holder = object.holders.front()](double time) { return holder.at(time); };
        const auto placed = [holders = object.holders](double time) {
            auto place = holders.front().at(time);
            for (std::size_t outer = 1; outer < holders.size(); ++outer) { place = place.within(holders[outer].at(time)); }
            return place;
        };
        object.body = std::make_shared<const Body>(placed, own, object.room, object.start, object.end);
    }
    for (auto& clip : clips) {
        const auto levels = levelsOf(clip);
        eachJelly(clip, [&](PreparedEffect& effect, std::size_t level, bool outside, const std::optional<ClipTiming>& clock) {
            const auto found = objects.find(levels[level].first);
            effect.body = found != objects.end() && found->second.body != nullptr && found->second.body->moves() ? found->second.body : nullptr;
            effect.outside = outside;
            effect.clock = clock;
        });
    }
}
}
