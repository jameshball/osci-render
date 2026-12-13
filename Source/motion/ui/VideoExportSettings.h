#pragma once

#include "CanvasSizeEditor.h"
#include "ScrubField.h"
#include "OutputPanel.h"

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

// What an audio export carries: the sound, or the beam in one of the forms
// the Output panel plays, by the names it uses. The file (a float WAV at
// the composition's sample rate) is shown above, as Export video shows its
// frame.
class MotionAudioExportSettings final : public motion::ui::Sheet {
public:
    using Mode = motion::OutputMode;
    MotionAudioExportSettings(Mode initial, bool hasSound, double sampleRate, const juce::String& composition)
        : Sheet("Export audio", composition, "Export..."), rate(sampleRate) {
        nameAction("Choose file and export...");
        for (auto* component : std::initializer_list<juce::Component*> { &fileLabel, &file, &signalLabel, &signal }) {
            addAndMakeVisible(component);
        }
        file.setName("Audio export file");
        file.setTooltip("Set in the Composition settings (Samples)");
        file.setFont(motion::style::body());
        file.setBorderSize({});
        signal.setName("Audio export form");
        signal.setTitle("Audio export form");
        // Sound greyed says why, as the Output panel does.
        signal.addItem(motion::ui::output::exportName(Mode::soundtrack) + (hasSound ? juce::String() : juce::String("  (no audio yet)")), idOf(Mode::soundtrack));
        signal.setItemEnabled(idOf(Mode::soundtrack), hasSound);
        signal.addSeparator();
        for (const auto mode : { Mode::xy, Mode::xyz, Mode::xyzInverted, Mode::xyrgb }) {
            signal.addItem(motion::ui::output::exportName(mode), idOf(mode));
        }
        signal.setSelectedId(idOf(initial == Mode::soundtrack && !hasSound ? Mode::xy : initial), juce::dontSendNotification);
        signal.onChange = [this] { update(); };
        for (auto* label : { &fileLabel, &signalLabel }) { styleCaption(*label); }
        primary.onClick = [this] {
            if (onExport) { onExport(chosen()); }
        };
        update();
        setSize(widthFor(), heightFor(2));
    }
    std::function<void(Mode)> onExport;

protected:
    void layoutBody(juce::Rectangle<int> area) override {
        formRow(area, fileLabel, file, 0);
        formRow(area, signalLabel, signal);
    }

private:
    static int idOf(Mode mode) { return static_cast<int>(mode) + 1; }
    Mode chosen() const { return static_cast<Mode>(signal.getSelectedId() - 1); }
    // The file follows the choice: its channels, then the samples.
    void update() {
        const auto mode = chosen();
        const auto channels = mode == Mode::soundtrack ? 2 : motion::beamOutputChannels(mode);
        file.setText(juce::String(channels) + "-channel WAV" + motion::style::dot() + motion::style::kilohertz(rate) + motion::style::dot() + "32-bit float", juce::dontSendNotification);
    }
    double rate;
    juce::Label file;
    juce::Label fileLabel { "Audio export file caption", "File" }, signalLabel { "Audio export form caption", "Signal" };
    juce::ComboBox signal;
};
