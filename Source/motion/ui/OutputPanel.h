#pragma once

#include "../BeamOutput.h"
#include "MotionStyle.h"
#include "Chip.h"
#include "ScrubField.h"
#include "Sheet.h"
#include <functional>

namespace motion::ui::output {
// Outputs as the interface numbers them, from 1: "3" or "3–4".
inline juce::String range(int first, int count) {
    return count <= 1 ? juce::String(first + 1) : juce::String(first + 1) + juce::String::fromUTF8("\xe2\x80\x93") + juce::String(first + count);
}
// The scope signal's forms as the panel and the button name them.
inline juce::String formName(OutputMode mode) {
    switch (mode) {
        case OutputMode::xy: return "XY";
        case OutputMode::xyz: return "XYZ";
        case OutputMode::xyzInverted: return "XYZ, inverted Z";
        case OutputMode::xyrgb: return "XYRGB";
        case OutputMode::soundtrack: break;
    }
    return "Off";
}
// What an export of each is called: "Audio tracks", "Scope XY".
inline juce::String exportName(OutputMode mode) { return mode == OutputMode::soundtrack ? juce::String("Audio tracks") : "Scope " + formName(mode); }
inline juce::String signalName(BeamSignal signal) { return juce::String::charToString(static_cast<juce::juce_wchar>("XYZRGB"[indexOf(signal)])); }
inline juce::Colour soundColour() { return style::waveform(); }
inline juce::Colour beamColour() { return motion::style::accent(); }
// The scope signal's outputs: "3–4" in a row, else each in turn, "3, 4, 1".
inline juce::String beamOutputs(const OutputRouting& routing) {
    juce::StringArray each;
    auto inRow = true;
    const auto first = routing.outputOf(BeamSignal::x);
    for (const auto signal : beamSignals(routing.beam)) {
        inRow = inRow && routing.outputOf(signal) == first + each.size();
        each.add(juce::String(routing.outputOf(signal) + 1));
    }
    return inRow ? range(first, each.size()) : each.joinIntoString(", ");
}
inline juce::String beamSummary(const OutputRouting& routing) { return "Scope " + formName(routing.beam) + " " + beamOutputs(routing); }
// The routing in a few words: "Audio 1–2 · Scope XY 3–4".
inline juce::String summary(const OutputRouting& routing) {
    juce::StringArray parts;
    if (routing.soundOn()) { parts.add("Audio " + range(routing.sound, 2)); }
    if (routing.beamOn()) { parts.add(beamSummary(routing)); }
    return parts.isEmpty() ? juce::String("Nothing") : parts.joinIntoString(style::dot());
}
}

