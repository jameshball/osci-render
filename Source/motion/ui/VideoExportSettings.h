#pragma once

#include "CanvasSizeEditor.h"
#include "ScrubField.h"
#include "../BeamOutput.h"

// How the composition is encoded: codec, quality and whether the
// soundtrack goes with it. The frame is the output canvas at the
// composition's frame rate, shown here and changed where they live.
class MotionVideoExportSettings final : public motion::ui::Sheet {
public:
    MotionVideoExportSettings(VideoEncodingConfiguration initial, const juce::String& composition)
        : Sheet("Export video", composition, "Export..."), config(std::move(initial)) {
        nameAction("Choose file and export...");
        for (auto* component : std::initializer_list<juce::Component*> { &frameLabel, &frame, &codecLabel, &qualityLabel, &soundtrackLabel, &codec, &quality, &soundtrack, &note }) {
            addAndMakeVisible(component);
        }
        const auto rate = motion::style::trimmed(config.frameRate, 3);
        frame.setName("Export frame");
        frame.setText(juce::String(config.renderSize.width) + juce::String::fromUTF8(" \xc3\x97 ") + juce::String(config.renderSize.height) + " px" + motion::style::dot() + rate + " fps", juce::dontSendNotification);
        frame.setTooltip("Set in the Composition settings (canvas and frame rate)");
        frame.setFont(motion::style::body());
        frame.setBorderSize({});
        codec.setName("Video codec");
        for (const auto& item : VideoEncodingConstants::videoCodecs) {
            codec.addItem(item.displayName, static_cast<int>(item.codec) + 1);
        }
        if (config.preserveAlpha) { config.codec = VideoCodec::ProRes4444; }
        codec.setSelectedId(static_cast<int>(config.codec) + 1, juce::dontSendNotification);
        codec.setEnabled(!config.preserveAlpha);
        codec.onChange = [this] { updateQuality(); };
        quality.setName("Video quality");
        quality.setSpec(qualitySpec);
        quality.setValue(std::clamp(100.0 - (config.crf - 1) * 2.0, 1.0, 100.0));
        quality.setFill(fieldFill());
        soundtrack.setToggleState(config.includeAudio, juce::dontSendNotification);
        for (auto* label : { &frameLabel, &codecLabel, &qualityLabel, &soundtrackLabel, &note }) { styleCaption(*label); }
        note.setText(config.preserveAlpha ? "Transparent background: ProRes 4444 with alpha." : juce::String(), juce::dontSendNotification);
        primary.onClick = [this] {
            config.codec = static_cast<VideoCodec>(codec.getSelectedId() - 1);
            config.crf = juce::roundToInt(51.0 - quality.getValue() * 0.5);
            const auto& info = VideoEncodingConstants::getVideoCodecInfo(config.codec);
            config.fileExtension = config.preserveAlpha ? "mov" : info.defaultFileExtension;
            config.audioCodecArgs = info.proRes ? juce::StringArray { "-c:a", "pcm_s16le" }
                                               : juce::StringArray { "-c:a", "aac", "-b:a", "384k" };
            config.includeAudio = soundtrack.getToggleState();
            if (onExport) { onExport(config); }
        };
        updateQuality();
        const auto rows = 4;
        setSize(widthFor(), heightFor(rows, config.preserveAlpha ? 28 : 0));
    }
    std::function<void(VideoEncodingConfiguration)> onExport;

protected:
    void layoutBody(juce::Rectangle<int> area) override {
        formRow(area, frameLabel, frame, 0);
        formRow(area, codecLabel, codec);
        formRow(area, qualityLabel, quality, number);
        auto line = area.removeFromTop(row);
        soundtrackLabel.setBounds(line.removeFromLeft(caption));
        soundtrack.setBounds(line.removeFromLeft(motion::ui::Switch::width + 4));
        area.removeFromTop(rowGap);
        note.setBounds(area);
    }

private:
    static constexpr motion::PropertySpec qualitySpec {"quality", "Quality", "", "", 1, 100, 80, 1, 0, "%"};
    void updateQuality() {
        const auto chosen = static_cast<VideoCodec>(codec.getSelectedId() - 1);
        quality.setEnabled(!VideoEncodingConstants::getVideoCodecInfo(chosen).proRes);
    }
    VideoEncodingConfiguration config;
    juce::Label note, frame;
    juce::Label frameLabel { "Export frame caption", "Frame" }, codecLabel { "Video codec caption", "Codec" }, qualityLabel { "Video quality caption", "Quality" }, soundtrackLabel { "Audio caption", "Audio" };
    juce::ComboBox codec;
    motion::ui::ScrubField quality;
    motion::ui::Switch soundtrack { "Include audio" };
};

