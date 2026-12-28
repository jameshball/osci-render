#pragma once

#include "MotionStyle.h"
#include <functional>

// When a strip saying what is under way shows: only for what takes a while, and
// then long enough to be read, so quick work never flashes it up and away.
class MotionImportPatience {
public:
    // `slow`: known to take a while, so there from the start.
    bool update(bool busy, bool slow, double milliseconds) {
        if (busy) {
            // Told late (the window busy elsewhere) is not a rest: only being told it had stopped is.
            if (!wasBusy && milliseconds - busyAt > between) { since = milliseconds; }
            busyAt = milliseconds;
            if (!shown && (slow || milliseconds - since >= before)) {
                shown = true;
                shownAt = milliseconds;
            }
        } else if (milliseconds - busyAt > between && milliseconds - shownAt >= atLeast) {
            shown = false;
        }
        wasBusy = busy;
        return shown;
    }

private:
    // One thing right after another is the same work going on.
    static constexpr double before = 500, atLeast = 500, between = 150;
    bool shown = false, wasBusy = false;
    double since = 0, busyAt = -1.0e9, shownAt = -1.0e9;
};

// Under the timeline while a source is prepared, whatever it is: which, what is
// happening, how far it is, and Cancel. It is where it is about to appear.
class MotionImportStrip final : public juce::Component {
public:
    static constexpr int height = 36;

    MotionImportStrip() {
        setName("Import progress");
        cancel.setButtonText("Cancel");
        cancel.setName("Cancel import");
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
    // `waiting`: how many more come after it, which Cancel stops too.
    void show(const juce::String& source, const juce::String& now, double share, int waiting = 0) {
        const auto all = waiting > 0 ? now + motion::style::dot() + juce::String(waiting) + " more waiting" : now;
        if (name == source && doing == all && std::abs(done - share) < 1.0e-4 && cancel.isEnabled()) { return; }
        name = source;
        doing = all;
        done = share;
        cancel.setEnabled(true);
        cancel.setButtonText(waiting > 0 ? "Cancel all" : "Cancel");
        repaint();
    }
    // Done, and only still here to be read.
    void finished() {
        if (done < 0 || done == 1) { return; }
        done = 1;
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
