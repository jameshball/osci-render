#pragma once

#include "MotionStyle.h"

namespace motion::style {
// Something that opens out of what it belongs to: a strip of choices beside
// a tool, or a bar naming a mode. Shown, it fades in while sliding the last
// few pixels out from that side (140 ms, ease-out); hidden, it fades back
// the way it came (100 ms, ease-in), then stops taking clicks. Either way it
// turns round from wherever it has got to. The slide is a transform, so the
// owner lays it out at rest and never sees it move.
class Flyout final {
public:
    enum class From { left, right, above, below };
    static constexpr float travel = 6.0f;

    Flyout(juce::Component& owner, From from) : component(owner), side(from), animation(&owner) {
        animation.setValueChangedCallback([this](float value) { apply(value); });
        apply(0.0f);
    }
    void setShown(bool shown) {
        if (shown == animation.getTargetState()) { return; }
        if (shown) {
            component.setVisible(true);
            animation.animateTo(true, animationMilliseconds(140), juce::Easings::createEaseOut());
        } else {
            animation.animateTo(false, animationMilliseconds(100), juce::Easings::createEaseIn(), [this] {
                if (!animation.getTargetState()) { component.setVisible(false); }
            });
        }
    }
    // At once, as when what it belongs to goes.
    void snapHidden() {
        animation.snapTo(false);
        apply(0.0f);
        component.setVisible(false);
    }
    bool shown() const { return animation.getTargetState(); }

private:
    void apply(float value) {
        const auto away = travel * (1.0f - value);
        const auto dx = side == From::left ? -away : side == From::right ? away : 0.0f;
        const auto dy = side == From::above ? -away : side == From::below ? away : 0.0f;
        component.setAlpha(value);
        component.setTransform(juce::AffineTransform::translation(dx, dy));
    }
    juce::Component& component;
    From side;
    osci::ToggleAnimationController animation;
};
}
