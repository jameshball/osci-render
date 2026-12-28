#pragma once

#include "../MotionProcessor.h"
#include "FormControls.h"
#include "MotionStyle.h"
#include "ScrubField.h"
#include <functional>

// What a live picture draws, as Output is in the top bar: a dot for how it is
// arriving, its name, and a chevron to choose another. With nothing to choose
// it is only words.
class MotionLivePictureButton final : public juce::Button {
public:
    explicit MotionLivePictureButton(const juce::String& name = "Live picture") : juce::Button(name) {}
    void show(juce::Colour dotColour, const juce::String& text, const juce::String& detail, bool quiet, bool chooses) {
        if (dot == dotColour && getButtonText() == text && more == detail && dim == quiet && choosable == chooses) { return; }
        dot = dotColour;
        more = detail;
        dim = quiet;
        choosable = chooses;
        setButtonText(text);
        const auto whole = detail.isEmpty() ? text : text + motion::style::dot() + detail;
        setTitle(whole);
        // Said again only where it's cut short.
        setTooltip(juce::TextLayout::getStringWidth(motion::style::body(), whole) > static_cast<float>(getWidth() - 48) ? whole : juce::String());
        setInterceptsMouseClicks(chooses, chooses);
        setWantsKeyboardFocus(chooses);
        repaint();
    }
    void buttonStateChanged() override { fade.follow(*this); }
    void paintButton(juce::Graphics& g, bool, bool down) override {
        auto area = getLocalBounds();
        if (choosable) {
            const auto fill = motion::style::fieldFill(*this);
            g.setColour(fill.interpolatedWith(osci::Colours::surfaceRaised(), .5f * fade.value()).brighter(down ? .05f : 0.0f));
            g.fillRoundedRectangle(area.toFloat(), motion::style::radiusControl);
            if (hasKeyboardFocus(true)) {
                g.setColour(motion::style::accent().withAlpha(.8f));
                g.drawRoundedRectangle(area.toFloat().reduced(.5f), motion::style::radiusControl, 1.0f);
            }
            auto chevron = area.removeFromRight(20).toFloat().withSizeKeepingCentre(8, 4);
            juce::Path path;
            path.startNewSubPath(chevron.getTopLeft());
            path.lineTo(chevron.getCentreX(), chevron.getBottom());
            path.lineTo(chevron.getTopRight());
            g.setColour(osci::Colours::textMuted());
            g.strokePath(path, juce::PathStrokeType(1.3f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }
        area.removeFromLeft(8);
        if (!dot.isTransparent()) {
            g.setColour(dot);
            g.fillEllipse(area.removeFromLeft(6).toFloat().withSizeKeepingCentre(6, 6));
            area.removeFromLeft(6);
        }
        g.setFont(motion::style::body());
        const auto width = [&](const juce::String& text) { return static_cast<int>(std::ceil(juce::TextLayout::getStringWidth(g.getCurrentFont(), text))) + 2; };
        const auto after = more.isEmpty() ? juce::String() : motion::style::dot() + more;
        // Short of room, the name gives way: what's wrong is the news.
        const auto nameWidth = std::min(width(getButtonText()), std::max(0, area.getWidth() - (after.isEmpty() ? 0 : width(after))));
        g.setColour(dim ? osci::Colours::textMuted() : osci::Colours::text());
        g.drawText(getButtonText(), area.removeFromLeft(nameWidth), juce::Justification::centredLeft, true);
        g.setColour(osci::Colours::textMuted());
        g.drawText(after, area, juce::Justification::centredLeft, true);
    }

private:
    juce::Colour dot;
    juce::String more;
    bool dim = false, choosable = false;
    motion::style::Fade fade {*this};
};

// How loud a live sound is now, as a thin bar that falls slowly from its
// loudest: enough to see that it hears you.
class MotionLiveLevel final : public juce::Component, private juce::Timer {
public:
    MotionLiveLevel() {
        setName("Live sound level");
        setInterceptsMouseClicks(false, false);
    }
    std::function<float()> level;
    void visibilityChanged() override {
        if (isVisible()) { startTimerHz(30); } else { stopTimer(); }
    }
    void paint(juce::Graphics& g) override {
        const auto area = getLocalBounds().toFloat().withSizeKeepingCentre(static_cast<float>(getWidth()), 4);
        g.setColour(osci::Colours::textMuted().withAlpha(.25f));
        g.fillRoundedRectangle(area, 2);
        if (shown <= 0) { return; }
        g.setColour(motion::style::accent());
        g.fillRoundedRectangle(area.withWidth(std::max(4.0f, area.getWidth() * shown)), 2);
    }

private:
    void timerCallback() override {
        const auto next = motion::style::levelShown(level ? level() : 0.0f, shown);
        if (std::abs(next - shown) < .002f) { return; }
        shown = next;
        repaint();
    }
    float shown = 0;
};

// A selected clip's live source, under its timing in Properties: how it is
// arriving, and capture to a portable recording, which export needs. A
// Blender source also has the port it listens on, what it shows when
// Blender goes away, and a switch to listen. A webcam or shared picture is a
// line that says which and how it is, and under it what can be done; its
// trace follows, in the source settings below.
class MotionLiveSourcePanel final : public juce::Component, private juce::Timer {
public:
    // A webcam or shared picture as it is now.
    struct Picture {
        enum class Is { live, waiting, off, problem };
        Is is = Is::off;
        juce::String name, detail;
        // Whether its line opens a menu of others.
        bool chooses = true;
        // Turned off or on (a webcam); recorded; or allowed, in the
        // system's settings.
        bool turnsOff = false, turnsOn = false, records = false, allows = false;
        // A sound that is coming in: its line shows how loud.
        bool hears = false;
        // Which of a sound card's inputs are listened to ("3–4"), where it has
        // more than one.
        juce::String inputs;
    };
    // Another it could draw.
    struct Choice {
        juce::String name;
        bool chosen = false;
        std::function<void()> choose;
    };

    explicit MotionLiveSourcePanel(MotionProcessor& owner) : processor(owner) {
        setName("Live source inspector");
        motion::style::inspector::styleHeading(title, {});
        addAndMakeVisible(title);
        for (auto* label : {&status}) {
            label->setFont(motion::style::caption());
            label->setBorderSize({});
            label->setJustificationType(juce::Justification::centredLeft);
            addAndMakeVisible(label);
        }
        status.setName("Live source status");
        for (auto [caption, text] : {std::pair {&portCaption, "Port"}, std::pair {&policyCaption, "On disconnect"}, std::pair {&listenCaption, "Listen"}, std::pair {&captureCaption, "Capture"}}) {
            motion::style::inspector::styleCaption(*caption, text);
            caption->setBorderSize({});
            addChildComponent(caption);
        }
        port.setName("Blender port");
        port.setTitle("Blender port");
        port.setSpec(portSpec);
        port.setTooltip("Use the same port in Blender's osci-render add-on");
        port.onCommit = [this](double) { applyBlender(); };
        port.onEnd = [this] { applyBlender(); };
        addChildComponent(port);
        policy.setTooltip("When Blender stops sending: keep its last frame (Freeze), or draw nothing (Blank)");
        policy.onChange = [this](int) { applyBlender(); };
        addChildComponent(policy);
        listen.setTooltip("Listen for Blender's osci-render add-on on this port");
        listen.onClick = [this] {
            const auto* asset = liveAsset();
            if (asset != nullptr && onListen) { onListen(asset->id, listen.getToggleState()); }
            refresh();
        };
        addChildComponent(listen);
        record.setButtonText("Record");
        record.setName("Record live source");
        record.setTitle("Record live source");
        keep.setButtonText("Stop and keep");
        keep.setName("Stop and keep");
        keep.setTitle("Stop and keep");
        keep.setTooltip("Stop recording, and add what was recorded to Sources");
        discard.setButtonText("Discard");
        discard.setName("Discard recording");
        discard.setTitle("Discard recording");
        motion::style::makeQuiet(discard, true);
        for (auto* button : std::initializer_list<juce::Button*> {&record, &keep}) {
            button->onClick = [this] {
                const auto* asset = liveAsset();
                if (asset != nullptr && onRecord) { onRecord(asset->id); }
                refresh();
            };
        }
        discard.onClick = [this] {
            const auto* asset = liveAsset();
            if (asset != nullptr && onDiscard) { onDiscard(asset->id); }
            refresh();
        };
        for (auto* button : std::initializer_list<juce::Component*> {&record, &keep, &discard}) { addChildComponent(button); }
        picture.setName("Live picture");
        picture.onClick = [this] { choosePicture(); };
        addChildComponent(picture);
        level.level = [this] {
            const auto* asset = liveAsset();
            return asset != nullptr && levelOf ? levelOf(asset->id) : 0.0f;
        };
        addChildComponent(level);
        motion::style::inspector::styleCaption(inputsCaption, "Inputs");
        inputsCaption.setBorderSize({});
        addChildComponent(inputsCaption);
        inputs.onClick = [this] {
            const auto* asset = liveAsset();
            if (asset != nullptr && onChooseInputs) { onChooseInputs(asset->id, inputs); }
        };
        addChildComponent(inputs);
        turn.setName("Turn live source on or off");
        turn.onClick = [this] {
            const auto* asset = liveAsset();
            if (asset != nullptr && shown.allows && onAllow) {
                onAllow(asset->id);
            } else if (asset != nullptr && onTurn) {
                onTurn(asset->id, shown.turnsOn);
            }
            refresh();
        };
        addChildComponent(turn);
    }

    // How the source is arriving, whether it listens or records, and why a
    // capture stopped taking frames.
    std::function<juce::String(motion::Id)> statusOf, captureErrorOf;
    std::function<bool(motion::Id)> listening, capturing;
    std::function<void(motion::Id, bool)> onListen;
    std::function<void(motion::Id)> onRecord, onDiscard;
    // The names of all that Record would record together, this one first.
    std::function<juce::StringArray(motion::Id)> recordsWith;
    std::function<void(motion::Id, motion::BlenderSourceSettings)> onBlenderSettings;
    std::function<void()> onHeightChanged;
    // A webcam's or shared picture's: how it is, what else it could draw,
    // turning it on or off, and the system's settings for cameras.
    std::function<Picture(motion::Id)> pictureOf;
    std::function<std::vector<Choice>(motion::Id)> choicesOf;
    std::function<void(motion::Id, bool)> onTurn;
    std::function<void(motion::Id)> onAllow;
    // Opens the inputs of its sound card to choose from, at a button.
    std::function<void(motion::Id, juce::Component&)> onChooseInputs;
    // How loud a live sound has been since last asked.
    std::function<float(motion::Id)> levelOf;

    void setSelection(motion::Id clip) {
        selected = clip;
        refresh();
    }
    int preferredHeight() const {
        const auto* asset = liveAsset();
        if (asset == nullptr) { return 0; }
        if (!blender(*asset)) { return motion::style::inspector::headingHeight + motion::style::gap + (1 + (hasActions() ? 1 : 0) + (hasInputs() ? 1 : 0)) * motion::style::inspector::row + 4; }
        constexpr int rows = 4;
        return motion::style::inspector::headingHeight + statusHeight + rows * motion::style::inspector::row + 4;
    }
    void refresh() {
        const auto previous = lastHeight;
        const auto* asset = liveAsset();
        if (asset != nullptr) {
            const auto isBlender = blender(*asset);
            title.setText(motion::texture::isWebcam(asset->extension) ? juce::String("Webcam") : motion::livesound::isSource(asset->extension) ? juce::String("Live sound") : isBlender ? juce::String("Blender") : motion::texture::technology(), juce::dontSendNotification);
            const auto recording = capturing && capturing(asset->id);
            const auto problem = recording && captureErrorOf ? captureErrorOf(asset->id) : juce::String();
            const auto text = problem.isNotEmpty() ? problem
                : recording ? "Recording" + motion::style::dot() + elapsed()
                : statusOf ? statusOf(asset->id) : juce::String();
            status.setText(text, juce::dontSendNotification);
            status.setTooltip(text);
            // Only a live state or a problem is bright.
            const auto live = text.startsWith("Connected") || text.startsWith("Live") || text.startsWith("Recording");
            status.setColour(juce::Label::textColourId, problem.isNotEmpty() ? motion::style::error() : live ? osci::Colours::text() : osci::Colours::textMuted());
            if (recording != (recordingSince > 0)) { recordingSince = recording ? juce::Time::getMillisecondCounterHiRes() : 0.0; }
            if (!isBlender) { refreshPicture(asset->id, recording); }
            const auto together = recordsWith && !isBlender ? recordsWith(asset->id) : juce::StringArray();
            record.setButtonText(together.size() < 2 ? juce::String("Record") : together.size() == 2 ? juce::String("Record both") : "Record all " + juce::String(together.size()));
            record.setTooltip(together.size() < 2 ? juce::String() : "Records " + together.joinIntoString(", ", 0, together.size() - 1) + " and " + together[together.size() - 1] + " together");
            port.setValue(asset->blenderSettings.port);
            policy.setSelected(asset->blenderSettings.freezeOnDisconnect ? 0 : 1);
            const auto isListening = isBlender && listening && listening(asset->id);
            listen.setToggleState(isListening, juce::dontSendNotification);
            // A recording keeps the source as it is until it's kept.
            for (auto* control : std::initializer_list<juce::Component*> {&port, &policy, &listen}) { control->setEnabled(!recording); }
            record.setEnabled(!isBlender || isListening);
            if (isBlender) { record.setTooltip(isListening ? "Records what Blender sends into this project, to use without it" : "Listen to record what Blender sends"); }
            if (!isTimerRunning()) { startTimerHz(4); }
        } else {
            stopTimer();
        }
        lastHeight = preferredHeight();
        resized();
        repaint();
        if (lastHeight != previous && onHeightChanged) { onHeightChanged(); }
    }
    void resized() override {
        auto area = getLocalBounds();
        title.setBounds(area.removeFromTop(motion::style::inspector::headingHeight));
        const auto* asset = liveAsset();
        const auto isBlender = asset != nullptr && blender(*asset);
        for (auto* component : std::initializer_list<juce::Component*> {&status, &captureCaption}) { component->setVisible(isBlender); }
        picture.setVisible(asset != nullptr && !isBlender);
        for (auto* component : std::initializer_list<juce::Component*> {&inputsCaption, &inputs}) { component->setVisible(asset != nullptr && !isBlender && hasInputs()); }
        level.setVisible(asset != nullptr && !isBlender && shown.hears && recordingSince == 0);
        turn.setVisible(false);
        discard.setColour(juce::TextButton::buttonColourId, isBlender ? juce::Colours::transparentBlack : osci::Colours::surfaceRaised());
        if (asset != nullptr && !isBlender) {
            for (auto* component : std::initializer_list<juce::Component*> {&portCaption, &port, &policyCaption, &policy, &listenCaption, &listen}) { component->setVisible(false); }
            layoutPicture(area);
            return;
        }
        // The state, its dot before it.
        auto line = area.removeFromTop(statusHeight);
        dot = {line.getX() + 4, line.getCentreY()};
        status.setBounds(line.withTrimmedLeft(12));
        const motion::style::PropertyGrid grid(area.getWidth());
        const auto captionWidth = grid.column + motion::style::gap;
        // Each setting its caption, then its control across the value
        // columns, as a 3D object's Size is.
        const auto row = [&](juce::Label& caption, juce::Component& control, bool shown) {
            caption.setVisible(shown);
            control.setVisible(shown);
            if (!shown) { return; }
            auto bounds = area.removeFromTop(motion::style::inspector::row).withWidth(grid.value + grid.column).reduced(0, 2);
            caption.setBounds(bounds.removeFromLeft(captionWidth));
            control.setBounds(bounds);
        };
        row(portCaption, port, isBlender);
        row(policyCaption, policy, isBlender);
        listenCaption.setVisible(isBlender);
        listen.setVisible(isBlender);
        if (isBlender) {
            auto bounds = area.removeFromTop(motion::style::inspector::row).withWidth(grid.value + grid.column).reduced(0, 2);
            listenCaption.setBounds(bounds.removeFromLeft(captionWidth));
            listen.setBounds(bounds.removeFromLeft(motion::ui::Switch::width + 4));
        }
        // Record, or while recording, Discard and Stop and keep.
        const auto recording = recordingSince > 0;
        captureCaption.setVisible(asset != nullptr);
        record.setVisible(asset != nullptr && !recording);
        keep.setVisible(asset != nullptr && recording);
        discard.setVisible(asset != nullptr && recording);
        if (asset != nullptr) {
            auto bounds = area.removeFromTop(motion::style::inspector::row).reduced(0, 2);
            captureCaption.setBounds(bounds.removeFromLeft(captionWidth));
            if (recording) {
                keep.setBounds(bounds.removeFromLeft(keep.getBestWidthForHeight(bounds.getHeight()) + 20));
                bounds.removeFromLeft(motion::style::gap);
                discard.setBounds(bounds.removeFromLeft(discard.getBestWidthForHeight(bounds.getHeight()) + 16));
            } else {
                record.setBounds(bounds.removeFromLeft(record.bestWidth()));
            }
        }
    }
    void paint(juce::Graphics& g) override {
        const auto* asset = liveAsset();
        if (asset == nullptr || !blender(*asset)) { return; }
        // The state as a dot: green live, amber waiting, grey offline, red on
        // a problem; recording, the recorder's red dot, dimming every other
        // half second.
        const auto text = status.getText();
        auto colour = status.findColour(juce::Label::textColourId) == motion::style::error() ? motion::style::error()
            : text.startsWith("Connected") || text.startsWith("Live") ? motion::style::accent()
            : text.startsWith("Listening") || text.startsWith("Waiting") || text.startsWith("Connecting") ? motion::style::marker()
            : osci::Colours::textMuted().withAlpha(.5f);
        if (recordingSince > 0) {
            const auto phase = std::fmod((juce::Time::getMillisecondCounterHiRes() - recordingSince) / 1000.0, 1.0);
            colour = motion::style::error().withAlpha(phase < .5 ? 1.0f : .35f);
        }
        g.setColour(colour);
        g.fillEllipse(juce::Rectangle<float>(7, 7).withCentre(dot.toFloat()));
    }

private:
    static constexpr int statusHeight = 22;
    static constexpr motion::PropertySpec portSpec {"blender.port", "Port", "Blender", "", 51600, 51699, 51677, 1, 0, ""};
    static bool blender(const motion::Asset& asset) { return !motion::texture::isSource(asset.extension) && !motion::livesound::isSource(asset.extension); }
    // Anything to press under a picture's line: a button that would do
    // nothing isn't there.
    bool hasInputs() const { return recordingSince == 0 && shown.inputs.isNotEmpty(); }
    bool hasActions() const { return recordingSince > 0 || shown.turnsOff || shown.turnsOn || shown.records || shown.allows; }
    void refreshPicture(motion::Id id, bool recording) {
        shown = pictureOf ? pictureOf(id) : Picture {};
        if (recording) {
            const auto phase = std::fmod((juce::Time::getMillisecondCounterHiRes() - recordingSince) / 1000.0, 1.0);
            picture.show(motion::style::error().withAlpha(phase < .5 ? 1.0f : .35f), "Recording", elapsed(), false, false);
            return;
        }
        const auto colour = shown.is == Picture::Is::live ? motion::style::accent() : shown.is == Picture::Is::waiting ? motion::style::marker()
            : shown.is == Picture::Is::problem ? motion::style::error() : osci::Colours::textMuted().withAlpha(.5f);
        inputs.show(juce::Colours::transparentBlack, shown.inputs, {}, false, true);
        picture.show(colour, shown.name, shown.detail, shown.is == Picture::Is::off, shown.chooses);
        turn.setButtonText(shown.allows ? "Open System Settings" : shown.turnsOn ? "Turn on" : "Turn off");
        turn.setTitle(turn.getButtonText());
        record.setEnabled(true);
        const auto* asset = liveAsset();
        record.setTooltip(asset != nullptr && motion::livesound::isSource(asset->extension) ? "Records what it hears into this project, along with the timeline, for up to ten minutes or so" : "Records a video, without sound, into this project, along with the timeline");
    }
    // Its line across the full width (nothing here can be keyed), then one
    // button, or two sharing it.
    void layoutPicture(juce::Rectangle<int> area) {
        area.removeFromTop(motion::style::gap);
        picture.setBounds(area.removeFromTop(motion::style::inspector::row).reduced(0, 3));
        level.setBounds(picture.getBounds().withTrimmedRight(26).removeFromRight(56));
        if (hasInputs()) {
            const motion::style::PropertyGrid grid(area.getWidth());
            auto line = area.removeFromTop(motion::style::inspector::row).reduced(0, 3);
            inputsCaption.setBounds(line.removeFromLeft(grid.column + motion::style::gap));
            inputs.setBounds(line);
        }
        const auto recording = recordingSince > 0;
        record.setVisible(!recording && shown.records);
        keep.setVisible(recording);
        discard.setVisible(recording);
        turn.setVisible(!recording && (shown.turnsOff || shown.turnsOn || shown.allows));
        std::vector<juce::Component*> buttons;
        for (auto* button : std::initializer_list<juce::Component*> {&turn, &record, &discard, &keep}) { if (button->isVisible()) { buttons.push_back(button); } }
        if (buttons.empty()) { return; }
        auto line = area.removeFromTop(motion::style::inspector::row).reduced(0, 2);
        const auto count = static_cast<int>(buttons.size());
        const auto width = (line.getWidth() - motion::style::gap * (count - 1)) / count;
        for (auto* button : buttons) {
            button->setBounds(line.removeFromLeft(width));
            line.removeFromLeft(motion::style::gap);
        }
    }
    void choosePicture() {
        const auto* asset = liveAsset();
        if (asset == nullptr || !choicesOf) { return; }
        juce::PopupMenu menu;
        const auto choices = choicesOf(asset->id);
        for (const auto& choice : choices) { menu.addItem(choice.name, true, choice.chosen, choice.choose); }
        if (choices.empty()) { menu.addItem(motion::livesound::isSource(asset->extension) ? "No sound input is connected" : motion::texture::isWebcam(asset->extension) ? "No camera is connected" : "No app is sharing a picture", false, false, nullptr); }
        menu.setLookAndFeel(&getLookAndFeel());
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&picture).withMinimumWidth(picture.getWidth()));
    }
    void timerCallback() override { refresh(); }
    juce::String elapsed() const {
        return motion::recordedFor(recordingSince > 0 ? (juce::Time::getMillisecondCounterHiRes() - recordingSince) / 1000.0 : 0.0);
    }
    const motion::Asset* liveAsset() const {
        const auto& project = processor.document.project();
        const auto* clip = motion::findClip(project, selected);
        const auto asset = clip != nullptr ? motion::findAsset(processor.document.mainProject().assets, clip->asset) : nullptr;
        return asset != nullptr && asset->liveIdentity != nullptr ? asset.get() : nullptr;
    }
    void applyBlender() {
        const auto* asset = liveAsset();
        if (asset == nullptr || !blender(*asset)) { return; }
        const motion::BlenderSourceSettings next {juce::roundToInt(port.getValue()), policy.getSelected() == 0};
        if (next == asset->blenderSettings || !next.valid()) {
            refresh();
            return;
        }
        if (onBlenderSettings) { onBlenderSettings(asset->id, next); }
        refresh();
    }

    MotionProcessor& processor;
    motion::Id selected = 0;
    int lastHeight = 0;
    // When the capture began (the hi-res millisecond counter), or 0.
    double recordingSince = 0;
    juce::Point<int> dot;
    juce::Label title, status, portCaption, policyCaption, listenCaption, captureCaption, inputsCaption;
    motion::ui::ScrubField port;
    motion::ui::SegmentedControl policy {"Blender disconnect policy", {"Freeze", "Blank"}};
    motion::ui::Switch listen {"Listen for Blender"};
    MotionRecordButton record;
    juce::TextButton keep, discard, turn;
    MotionLivePictureButton picture;
    MotionLivePictureButton inputs {"Inputs listened to"};
    MotionLiveLevel level;
    Picture shown;
};
