#pragma once

#include "MotionStyle.h"

namespace motion::ui {
// A choice among a few options shown at once (Outlines | Scanlines). The
// chosen segment is a raised neutral tab, not the accent: green stays for
// selection and the one primary action.
class SegmentedControl final : public juce::Component, public juce::SettableTooltipClient {
public:
    SegmentedControl(const juce::String& name, juce::StringArray options) : labels(std::move(options)) {
        setName(name);
        setTitle(name);
        setWantsKeyboardFocus(true);
    }

    std::function<void(int)> onChange;
    // What each segment does, said of the one under the pointer.
    void explain(juce::StringArray each) { explanations = std::move(each); }
    juce::String getTooltip() override {
        return explanations.isEmpty() ? SettableTooltipClient::getTooltip() : explanations[segmentAt(getMouseXYRelative().x)];
    }
    int getSelected() const { return selected; }
    void setSelected(int index, juce::NotificationType notification = juce::dontSendNotification) {
        index = std::clamp(index, 0, labels.size() - 1);
        if (index == selected) { return; }
        previous = selected;
        selected = index;
        // The chosen segment's fill glides to it, and the wash leaves it.
        chosen.aim(segmentBounds(selected).toFloat());
        pointer.aim(std::nullopt);
        repaint();
        if (notification != juce::dontSendNotification && onChange) { onChange(selected); }
    }
    int preferredWidth() const {
        // Segments are equal, each as wide as the widest label needs.
        auto widest = 0;
        for (int index = 0; index < labels.size(); ++index) { widest = std::max(widest, labelWidth(index)); }
        return labels.size() * (widest + 2 * padding()) + 2 * inset;
    }