// What an audio export carries: the sound, or the beam in one of its forms,
// with Z inverted for a scope that blanks on high Z. A float WAV at the
// composition's sample rate.
class MotionAudioExportSettings final : public motion::ui::Sheet {
public:
    using Mode = motion::OutputMode;
    MotionAudioExportSettings(Mode initial, bool hasSound, double sampleRate, const juce::String& composition)
        : Sheet("Export audio", composition, "Export...") {
        nameAction("Choose file and export...");
        for (auto* component : std::initializer_list<juce::Component*> { &formLabel, &form, &invertLabel, &invert, &note }) {
            addAndMakeVisible(component);
        }
        form.setName("Audio export form");
        form.setTitle("Audio export form");
        form.addItem("Sound", idOf(Mode::soundtrack));
        form.addItem("Beam XY (2 ch)", idOf(Mode::xy));
        form.addItem("Beam XYZ (3 ch)", idOf(Mode::xyz));
        form.addItem("Beam XYRGB (5 ch)", idOf(Mode::xyrgb));
        form.setItemEnabled(idOf(Mode::soundtrack), hasSound);
        if (initial == Mode::soundtrack && !hasSound) { initial = Mode::xy; }
        form.setSelectedId(idOf(initial == Mode::xyzInverted ? Mode::xyz : initial), juce::dontSendNotification);
        form.onChange = [this] { update(); };
        invert.setTitle("Invert Z");
        invert.setTooltip("For a scope that blanks the beam when Z is high");
        invert.setToggleState(initial == Mode::xyzInverted, juce::dontSendNotification);
        for (auto* label : { &formLabel, &invertLabel, &note }) { styleCaption(*label); }
        // Sound greyed says why.
        note.setText(motion::style::kilohertz(sampleRate) + " float WAV" + (hasSound ? juce::String() : motion::style::dot() + "Sound needs a sound clip in the timeline"), juce::dontSendNotification);
        primary.onClick = [this] {
            if (onExport) { onExport(chosen()); }
        };
        update();
        setSize(widthFor(), heightFor(2, 28));
    }
    std::function<void(Mode)> onExport;

protected:
    void layoutBody(juce::Rectangle<int> area) override {
        formRow(area, formLabel, form);
        auto line = area.removeFromTop(row);
        invertLabel.setBounds(line.removeFromLeft(caption));
        invert.setBounds(line.removeFromLeft(motion::ui::Switch::width + 4));
        area.removeFromTop(rowGap);
        note.setBounds(area);
    }

private:
    static int idOf(Mode mode) { return static_cast<int>(mode) + 1; }
    Mode chosen() const {
        const auto mode = static_cast<Mode>(form.getSelectedId() - 1);
        return mode == Mode::xyz && invert.getToggleState() ? Mode::xyzInverted : mode;
    }
    // Only XYZ has a Z to invert.
    void update() {
        const auto xyz = form.getSelectedId() == idOf(Mode::xyz);
        invert.setEnabled(xyz);
        invertLabel.setAlpha(xyz ? 1.0f : .4f);
    }
    juce::Label note;
    juce::Label formLabel { "Audio export form caption", "Format" }, invertLabel { "Invert Z caption", "Invert Z" };
    juce::ComboBox form;
    motion::ui::Switch invert { "Invert Z" };
};
