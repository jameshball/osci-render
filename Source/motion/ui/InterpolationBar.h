#pragma once

#include "MotionStyle.h"
#include "InterpolationGlyph.h"
#include "../model/Animation.h"
#include <algorithm>
#include <array>

// The selected keys' interpolation in plain sight: one glyph button per
// interpolation and Easy ease, in the Graph's Key panel. A button is lit when
// every selected key uses its interpolation; with a mix, each one in use is
// outlined. Hop is there only for keys that can.
class MotionInterpolationBar final : public juce::Component {
public:
    MotionInterpolationBar() {
        setName("Key interpolation");
        const std::array<const char*, motion::interpolationCount> names {"Hold", "Linear", "Auto", "Bezier", "Spring", "Hop"};
        const std::array<const char*, motion::interpolationCount> tips {"Hold: keep the value until the next key", "Linear: a straight line to the next key",
            "Auto: a smooth curve through the keys that never overshoots", "Bezier: a curve shaped by the key's handles",
            "Spring: jump here from the last key, a bit too far, and settle", "Hop: up and over, landing on the next key"};
        for (std::size_t index = 0; index < buttons.size(); ++index) {
            auto& button = buttons[index];
            button.interpolation = static_cast<motion::Interpolation>(index);
            button.setName(juce::String(names[index]) + " interpolation");
            button.setTitle(button.getName());
            button.setTooltip(tips[index]);
            button.onClick = [this, index] { if (onInterpolation) { onInterpolation(static_cast<motion::Interpolation>(index)); } };
            addAndMakeVisible(button);
        }
        ease.setName("Easy ease");
        ease.setTitle(ease.getName());
        ease.setTooltip("Easy ease: slow in and out of the selected keys (F9)");
        ease.onClick = [this] { if (onEase) { onEase(); } };
        addAndMakeVisible(ease);
    }

    std::function<void(motion::Interpolation)> onInterpolation;
    std::function<void()> onEase;

    // `present` marks the interpolations the selected keys use.
    void show(const std::array<bool, motion::interpolationCount>& present, bool hops, bool editable) {
        const auto kinds = std::count(present.begin(), present.end(), true);
        for (std::size_t index = 0; index < buttons.size(); ++index) {
            buttons[index].setToggleState(kinds == 1 && present[index], juce::dontSendNotification);
            buttons[index].mixed = kinds > 1 && present[index];
            buttons[index].setEnabled(editable);
            buttons[index].repaint();
        }
        ease.setEnabled(editable);
        auto& hop = buttons[static_cast<std::size_t>(motion::Interpolation::hop)];
        if (hop.isVisible() != hops) {
            hop.setVisible(hops);
            resized();
        }
    }

    static constexpr int height = 26;

    void paint(juce::Graphics& g) override {
        g.setColour(osci::Colours::veryDark());
        g.fillRoundedRectangle(getLocalBounds().toFloat(), motion::style::radiusControl);
        g.setColour(motion::style::hairline());
        g.fillRect(static_cast<float>(ease.getX()) - 1.0f, 6.0f, 1.0f, height - 12.0f);
    }

    void resized() override {
        auto area = getLocalBounds().reduced(2);
        ease.setBounds(area.removeFromRight(easeWidth));
        area.removeFromRight(3);
        const auto each = area.getWidth() / static_cast<int>(std::count_if(buttons.begin(), buttons.end(), [](const auto& button) { return button.isVisible(); }));
        for (auto& button : buttons) {
            if (button.isVisible()) { button.setBounds(area.removeFromLeft(each)); }
        }
    }

private:
    // A glyph of the interpolation's segment shape, lit while selected.
    struct InterpolationButton final : juce::Button {
        InterpolationButton() : juce::Button({}) { setWantsKeyboardFocus(false); }
        motion::Interpolation interpolation = motion::Interpolation::linear;
        bool mixed = false;
        void paintButton(juce::Graphics& g, bool over, bool down) override {
            const auto bounds = getLocalBounds().toFloat().reduced(1.0f, 0.0f);
            const auto lit = getToggleState();
            if (lit || over || down) {
                g.setColour(lit ? motion::style::onFill().withMultipliedAlpha(down ? 1.3f : 1.0f) : (down ? motion::style::pressFill() : motion::style::restFill()));
                g.fillRoundedRectangle(bounds, motion::style::radiusSmall);
            }
            if (mixed && !lit) {
                g.setColour(juce::Colours::white.withAlpha(.3f));
                g.drawRoundedRectangle(bounds.reduced(.5f), motion::style::radiusSmall, 1.0f);
            }
            const auto colour = !isEnabled() ? osci::Colours::textMuted().withAlpha(.35f) : lit ? juce::Colours::white : osci::Colours::text().withAlpha(over ? 1.0f : .7f);
            motion::ui::drawSegmentGlyph(g, motion::ui::interpolationGlyph(bounds.withSizeKeepingCentre(14.0f, 12.0f), interpolation), colour);
        }
    };
    struct EaseButton final : juce::Button {
        EaseButton() : juce::Button({}) { setWantsKeyboardFocus(false); }
        void paintButton(juce::Graphics& g, bool over, bool down) override {
            const auto bounds = getLocalBounds().toFloat().reduced(1.0f, 0.0f);
            if (over || down) {
                g.setColour(down ? motion::style::pressFill() : motion::style::restFill());
                g.fillRoundedRectangle(bounds, motion::style::radiusSmall);
            }
            g.setColour(!isEnabled() ? osci::Colours::textMuted().withAlpha(.35f) : osci::Colours::text().withAlpha(over ? 1.0f : .8f));
            g.setFont(motion::style::caption());
            g.drawText("Ease", bounds, juce::Justification::centred, false);
        }
    };
    static constexpr int easeWidth = 44;
    std::array<InterpolationButton, motion::interpolationCount> buttons;
    EaseButton ease;
};
