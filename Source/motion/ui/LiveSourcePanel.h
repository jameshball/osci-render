#pragma once

#include "../MotionProcessor.h"
#include "FormControls.h"
#include "MotionStyle.h"
#include "ScrubField.h"
#include <functional>

// A selected clip's live source, under its timing in Properties: how it is
// arriving, and capture to a portable recording, which export needs. A
// Blender source also has the port it listens on, what it shows when
// Blender goes away, and a switch to listen. A shared picture's trace
// follows, in the source settings below.
class MotionLiveSourcePanel final : public juce::Component, private juce::Timer {
public:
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
        record.setName("Record capture");
        record.setTitle("Record capture");
        keep.setButtonText("Stop and keep");
        keep.setName("Stop and keep");
        keep.setTitle("Stop and keep");
        keep.setTooltip("Stop recording and add the capture as a source");
        discard.setButtonText("Discard");
        discard.setName("Discard capture");
        discard.setTitle("Discard capture");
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
    }

    // How the source is arriving, whether it listens or records, and why a
    // capture stopped taking frames.
    std::function<juce::String(motion::Id)> statusOf, captureErrorOf;
    std::function<bool(motion::Id)> listening, capturing;
    std::function<void(motion::Id, bool)> onListen;
    std::function<void(motion::Id)> onRecord, onDiscard;
    std::function<void(motion::Id, motion::BlenderSourceSettings)> onBlenderSettings;
    std::function<void()> onHeightChanged;

    void setSelection(motion::Id clip) {
        selected = clip;
        refresh();
    }
    int preferredHeight() const {
        const auto* asset = liveAsset();
        if (asset == nullptr) { return 0; }
        const auto rows = blender(*asset) ? 4 : 1;
        return motion::style::inspector::headingHeight + statusHeight + rows * motion::style::inspector::row + 4;
    }
    void refresh() {
        const auto previous = lastHeight;
        const auto* asset = liveAsset();
        if (asset != nullptr) {
            const auto isBlender = blender(*asset);
            title.setText(isBlender ? juce::String("Blender") : motion::texture::technology(), juce::dontSendNotification);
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
            port.setValue(asset->blenderSettings.port);
            policy.setSelected(asset->blenderSettings.freezeOnDisconnect ? 0 : 1);
            const auto isListening = isBlender && listening && listening(asset->id);
            listen.setToggleState(isListening, juce::dontSendNotification);
            // A recording keeps the source as it is until it's kept.
            for (auto* control : std::initializer_list<juce::Component*> {&port, &policy, &listen}) { control->setEnabled(!recording); }
            record.setEnabled(!isBlender || isListening);
            record.setTooltip(isBlender && !isListening ? "Listen to record what Blender sends" : "Records what arrives, as a new source export can draw");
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
        if (liveAsset() == nullptr) { return; }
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
    static bool blender(const motion::Asset& asset) { return !motion::texture::isSource(asset.extension); }
    void timerCallback() override { refresh(); }
    juce::String elapsed() const {
        const auto seconds = recordingSince > 0 ? static_cast<int>((juce::Time::getMillisecondCounterHiRes() - recordingSince) / 1000.0) : 0;
        return juce::String(seconds / 60) + ":" + juce::String(seconds % 60).paddedLeft('0', 2);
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
    juce::Label title, status, portCaption, policyCaption, listenCaption, captureCaption;
    motion::ui::ScrubField port;
    motion::ui::SegmentedControl policy {"Blender disconnect policy", {"Freeze", "Blank"}};
    motion::ui::Switch listen {"Listen for Blender"};
    MotionRecordButton record;
    juce::TextButton keep, discard;
};
