#pragma once

#include "MotionStyle.h"
#include "Flyout.h"

// A floating bar that names a mode the user is in (a timeline tool other than
// Select) and offers the way out. It flies in and out, and lays out as the
// Scene's parts bar does: a 28 px button 3 px inside a floating panel.
class MotionModeBar final : public juce::Component {
public:
    static constexpr int inset = 3, cell = 28, textInset = 12, doneWidth = 64;

    MotionModeBar() {
        done.setWantsKeyboardFocus(false);
        done.onClick = [this] {
            if (onDone) { onDone(); }
        };
        addAndMakeVisible(done);
        setVisible(false);
    }

    std::function<void()> onDone;

    // Shows `name`, then `hint` quieter, with Done (its tip `doneTip`).
    void show(const juce::String& name, const juce::String& hint, const juce::String& doneTip) {
        title = name;
        detail = hint;
        done.setTooltip(doneTip);
        if (auto* parent = getParentComponent()) { parent->resized(); }
        repaint();
        flyout.setShown(true);
    }
    void hide() { flyout.setShown(false); }
    bool showing() const { return flyout.shown(); }

    int idealWidth() const {
        const auto words = width(title) + (detail.isEmpty() ? 0 : static_cast<int>(gap) + width(detail));
        return inset + textInset + words + textInset + doneWidth + inset;
    }
    static int idealHeight() { return cell + 2 * inset; }

    void paint(juce::Graphics& g) override {
        motion::style::fillFloatingPanel(g, getLocalBounds().toFloat(), osci::Colours::veryDark());
        auto area = getLocalBounds().reduced(inset).withTrimmedLeft(textInset).withTrimmedRight(doneWidth + textInset);
        g.setFont(motion::style::body());
        g.setColour(osci::Colours::text());
        g.drawText(title, area.removeFromLeft(width(title)), juce::Justification::centredLeft, false);
        area.removeFromLeft(static_cast<int>(gap));
        g.setColour(osci::Colours::textMuted());
        g.drawText(detail, area, juce::Justification::centredLeft, true);
    }
    void resized() override { done.setBounds(getLocalBounds().reduced(inset).removeFromRight(doneWidth)); }

private:
    static constexpr float gap = 8.0f;
    // As drawText lays a line out, rounded up.
    static int width(const juce::String& text) { return static_cast<int>(std::ceil(juce::GlyphArrangement::getStringWidth(motion::style::body(), text))) + 1; }
    juce::String title, detail;
    juce::TextButton done {"Done"};
    // It rises the last few pixels into place from the foot it sits on.
    motion::style::Flyout flyout {*this, motion::style::Flyout::From::below};
};
