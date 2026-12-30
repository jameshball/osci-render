#pragma once

#include "InterpolationBar.h"
#include "ModulatorPanels.h"
#include "../model/TimeGrid.h"

// The selected keys beside the Graph (like Blender's Active Keyframe): how
// many, their interpolation and Easy ease, and, for one key, its time and
// value as fields that drags and typing both edit. Springs and hops have
// their own settings, for every selected one at once.
class MotionKeyPanel final : public juce::Component {
public:
    MotionKeyPanel() {
        setName("Active key");
        time.setup(*this, "Time", "Key time", timeSpec);
        value.setup(*this, "Value", "Key value", motion::ui::amountSpec);
        time.field.onChange = [this](double seconds) { if (onTime) { onTime(seconds); } };
        time.field.onCommit = time.field.onChange;
        value.field.onChange = [this](double number) { if (onValue) { onValue(number); } };
        value.field.onCommit = value.field.onChange;
        wobble.setup(*this, "Wobble", "Key wobble", wobbleSpec);
        settle.setup(*this, "Settles in", "Key settles in", settleSpec);
        height.setup(*this, "Height", "Key hop height", heightSpec);
        wobble.field.setTooltip("How far past the key it goes the first time");
        settle.field.setTooltip("How long until it's still");
        height.field.setTooltip("How high it goes: 100% is what gravity makes of the time it has");
        wobble.field.onChange = [this](double percent) { if (onShape) { onShape(motion::Interpolation::spring, "wobble", [percent](motion::Keyframe& key) { key.wobble = percent / 100; }); } };
        settle.field.onChange = [this](double seconds) { if (onShape) { onShape(motion::Interpolation::spring, "settle", [seconds](motion::Keyframe& key) { key.settle = seconds; }); } };
        height.field.onChange = [this](double percent) { if (onShape) { onShape(motion::Interpolation::hop, "height", [percent](motion::Keyframe& key) { key.height = percent / 100; }); } };
        for (auto* scrub : {&wobble, &settle, &height}) { scrub->field.onCommit = scrub->field.onChange; }
        for (auto* scrub : {&time, &value, &wobble, &settle, &height}) {
            scrub->field.onBegin = [this] { if (onBegin) { onBegin(); } };
            scrub->field.onEnd = [this] { if (onEnd) { onEnd(); } };
            scrub->field.onCancel = [this] { if (onCancel) { onCancel(); } };
        }
        interpolation.onInterpolation = [this](motion::Interpolation choice) { if (onInterpolation) { onInterpolation(choice); } };
        interpolation.onEase = [this] { if (onEase) { onEase(); } };
        addAndMakeVisible(interpolation);
    }

    std::function<void(double)> onTime, onValue;
    std::function<void(motion::Interpolation)> onInterpolation;
    std::function<void()> onEase;
    // A field's drag: one step for undo, which Escape takes back.
    std::function<void()> onBegin, onEnd, onCancel;
    // A spring's or hop's setting (its name, for undo to join its steps).
    std::function<void(motion::Interpolation, const char*, std::function<void(motion::Keyframe&)>)> onShape;

    // The key's time reads and is typed like the ruler: seconds, frames or
    // bars.beats.ticks, with "s" or "f" for the other units.
    void setTimeGrid(motion::TimeGrid grid) {
        time.field.setNotation({[grid](double seconds) { return juce::String(grid.positionLabel(seconds)); },
            [grid](const juce::String& text) { return grid.parsePosition(text.trim().toStdString()); },
            [grid](const juce::String& typed) {
                const auto help = grid.help(typed.toStdString());
                return help.empty() ? "Type a time, like " + juce::String(grid.positionLabel(1)) : juce::String(help);
            }});
    }

    // `single` is the one selected key's time and value, when only one is;
    // `spring` and `hop`, one of those that do; `canHop`, whether any can.
    // Fields being edited keep what the user is typing or dragging.
    void show(std::size_t keys, const std::array<bool, motion::interpolationCount>& present, bool canHop, const std::optional<motion::Keyframe>& spring, const std::optional<motion::Keyframe>& hop, bool editable, std::optional<std::pair<double, double>> single, const motion::PropertySpec& spec) {
        title = keys == 1 ? juce::String("Key") : juce::String(static_cast<int>(keys)) + " keys";
        interpolation.show(present, canHop, editable);
        springs = spring.has_value();
        hopping = hop.has_value();
        wobble.setVisible(springs);
        settle.setVisible(springs);
        height.setVisible(hopping);
        const auto set = [editable](motion::ui::LabelledScrub& scrub, double number) {
            if (!scrub.field.isEditing()) { scrub.field.setValue(number); }
            scrub.field.setEnabled(editable);
        };
        if (springs) {
            set(wobble, spring->wobble * 100);
            set(settle, spring->settle);
        }
        if (hopping) { set(height, hop->height * 100); }
        fields = single.has_value();
        time.setVisible(fields);
        value.setVisible(fields);
        if (fields) {
            if (!time.field.isEditing()) { time.field.setValue(single->first); }
            // Every time: an id can have another range on another target
            // (a point light's Intensity goes higher than an ambient one's).
            value.field.setSpec(spec);
            if (!value.field.isEditing()) { value.field.setValue(single->second); }
            time.field.setEnabled(editable);
            value.field.setEnabled(editable);
        }
        resized();
        repaint();
    }

    int preferredHeight() const {
        return headerHeight + motion::style::gap + MotionInterpolationBar::height + motion::style::gap
            + ((fields ? 2 : 0) + (springs ? 2 : 0) + (hopping ? 1 : 0)) * (motion::style::controlHeight + motion::style::gap) + motion::style::padding;
    }

    void paint(juce::Graphics& g) override {
        g.fillAll(osci::Colours::surface());
        auto header = getLocalBounds().removeFromTop(headerHeight);
        g.setColour(osci::Colours::surfaceRaised());
        g.fillRect(header);
        g.setColour(osci::Colours::text());
        g.setFont(motion::style::title());
        g.drawText(title, header.reduced(10, 0), juce::Justification::centredLeft);
    }
    void resized() override {
        auto area = getLocalBounds().reduced(8, 0);
        area.removeFromTop(headerHeight + motion::style::gap);
        interpolation.setBounds(area.removeFromTop(MotionInterpolationBar::height));
        area.removeFromTop(motion::style::gap);
        if (fields) {
            time.layout(area);
            value.layout(area);
        }
        if (springs) {
            wobble.layout(area);
            settle.layout(area);
        }
        if (hopping) { height.layout(area); }
    }

private:
    static constexpr int headerHeight = 26;
    // Drags step in seconds; the field shows the ruler's notation (setTimeGrid).
    static constexpr motion::PropertySpec timeSpec {"time", "Time", "", "", 0, motion::unbounded, 0, .01, 3, "s"};
    static constexpr motion::PropertySpec wobbleSpec {"wobble", "Wobble", "", "", 0, motion::Keyframe::mostWobble * 100, 25, 1, 0, "%"};
    static constexpr motion::PropertySpec settleSpec {"settle", "Settles in", "", "", motion::Keyframe::shortestSettle, motion::Keyframe::longestSettle, .5, .01, 2, "s"};
    static constexpr motion::PropertySpec heightSpec {"height", "Height", "", "", -motion::Keyframe::mostHeight * 100, motion::Keyframe::mostHeight * 100, 100, 1, 0, "%"};
    MotionInterpolationBar interpolation;
    motion::ui::LabelledScrub time, value, wobble, settle, height;
    juce::String title {"Key"};
    bool fields = false, springs = false, hopping = false;
};