    void paint(juce::Graphics& g) override {
        const auto bounds = getLocalBounds().toFloat();
        g.setColour(fill);
        g.fillRoundedRectangle(bounds, style::radiusControl);
        // The wash under the pointer and the chosen segment's fill glide
        // between segments; the names ease with them.
        if (pointer.alpha() > 0.0f && isEnabled()) {
            g.setColour(style::hoverFill().withMultipliedAlpha(pointer.alpha()));
            g.fillRoundedRectangle(pointer.bounds(), style::radiusSmall);
        }
        const auto pill = chosen.bounds();
        // Disabled, the choice still shows, faintly, with no edge to press.
        if (!isEnabled()) {
            g.setColour(style::hoverFill());
            g.fillRoundedRectangle(pill, style::radiusSmall);
        } else {
            g.setColour(osci::Colours::surfaceRaised().brighter(.12f));
            g.fillRoundedRectangle(pill, style::radiusSmall);
            g.setColour(style::hairline());
            g.drawRoundedRectangle(pill.reduced(.5f), style::radiusSmall, 1.0f);
        }
        const auto over = isMouseOver(true) ? segmentAt(getMouseXYRelative().x) : -1;
        for (int index = 0; index < labels.size(); ++index) {
            const auto segment = segmentBounds(index).toFloat();
            g.setFont(compact ? style::caption() : style::body());
            // Lit as far as the chosen fill covers it.
            const auto passes = index != selected && index != previous;
            const auto on = segment.getWidth() > 0.0f && !passes ? segment.getIntersection(pill).getWidth() / segment.getWidth() : 0.0f;
            const auto hover = osci::HoverFade::amount(*this, index == over && isEnabled(), index);
            const auto alpha = !isEnabled() ? (index == selected ? .5f : .25f) : juce::jmin(1.0f, .62f + .28f * hover + .38f * on);
            g.setColour(osci::Colours::text().withAlpha(alpha));
            g.drawText(labels[index], segment, juce::Justification::centred, true);
        }
        // Only when reached by Tab: a click needs no ring.
        if (hasKeyboardFocus(false) && keyboardFocus) {
            g.setColour(style::accent().withAlpha(.6f));
            g.drawRoundedRectangle(bounds.reduced(.5f), style::radiusControl, 1.0f);
        }
    }
    void resized() override {
        chosen.snap(segmentBounds(selected).toFloat());
        pointer.snap(std::nullopt);
    }
    void mouseEnter(const juce::MouseEvent& event) override { pointAt(event.x); }
    void mouseMove(const juce::MouseEvent& event) override { pointAt(event.x); }
    void mouseExit(const juce::MouseEvent&) override {
        pointer.aim(std::nullopt);
        repaint();
    }
    void enablementChanged() override { repaint(); }
    void focusGained(FocusChangeType cause) override {
        keyboardFocus = cause == focusChangedByTabKey;
        repaint();
    }
    void focusLost(FocusChangeType) override { repaint(); }
    void mouseDown(const juce::MouseEvent& event) override {
        if (!isEnabled()) { return; }
        const auto index = segmentAt(event.x);
        if (index >= 0) { setSelected(index, juce::sendNotification); }
    }
    bool keyPressed(const juce::KeyPress& key) override {
        if (!isEnabled()) { return false; }
        keyboardFocus = true;
        if (key.getKeyCode() == juce::KeyPress::leftKey) { setSelected(selected - 1, juce::sendNotification); return true; }
        if (key.getKeyCode() == juce::KeyPress::rightKey) { setSelected(selected + 1, juce::sendNotification); return true; }
        return false;
    }
    // Fields recess into the panel they sit on; dialogs sit on a darker one.
    juce::Colour fill = osci::Colours::veryDark();
    // Many short options (six presets in a narrow column) read in captions.
    bool compact = false;

    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override {
        // Read and set as text, like a combo box.
        struct Value final : juce::AccessibilityTextValueInterface {
            explicit Value(SegmentedControl& owner) : control(owner) {}
            bool isReadOnly() const override { return false; }
            juce::String getCurrentValueAsString() const override { return control.labels[control.selected]; }
            void setValueAsString(const juce::String& text) override {
                const auto index = control.labels.indexOf(text, true);
                if (index >= 0) { control.setSelected(index, juce::sendNotification); }
            }
            SegmentedControl& control;
        };
        return std::make_unique<juce::AccessibilityHandler>(*this, juce::AccessibilityRole::comboBox, juce::AccessibilityActions(),
            juce::AccessibilityHandler::Interfaces {std::make_unique<Value>(*this)});
    }

private:
    void pointAt(int x) {
        const auto index = segmentAt(x);
        // No wash on the chosen segment: its own fill already says it.
        pointer.aim(index >= 0 && index != selected ? std::optional(segmentBounds(index).toFloat()) : std::nullopt);
        repaint();
    }
    osci::Glide chosen {*this}, pointer {*this};
    bool keyboardFocus = false;
    // The segment the fill is leaving, lit as it goes.
    int previous = -1;
    static constexpr int inset = 2, segmentPadding = 12;
    int padding() const { return compact ? segmentPadding / 2 + 2 : segmentPadding; }
    int labelWidth(int index) const {
        const auto font = compact ? style::caption() : style::body();
        return juce::roundToInt(std::ceil(juce::TextLayout::getStringWidth(font, labels[index])));
    }
    // Where segment `index` ends, as a share of the inner width. Equal
    // segments while every label fits in one; narrower than that, each label
    // gets its own width plus an equal share of what's left, so a long label
    // ("Fit to screen") isn't cut while a short one has room to spare.
    float segmentEnd(int index) const {
        const auto count = labels.size();
        auto widest = 0, total = 0;
        for (int each = 0; each < count; ++each) {
            widest = std::max(widest, labelWidth(each));
            total += labelWidth(each);
        }
        const auto inner = static_cast<float>(getWidth() - 2 * inset);
        if (inner / static_cast<float>(count) >= static_cast<float>(widest + 2 * padding()) || inner <= static_cast<float>(total)) {
            return inner * static_cast<float>(index + 1) / static_cast<float>(count);
        }
        auto before = 0;
        for (int each = 0; each <= index; ++each) { before += labelWidth(each); }
        return static_cast<float>(before) + (inner - static_cast<float>(total)) * static_cast<float>(index + 1) / static_cast<float>(count);
    }
    juce::Rectangle<int> segmentBounds(int index) const {
        const auto area = getLocalBounds().reduced(inset);
        const auto left = area.getX() + (index == 0 ? 0 : juce::roundToInt(segmentEnd(index - 1)));
        const auto right = area.getX() + juce::roundToInt(segmentEnd(index));
        return {left, area.getY(), right - left, area.getHeight()};
    }
    int segmentAt(int x) const {
        for (int index = 0; index < labels.size(); ++index) {
            if (x < segmentBounds(index).getRight()) { return index; }
        }
        return labels.size() - 1;
    }
    juce::StringArray labels, explanations;
    int selected = 0;
};

// An on/off setting in a form: a small pill whose knob slides across, lit in
// the accent when on.
class Switch final : public juce::Button {
public:
    explicit Switch(const juce::String& name) : juce::Button(name) {
        setClickingTogglesState(true);
        setTitle(name);
        slide.setValueChangedCallback([this](float) { repaint(); });
    }
    static constexpr int width = 28, height = 16;
    void buttonStateChanged() override { fade.follow(*this); }
    void clicked() override { slide.animateTo(getToggleState(), 140, juce::Easings::createEaseOut()); }
    void paintButton(juce::Graphics& g, bool, bool) override {
        if (slide.getTargetState() != getToggleState()) { slide.snapTo(getToggleState()); }
        const auto pill = getLocalBounds().toFloat().withSizeKeepingCentre(static_cast<float>(width), static_cast<float>(height));
        const auto on = slide.getProgress();
        const auto off = osci::Colours::surfaceRaised().brighter(.25f + .15f * fade.value());
        // On is a light track with a dark knob: green stays for selection.
        g.setColour(off.interpolatedWith(osci::Colours::text().withAlpha(.85f), on).withMultipliedAlpha(isEnabled() ? 1.0f : .45f));
        g.fillRoundedRectangle(pill, pill.getHeight() * .5f);
        const auto knob = pill.getHeight() - 4.0f;
        const auto x = pill.getX() + 2.0f + (pill.getWidth() - 4.0f - knob) * on;
        // Off, the knob is a muted grey, so only a switch that is on is lit.
        g.setColour(osci::Colours::textMuted().interpolatedWith(osci::Colours::veryDark(), on).withAlpha(isEnabled() ? .95f : .5f));
        g.fillEllipse(x, pill.getY() + 2.0f, knob, knob);
    }
private:
    style::Fade fade {*this};
    osci::ToggleAnimationController slide {this};
};
}