// The top bar's Output: what plays where on the interface, as a field that
// opens the Output panel.
class MotionOutputButton final : public juce::Button {
public:
    MotionOutputButton() : juce::Button("Output") {
        setTitle("Output");
        setTooltip("Where the project plays on your audio interface: its audio tracks, and the signal for a real oscilloscope");
    }
    // What it says changed, and with it how wide it wants to be.
    std::function<void()> onWidthChanged;
    // With no device open nothing plays, whatever the routing; nor do audio
    // tracks a project has none of.
    void setRouting(const motion::OutputRouting& value, bool deviceOpen, bool projectHasAudio) {
        if (value == routing && deviceOpen == open && projectHasAudio == hasAudio) { return; }
        routing = value;
        open = deviceOpen;
        hasAudio = projectHasAudio;
        setDescription(open ? motion::ui::output::summary(routing) : juce::String("No audio device"));
        repaint();
        if (onWidthChanged) { onWidthChanged(); }
    }
    // Short of room, the field drops its own name (its tooltip has it).
    void setLabelled(bool value) {
        if (labelled != value) {
            labelled = value;
            repaint();
        }
    }
    // As wide as what it says, with its name or not.
    int idealWidth(bool withLabel = true) const {
        using namespace motion::ui::output;
        const auto font = motion::style::body();
        const auto width = [&](const juce::String& text) { return static_cast<int>(std::ceil(juce::TextLayout::getStringWidth(font, text))) + 2; };
        // The insets paintButton keeps: 8 either side, and the chevron's 16.
        int needed = 8 + (withLabel ? width("Output") + 8 : 0) + 16 + 8;
        if (!open || (!routing.soundOn() && !routing.beamOn())) { return needed + width(open ? "Nothing" : "No audio device"); }
        if (routing.soundOn()) { needed += 12 + width(audioText()) + 10; }
        if (routing.beamOn()) { needed += 12 + width(beamSummary(routing)) + 10; }
        return needed;
    }
    void buttonStateChanged() override { fade.follow(*this); }
    // A field in the top bar beside search: its fill, and an edge that
    // brightens on hover.
    void paintButton(juce::Graphics& g, bool, bool down) override {
        using namespace motion::ui::output;
        const auto bounds = getLocalBounds().toFloat().reduced(.5f);
        g.setColour(osci::Colours::surfaceRaised().brighter(down ? .08f : 0.0f));
        g.fillRoundedRectangle(bounds, motion::style::radiusControl);
        const auto hover = fade.value();
        g.setColour(hasKeyboardFocus(true) ? motion::style::accent().withAlpha(.8f) : motion::style::hairline().interpolatedWith(osci::Colours::textMuted().withAlpha(.35f), hover));
        g.drawRoundedRectangle(bounds, motion::style::radiusControl, 1.0f);
        // Each part after its own colour's dot, as the panel's outputs show
        // them; short of room, the audio's name goes (its dot says it).
        auto area = getLocalBounds().reduced(8, 0).withTrimmedRight(16);
        g.setFont(motion::style::body());
        if (labelled) {
            const auto label = juce::String("Output");
            g.setColour(osci::Colours::textSubtle().interpolatedWith(osci::Colours::textMuted(), hover));
            g.drawText(label, area.removeFromLeft(static_cast<int>(std::ceil(juce::TextLayout::getStringWidth(g.getCurrentFont(), label))) + 2), juce::Justification::centredLeft, false);
            area.removeFromLeft(8);
        }
        const auto width = [&](const juce::String& text) { return static_cast<int>(std::ceil(juce::TextLayout::getStringWidth(g.getCurrentFont(), text))) + 2; };
        const auto beamText = beamSummary(routing);
        auto soundText = audioText();
        const auto needed = (routing.soundOn() ? 12 + width(soundText) : 0) + (routing.beamOn() ? 12 + width(beamText) : 0) + (routing.soundOn() && routing.beamOn() ? 10 : 0);
        if (needed > area.getWidth()) { soundText = range(routing.sound, 2); }
        const auto part = [&](juce::Colour colour, const juce::String& text) {
            auto slot = area.removeFromLeft(std::min(area.getWidth(), 12 + width(text)));
            g.setColour(colour);
            g.fillEllipse(slot.removeFromLeft(12).toFloat().withTrimmedRight(2).withSizeKeepingCentre(6, 6));
            g.setColour(osci::Colours::text().withAlpha(isEnabled() ? .9f : .4f));
            g.drawText(text, slot, juce::Justification::centredLeft, true);
            area.removeFromLeft(10);
        };
        if (open && routing.soundOn()) { part(soundColour().withMultipliedAlpha(hasAudio ? 1.0f : .3f), soundText); }
        if (open && routing.beamOn()) { part(beamColour(), beamText); }
        if (!open || (!routing.soundOn() && !routing.beamOn())) {
            // Nothing plays: said plainly, in red.
            g.setColour(motion::style::error());
            g.drawText(open ? "Nothing" : "No audio device", area, juce::Justification::centredLeft, true);
        }
        const auto centre = juce::Point<float>(static_cast<float>(getWidth()) - 12.0f, static_cast<float>(getHeight()) * .5f);
        juce::Path chevron;
        chevron.startNewSubPath(centre.x - 3.5f, centre.y - 1.75f);
        chevron.lineTo(centre.x, centre.y + 1.75f);
        chevron.lineTo(centre.x + 3.5f, centre.y - 1.75f);
        g.setColour(osci::Colours::text().withAlpha(.55f + .3f * hover));
        g.strokePath(chevron, juce::PathStrokeType(1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

private:
    juce::String audioText() const { return "Audio " + motion::ui::output::range(routing.sound, 2) + (hasAudio ? "" : " (none yet)"); }
    motion::OutputRouting routing;
    bool open = false, hasAudio = true, labelled = true;
    motion::style::Fade fade {*this};
};

namespace motion::ui {
// A delay either side of none, finer near the middle, where a double-click
// returns it. In microseconds.
class DelaySlider final : public juce::Slider {
public:
    DelaySlider() : juce::Slider(LinearHorizontal, NoTextBox) {
        juce::NormalisableRange<double> steps(-OutputRouting::longestDelay, OutputRouting::longestDelay, 1);
        steps.setSkewForCentre(0);
        steps.symmetricSkew = true;
        steps.skew = .5;
        setNormalisableRange(steps);
        setDoubleClickReturnValue(true, 0);
        setScrollWheelEnabled(false);
        // A slider refuses the keyboard otherwise, and a click on it would
        // hand the arrow keys to the panel's first list.
        setWantsKeyboardFocus(true);
    }
    // The arrow keys let go of: what they reached is to be kept.
    std::function<void()> onKeysEnd;
    // The arrow keys move it a microsecond, ten with Shift.
    bool keyPressed(const juce::KeyPress& key) override {
        const auto code = key.getKeyCode();
        const auto up = code == juce::KeyPress::rightKey || code == juce::KeyPress::upKey, down = code == juce::KeyPress::leftKey || code == juce::KeyPress::downKey;
        const auto modifiers = key.getModifiers();
        if ((!up && !down) || modifiers.isCommandDown() || modifiers.isCtrlDown() || modifiers.isAltDown()) { return false; }
        byKeyboard = moving = true;
        setValue(getValue() + (up ? 1 : -1) * (modifiers.isShiftDown() ? 10 : 1), juce::sendNotificationSync);
        repaint();
        return true;
    }
    bool keyStateChanged(bool isKeyDown) override {
        if (!isKeyDown) { finishKeys(); }
        return false;
    }
    void focusGained(FocusChangeType cause) override {
        byKeyboard = cause == focusChangedByTabKey;
        repaint();
    }
    void focusLost(FocusChangeType) override {
        finishKeys();
        repaint();
    }
    // Settles on none, and on round values further out.
    double snapValue(double value, DragMode mode) override {
        if (mode == notDragging) { return value; }
        if (std::abs(value) < 2) { return 0; }
        return std::abs(value) < 100 ? value : std::round(value / 5) * 5;
    }
    void paint(juce::Graphics& g) override {
        const auto middle = static_cast<float>(getHeight()) * .5f, none = getPositionOfValue(0), at = getPositionOfValue(getValue());
        const auto ends = juce::Range<float>(getPositionOfValue(getMinimum()), getPositionOfValue(getMaximum()));
        const auto bar = [&](juce::Range<float> across, juce::Colour colour) {
            g.setColour(colour);
            g.fillRoundedRectangle(across.getStart(), middle - 2, across.getLength(), 4, 2);
        };
        bar(ends, osci::Colours::veryDark());
        g.setColour(juce::Colours::white.withAlpha(.22f));
        g.fillRect(none - .5f, middle - 5, 1.0f, 10.0f);
        bar(juce::Range<float>::between(none, at), motion::style::accent());
        g.setColour(juce::Colour(0xfff2f2ee));
        g.fillEllipse(juce::Rectangle<float>(12, 12).withCentre({at, middle}));
        // Only when the keyboard is in use: a click needs no ring.
        if (hasKeyboardFocus(false) && byKeyboard) {
            g.setColour(motion::style::accent().withAlpha(.8f));
            g.drawEllipse(juce::Rectangle<float>(15, 15).withCentre({at, middle}), 1.0f);
        }
    }

private:
    void finishKeys() {
        if (!std::exchange(moving, false)) { return; }
        if (onKeysEnd) { onKeysEnd(); }
    }
    bool byKeyboard = false, moving = false;
};
}

// Where the project plays on the audio interface: its audio tracks on a pair
// of outputs, and each of the signals that draw it on a real oscilloscope or
// laser on any output, both, either or neither. Changes apply as they are
// made; a choice that moves something else says so in its list.
class MotionOutputPanel final : public motion::ui::Popover {
public:
    using Signal = motion::BeamSignal;
    struct Device {
        juce::String name;
        // The outputs' names, in order: the interface's own.
        juce::StringArray outputs;
        double sampleRate = 0;
        bool operator==(const Device&) const = default;
    };

    MotionOutputPanel(motion::OutputRouting current, Device interfaceUsed, bool projectHasAudio) : Popover("Output", "Done", "Close output"), routing(current), device(std::move(interfaceUsed)), hasAudio(projectHasAudio) {
        primary.onClick = [this] { if (onDone) { onDone(); } };
        // A click beside its controls would otherwise focus the first list,
        // and the next arrow key would move the audio.
        setMouseClickGrabsKeyboardFocus(false);
        for (auto* label : {&soundCaption, &beamCaption, &delayCaption, &pausedCaption}) {
            label->setFont(motion::style::body());
            label->setColour(juce::Label::textColourId, osci::Colours::textMuted());
            label->setBorderSize({});
        }
        const auto list = [](juce::ComboBox& box, const juce::String& name) {
            box.setName(name);
            box.setTitle(name);
        };
        list(sound, "Audio tracks outputs");
        list(form, "Scope signal form");
        sound.onChange = [this] {
            const auto next = motion::withSound(routing, sound.getSelectedId() <= 1 ? motion::OutputRouting::off : (sound.getSelectedId() - 2) * 2, outputs());
            apply(next, effectOnBeam(next));
        };
        form.onChange = [this] {
            const auto next = motion::withForm(routing, static_cast<motion::OutputMode>(form.getSelectedId() - 1), outputs());
            apply(next, effectOnSound(next));
        };
        for (std::size_t index = 0; index < rows.size(); ++index) {
            auto& row = rows[index];
            const auto signal = static_cast<Signal>(index);
            const auto name = motion::ui::output::signalName(signal);
            row.caption.setText(name, juce::dontSendNotification);
            row.caption.setFont(motion::style::heading());
            row.caption.setColour(juce::Label::textColourId, osci::Colours::text());
            row.caption.setBorderSize({});
            list(row.output, name + " output");
            row.output.onChange = [this, signal, &row] {
                const auto next = motion::withOutput(routing, signal, row.output.getSelectedId() - 1, outputs());
                apply(next, effectOnOthers(next, signal));
            };
            const auto word = juce::String(motion::isBrightness(signal) ? "Invert" : "Flip");
            row.turned.setButtonText(word);
            row.turned.setName(word + " " + name);
            row.turned.setTitle(word + " " + name);
            row.turned.setTooltip(motion::isBrightness(signal) ? "For a display that goes dark on a positive voltage"
                : signal == Signal::x ? "Mirrors the picture left to right on the scope; the Preview and exports stay as made"
                                      : "Mirrors the picture top to bottom on the scope; the Preview and exports stay as made");
            row.turned.onClick = [this, index, &row] {
                auto next = routing;
                next.flipped[index] = row.turned.getToggleState();
                apply(next);
            };
            for (auto* component : std::initializer_list<juce::Component*> {&row.caption, &row.output, &row.turned}) { addChildComponent(component); }
        }
        // Heard and seen as it is dragged; kept when let go.
        delay.setName("Brightness delay");
        delay.setTitle("Brightness delay");
        delay.setTooltip("Lines brightness up with X and Y, for a scope that shows bright tails or misses the ends of lines");
        delay.onValueChange = [this] { previewDelay(delay.getValue()); };
        delay.onDragEnd = [this] { apply(routing); };
        delay.onKeysEnd = [this] { apply(routing); };
        delayField.setName("Brightness delay value");
        delayField.setTitle("Brightness delay value");
        delayField.setSpec(delaySpec);
        delayField.setNotation({[](double value) { return delayText(juce::roundToInt(value)); }, [](const juce::String& text) { return delayFrom(text); },
            [](const juce::String& typed) { return motion::ui::typeInstead(typed, "Type a number, like 40"); }});
        delayField.onChange = [this](double value) { previewDelay(value); };
        delayField.onEnd = [this] { apply(routing); };
        delayField.onCommit = [this](double value) {
            previewDelay(value);
            apply(routing);
        };
        paused.onChange = [this](int index) {
            auto next = routing;
            next.silentWhenPaused = index == 1;
            apply(next);
        };
        settings.setButtonText("Audio settings...");
        settings.setName("Audio settings");
        settings.setTooltip("Choose the audio interface and its sample rate");
        motion::style::makeQuiet(settings);
        settings.onClick = [this] { if (onAudioSettings) { onAudioSettings(); } };
        note.setFont(motion::style::caption());
        note.setJustificationType(juce::Justification::topLeft);
        note.setBorderSize({});
        for (auto* component : std::initializer_list<juce::Component*> {&soundCaption, &soundHelp, &sound, &beamCaption, &beamHelp, &form, &settings, &note}) { addAndMakeVisible(component); }
        for (auto* component : std::initializer_list<juce::Component*> {&delayCaption, &delay, &delayField, &pausedCaption, &paused}) { addChildComponent(component); }
        rebuild();
    }

    // The device changed while open (one plugged in or out): the panel shows
    // it, and the routing the editor kept playable on it.
    // Opening more of the same device's outputs changes nothing here, so a
    // note saying what moved stays.
    void setDevice(Device next, motion::OutputRouting current) {
        if (next == device && current == routing) { return; }
        device = std::move(next);
        routing = current;
        rebuild();
    }

    // Asked to apply a routing: an error says why it couldn't (the panel then
    // shows the routing as it was). `onPreview` only plays it, mid-drag.
    std::function<juce::Result(motion::OutputRouting)> onChange;
    std::function<void(motion::OutputRouting)> onPreview;
    std::function<void()> onAudioSettings, onDone;

    void paint(juce::Graphics& g) override {
        Popover::paint(g);
        // Each part's colour, as the top bar shows it; dim while nothing of
        // it is playing.
        using namespace motion::ui::output;
        const auto dot = [&](juce::Label& caption, juce::Colour colour, bool on) {
            if (!caption.isVisible()) { return; }
            g.setColour(colour.withAlpha(on ? 1.0f : .3f));
            g.fillEllipse(juce::Rectangle<float>(6, 6).withCentre({static_cast<float>(caption.getX() - dotSpace) + 3.0f, static_cast<float>(caption.getBounds().getCentreY())}));
        };
        dot(soundCaption, soundColour(), routing.soundOn() && hasAudio);
        dot(beamCaption, beamColour(), routing.beamOn());
    }

    // What to do first, opened for a task (connecting a scope): said at its
    // foot until the scope signal is on, when the panel's own hints take over.
    void setGuide(const juce::String& text) {
        guide = text;
        rebuild();
    }

protected:
    void layoutBody(juce::Rectangle<int> area) override {
        if (outputs() > 0) {
            // Captions clear of the colour dots painted at their left.
            const auto nextRow = [&](juce::Component& name, osci::HelpMark* help = nullptr) {
                auto line = area.removeFromTop(row);
                area.removeFromTop(rowGap);
                auto left = line.removeFromLeft(nameWidth).withTrimmedLeft(dotSpace);
                if (help != nullptr) { help->setBounds(left.removeFromRight(osci::HelpMark::room)); }
                name.setBounds(left);
                return line;
            };
            sound.setBounds(nextRow(soundCaption, &soundHelp));
            form.setBounds(nextRow(beamCaption, &beamHelp));
            for (const auto signal : motion::beamSignals(routing.beam)) {
                auto& signalRow = rows[motion::indexOf(signal)];
                auto line = nextRow(signalRow.caption);
                signalRow.turned.setBounds(line.removeFromRight(60));
                line.removeFromRight(6);
                signalRow.output.setBounds(line);
            }
            if (delay.isVisible()) {
                auto line = nextRow(delayCaption);
                delayField.setBounds(line.removeFromRight(96));
                line.removeFromRight(6);
                // Its track keeps clear of its ends, for the thumb: only by half that here.
                delay.setBounds(line.expanded(6, 0));
            }
            if (paused.isVisible()) { paused.setBounds(nextRow(pausedCaption)); }
            area.removeFromTop(noteGap - rowGap);
        }
        note.setBounds(area.removeFromTop(noteHeight));
    }
    void resized() override {
        Popover::resized();
        // Audio settings sits in the footer, left of Done.
        // Its words line up with the heading above; its shape shows on hover.
        auto footer = getLocalBounds().reduced(inset).removeFromBottom(footerHeight);
        const auto words = juce::roundToInt(juce::TextLayout::getStringWidth(motion::style::body(), settings.getButtonText()));
        settings.setBounds(footer.withWidth(words + 20).translated(-10, 0));
    }

private:
    static constexpr int noteHeight = 30, noteGap = 10, dotSpace = 12, nameWidth = 110;
    static constexpr motion::PropertySpec delaySpec {"brightnessDelay", "Brightness delay", "", "", -motion::OutputRouting::longestDelay, motion::OutputRouting::longestDelay, 0, 1, 0, ""};

    int outputs() const { return device.outputs.size(); }
    // By number, then what the interface calls it; "Output 5" for one it
    // only numbers ("5", "channel 5", "Output Channel 5").
    juce::String outputName(int output) const {
        const auto number = juce::String(output + 1);
        const auto name = device.outputs[output].trim();
        const auto rest = name.endsWith(number) ? name.dropLastCharacters(number.length()).trim() : name;
        const auto plain = juce::StringArray {"", "output", "channel", "output channel"}.contains(rest, true);
        return plain ? "Output " + number : number + "  " + name;
    }
    static juce::String micro() { return juce::String::fromUTF8(" \xc2\xb5s"); }
    static juce::String delayText(int value) { return juce::String(std::abs(value)) + micro() + (value == 0 ? "" : value < 0 ? " earlier" : " later"); }
    // "40", "-40", "40 earlier".
    static std::optional<double> delayFrom(const juce::String& text) {
        const auto value = motion::ui::parseNumber(text.retainCharacters("+-.,0123456789"));
        return value.has_value() && text.containsIgnoreCase("earl") ? -std::abs(*value) : value;
    }
    void previewDelay(double value) {
        routing.brightnessDelay = juce::roundToInt(value);
        delay.setValue(value, juce::dontSendNotification);
        delayField.setValue(value);
        if (onPreview) { onPreview(routing); }
    }

    // What a choice does to something else: a word or two beside it in its
    // list, and a sentence once chosen.
    struct Effect {
        juce::String aside, said;
    };
    Effect effectOnSound(const motion::OutputRouting& next) const {
        if (next.sound == routing.sound) { return {}; }
        const auto pair = motion::ui::output::range(next.sound, 2);
        if (next.soundOn()) { return {"moves audio to " + pair, "The audio tracks moved to outputs " + pair + " to make room."}; }
        return {"turns audio off", "The audio tracks are off: they need a pair of outputs, and none is free."};
    }
    Effect effectOnBeam(const motion::OutputRouting& next) const {
        if (!next.beamOn() && routing.beamOn()) { return {"turns scope off", "The scope signal is off: too few outputs are free beside the audio tracks."}; }
        if (next.beam != routing.beam) {
            const auto lost = juce::String(routing.beam == motion::OutputMode::xyrgb ? "colour" : "brightness");
            return {"turns " + lost + " off", "The scope plays X and Y alone: too few outputs are free for " + lost + "."};
        }
        if (next.outputs != routing.outputs) { return {"moves scope", "The scope signal moved to outputs " + motion::ui::output::beamOutputs(next) + " to make room."}; }
        return {};
    }
    Effect effectOnOthers(const motion::OutputRouting& next, Signal chosen) const {
        for (const auto signal : motion::beamSignals(next.beam)) {
            if (signal == chosen || next.outputOf(signal) == routing.outputOf(signal)) { continue; }
            const auto name = motion::ui::output::signalName(signal);
            return {"swaps with " + name, name + " moved to output " + juce::String(next.outputOf(signal) + 1) + "."};
        }
        return effectOnSound(next);
    }
    static juce::String inBrackets(const juce::String& text) { return text.isEmpty() ? juce::String() : "  (" + text + ")"; }

    void apply(const motion::OutputRouting& next, const Effect& effect = {}) {
        const auto result = onChange ? onChange(next) : juce::Result::ok();
        if (result.wasOk()) { routing = next; }
        rebuild(result.getErrorMessage(), result.wasOk() ? effect.said : juce::String());
    }

    // The choices as the routing and the device allow: one that moves
    // something else says so, and a form the device has too few outputs for
    // says how many it needs.
    void rebuild(const juce::String& error = {}, const juce::String& moved = {}) {
        using namespace motion::ui::output;
        const auto open = outputs() > 0;
        detail = device.name + (open && device.sampleRate > 0 ? motion::style::dot() + motion::style::kilohertz(device.sampleRate) : juce::String());
        for (auto* component : std::initializer_list<juce::Component*> {&soundCaption, &soundHelp, &sound, &beamCaption, &beamHelp, &form}) { component->setVisible(open); }
        sound.clear(juce::dontSendNotification);
        sound.addItem("Off", 1);
        for (int first = 0; first + 2 <= outputs(); first += 2) {
            sound.addItem("Outputs " + range(first, 2) + inBrackets(effectOnBeam(motion::withSound(routing, first, outputs())).aside), first / 2 + 2);
        }
        sound.setSelectedId(routing.soundOn() ? routing.sound / 2 + 2 : 1, juce::dontSendNotification);
        form.clear(juce::dontSendNotification);
        for (const auto& [mode, what] : std::initializer_list<std::pair<motion::OutputMode, const char*>> {{motion::OutputMode::soundtrack, ""}, {motion::OutputMode::xy, ""}, {motion::OutputMode::xyz, " with brightness"}, {motion::OutputMode::xyrgb, " with colour"}}) {
            const auto needed = motion::beamOutputChannels(mode);
            const auto id = static_cast<int>(mode) + 1;
            const auto aside = needed > outputs() ? "needs " + juce::String(needed) + " outputs" : effectOnSound(motion::withForm(routing, mode, outputs())).aside;
            form.addItem(formName(mode) + what + inBrackets(aside), id);
            form.setItemEnabled(id, needed <= outputs());
        }
        form.setSelectedId(static_cast<int>(routing.beam) + 1, juce::dontSendNotification);
        const auto signals = motion::beamSignals(routing.beam);
        for (std::size_t index = 0; index < rows.size(); ++index) {
            auto& signalRow = rows[index];
            const auto signal = static_cast<Signal>(index);
            const auto shown = open && std::find(signals.begin(), signals.end(), signal) != signals.end();
            for (auto* component : std::initializer_list<juce::Component*> {&signalRow.caption, &signalRow.output, &signalRow.turned}) { component->setVisible(shown); }
            signalRow.turned.setToggleState(routing.flipped[index], juce::dontSendNotification);
            if (!shown) { continue; }
            signalRow.output.clear(juce::dontSendNotification);
            for (int output = 0; output < outputs(); ++output) {
                const auto aside = output == routing.outputOf(signal) ? juce::String() : effectOnOthers(motion::withOutput(routing, signal, output, outputs()), signal).aside;
                signalRow.output.addItem(outputName(output) + inBrackets(aside), output + 1);
            }
            signalRow.output.setSelectedId(routing.outputOf(signal) + 1, juce::dontSendNotification);
        }
        const auto bright = open && signals.size() > 2;
        delayCaption.setText(routing.beam == motion::OutputMode::xyrgb ? "RGB delay" : "Z delay", juce::dontSendNotification);
        for (auto* component : std::initializer_list<juce::Component*> {&delayCaption, &delay, &delayField}) { component->setVisible(bright); }
        delay.setValue(routing.brightnessDelay, juce::dontSendNotification);
        delayField.setValue(routing.brightnessDelay);
        for (auto* component : std::initializer_list<juce::Component*> {&pausedCaption, &paused}) { component->setVisible(open && routing.beamOn()); }
        paused.setSelected(routing.silentWhenPaused ? 1 : 0);
        note.setColour(juce::Label::textColourId, error.isNotEmpty() ? motion::style::error() : osci::Colours::textMuted());
        note.setText(error.isNotEmpty() ? error : moved.isNotEmpty() ? moved : explain(), juce::dontSendNotification);
        const auto lines = !open ? 0 : 2 + static_cast<int>(signals.size()) + (bright ? 1 : 0) + (routing.beamOn() ? 1 : 0);
        const auto height = lines == 0 ? heightFor(0, noteHeight) : heightFor(lines, noteGap + noteHeight);
        if (getHeight() != height) {
            setSize(widthFor(324), height);
        } else {
            resized();
        }
        repaint();
    }

    // What the panel can't show by itself.
    juce::String explain() const {
        if (outputs() <= 0) { return "Connect an audio interface, or choose one in Audio settings."; }
        if (guide.isNotEmpty() && !routing.beamOn()) { return guide; }
        if (motion::beamSignals(routing.beam).size() > 2) { return "Brightness needs a DC-coupled interface: through AC-coupled outputs the picture drifts and its light flickers."; }
        if (routing.beamOn()) { return "Connect X to the scope's horizontal input and Y to its vertical one, in XY mode."; }
        if (!routing.soundOn()) { return "Nothing plays. Turn on the audio tracks, or the scope signal."; }
        if (!hasAudio) { return "There are no audio tracks in the timeline yet, so nothing plays. To hear the picture itself, turn on the scope signal."; }
        return {};
    }

    struct SignalRow {
        juce::Label caption;
        juce::ComboBox output;
        motion::ui::Chip turned {""};
    };

    motion::OutputRouting routing;
    Device device;
    bool hasAudio;
    juce::String guide;
    juce::Label soundCaption {"Audio tracks caption", "Audio tracks"}, beamCaption {"Scope signal caption", "Scope signal"}, delayCaption {"Brightness delay caption", "Z delay"}, pausedCaption {"When paused caption", "When paused"}, note;
    osci::HelpMark soundHelp {"Audio tracks", "The music and sounds in your timeline, for speakers or headphones."};
    osci::HelpMark beamHelp {"Scope signal", "The picture itself, as a signal that draws it on an oscilloscope or laser. Through speakers it sounds like a buzz."};
    juce::ComboBox sound, form;
    std::array<SignalRow, motion::beamSignalCount> rows;
    motion::ui::DelaySlider delay;
    motion::ui::ScrubField delayField;
    motion::ui::SegmentedControl paused {"When paused", {"Keep playing", "Silent"}};
    juce::TextButton settings;
};
