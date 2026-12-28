#pragma once

#include "PreparedClip.h"
#include <variant>
#include <vector>

namespace motion {
// Where a clip's points are in the scene at one time, by what moves it: its own
// effects and pose, its track's, each group's and composition's round it, laid
// out in order once, so each of a mesh's thousands of points only goes through
// them. The same places PreparedClip::processPoint and the composition's
// effects give, without their colours.
class PlacingChain {
public:
    // Whether it can stand for a clip: not one whose points move by where they
    // are in the music, or that draws another moment.
    static bool suits(const PreparedClip& clip) { return !clip.music.has_value() && !clip.delayed; }

    PlacingChain(const PreparedClip& clip, const std::vector<PreparedEffect>& composition, double time) {
        add(clip, time);
        for (const auto& ancestor : clip.ancestors) { add(ancestor, time); }
        add(clip.rootEffects, time);
        add(composition, time);
    }
    PlainPoint operator()(PlainPoint point) const {
        for (const auto& step : steps) {
            if (const auto* pose = std::get_if<TransformPose>(&step)) {
                point = pose->place(point);
            } else if (const auto* jellied = std::get_if<jelly::Shape>(&step)) {
                point = jellied->place(point);
            } else {
                const auto& [effect, time] = std::get<Acting>(step);
                const auto moved = effect->apply(osci::Point(point.x, point.y, point.z, 1, 1, 1), time);
                point = {moved.x, moved.y, moved.z};
            }
        }
        return point;
    }

private:
    struct Acting {
        const PreparedEffect* effect;
        double time;
    };

    void add(const PreparedClipStage& stage, double time) {
        const auto local = stage.localTime(time), scope = stage.scopeTime(time);
        add(stage.effects, local);
        steps.emplace_back(stage.pose(local));
        add(stage.trackEffects, scope);
        for (const auto& group : stage.groups) {
            steps.emplace_back(group.pose(scope));
            add(group.effects, scope);
        }
        add(stage.compositionEffects, scope);
    }
    void add(const std::vector<PreparedEffect>& effects, double time) {
        for (const auto& effect : effects) {
            if (!effect.acts(time)) { continue; }
            if (effect.kind == EffectKind::jelly) { steps.emplace_back(effect.jellyAt(time)); } else { steps.emplace_back(Acting {&effect, time}); }
        }
    }

    std::vector<std::variant<TransformPose, jelly::Shape, Acting>> steps;
};
}