// Record, with the red dot every recorder uses before its name: how a live
// picture or Blender source starts a capture.
class MotionRecordButton final : public juce::TextButton {
public:
    static constexpr int inset = 10, dot = 8, gap = 6;
    int bestWidth() { return inset + dot + gap + juce::roundToInt(std::ceil(juce::TextLayout::getStringWidth(motion::style::buttonFont(*this), getButtonText()))) + inset; }
    void paintButton(juce::Graphics& g, bool highlighted, bool down) override {
        getLookAndFeel().drawButtonBackground(g, *this, findColour(buttonColourId), highlighted, down);
        // Its dot and word together in the middle, however wide it is.
        auto area = getLocalBounds().withSizeKeepingCentre(std::min(getWidth(), bestWidth()), getHeight()).reduced(inset, 0);
        const auto alpha = isEnabled() ? 1.0f : .4f;
        g.setColour(motion::style::error().withMultipliedAlpha(alpha));
        g.fillEllipse(area.removeFromLeft(dot).withSizeKeepingCentre(dot, dot).toFloat());
        area.removeFromLeft(gap);
        g.setColour(osci::Colours::text().withMultipliedAlpha(isEnabled() ? 1.0f : .5f));
        g.setFont(motion::style::buttonFont(*this));
        g.drawText(getButtonText(), area, juce::Justification::centredLeft, false);
    }
};
