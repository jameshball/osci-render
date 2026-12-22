#pragma once

#include "MotionStyle.h"
#include <functional>

// Under the timeline while a 3D scene is read: which, what is happening, how
// far it is, and Cancel. It is where the scene is about to appear.
class MotionSceneImportStrip final : public juce::Component {
public:
    static constexpr int height = 36;

    MotionSceneImportStrip() {
        setName("3D scene import");
        cancel.setButtonText("Cancel");
        cancel.setName("Cancel 3D scene import");
        // Buttons are as light as the strip is: a shade lighter, to show on it.
        cancel.setColour(juce::TextButton::buttonColourId, osci::Colours::surfaceRaised().interpolatedWith(juce::Colours::white, .08f));
        // It goes with the strip: the focus it took would go with it, and with
        // that every shortcut.
        cancel.setWantsKeyboardFocus(false);
        cancel.setMouseClickGrabsKeyboardFocus(false);
        cancel.onClick = [this] { if (onCancel) { onCancel(); } };
        addAndMakeVisible(cancel);
        setInterceptsMouseClicks(false, true);
    }
    std::function<void()> onCancel;

    // `share` below 0: not yet known how far it is, so no bar.
    void show(const juce::String& scene, const juce::String& now, double share) {
        if (name == scene && doing == now && std::abs(done - share) < 1.0e-4) { return; }
        name = scene;
        doing = now;
        done = share;
        cancel.setEnabled(true);
        repaint();
    }
    void stopping() {
        doing = "Cancelling";
        done = -1;
        cancel.setEnabled(false);
        repaint();
    }

    void paint(juce::Graphics& g) override {
        const auto bounds = getLocalBounds().toFloat().reduced(.5f);
        g.setColour(osci::Colours::surfaceRaised());
        g.fillRoundedRectangle(bounds, motion::style::radiusPanel);
        g.setColour(motion::style::hairline());
        g.drawRoundedRectangle(bounds, motion::style::radiusPanel, 1.0f);
        auto area = getLocalBounds().withTrimmedLeft(12).withRight(cancel.getX() - 12);
        const auto text = [&](const juce::String& words, float width) {
            g.drawText(words, area.removeFromLeft(std::min(area.getWidth(), juce::roundToInt(std::ceil(width)) + 1)), juce::Justification::centredLeft, true);
            area.removeFromLeft(12);
        };
        g.setFont(motion::style::title());
        g.setColour(osci::Colours::text());
        text(name, juce::TextLayout::getStringWidth(motion::style::title(), name));
        g.setFont(motion::style::body());
        g.setColour(osci::Colours::textMuted());
        text(doing, juce::TextLayout::getStringWidth(motion::style::body(), doing));
        if (done < 0 || area.getWidth() < 40) { return; }
        const auto track = area.toFloat().withSizeKeepingCentre(static_cast<float>(area.getWidth()), 4.0f);
        g.setColour(juce::Colours::white.withAlpha(.1f));
        g.fillRoundedRectangle(track, 2.0f);
        g.setColour(motion::style::accent());
        g.fillRoundedRectangle(track.withWidth(track.getWidth() * static_cast<float>(std::clamp(done, 0.0, 1.0))), 2.0f);
    }
    void resized() override { cancel.setBounds(getLocalBounds().removeFromRight(84).reduced(6)); }

private:
    juce::String name, doing;
    double done = -1;
    juce::TextButton cancel;
};
