#pragma once

#include "Sheet.h"

namespace motion::ui {
// What the status bar's Live at N fps mark opens: why a picture that follows
// live sound is choppy, and where to record the sound, which isn't.
class LivePacePopover final : public Popover {
public:
    LivePacePopover() : Popover("Too much to work out live", "Go to Record", "Go to Record") {
        text.setText("Working out what these shapes hide, and their light, takes too long to do as sound comes in, so it looks choppy. Fewer solid shapes, lights or mirrors would keep up.\n\nOr record the sound: then it's worked out ahead, and plays smoothly.", juce::dontSendNotification);
        text.setFont(style::body());
        text.setColour(juce::Label::textColourId, osci::Colours::text().withAlpha(.85f));
        text.setJustificationType(juce::Justification::topLeft);
        text.setBorderSize({});
        addAndMakeVisible(text);
        primary.onClick = [this] { if (onChoose) { onChoose(); } };
        setSize(widthFor(width), heightFor(0, lines * Sheet::lineHeight));
    }
    std::function<void()> onChoose;

protected:
    void layoutBody(juce::Rectangle<int> area) override { text.setBounds(area); }

private:
    static constexpr int width = 300, lines = 7;
    juce::Label text;
};
}
