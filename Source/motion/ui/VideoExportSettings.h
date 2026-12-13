#pragma once

#include "CanvasSizeEditor.h"
#include "ScrubField.h"
#include "OutputPanel.h"

// What an export covers: the whole composition or, with a loop set, the
// loop range (chosen first while it loops, as what is looped is what is
// being worked on), then its length, so a long render is never a surprise.
class MotionExportRange {
public:
    struct Span {
        double start = 0, end = 0;
    };
    // The composition's: its ruler, length and loop, if any.
    struct Options {
        motion::TimeGrid grid;
        double duration = 0;
        std::optional<Span> loop;
        bool looping = false;
    };
    // A video's length also counts its frames; audio's shows only with a
    // loop to choose, the whole being Composition's Duration.
    MotionExportRange(const Options& options, bool video) : grid(options.grid), duration(options.duration), loop(options.loop), video(video) {
        motion::ui::Sheet::styleCaption(rangeLabel);
        motion::ui::Sheet::styleCaption(lengthLabel);
        length.setName("Export length");
        length.setFont(motion::style::body());
        length.setBorderSize({});
        range.setSelected(loop.has_value() && options.looping ? 1 : 0);
        range.onChange = [this](int) { update(); };
        update();
    }
    // Its rows: Range only with a loop set.
    int rows() const { return loop.has_value() ? 2 : video ? 1 : 0; }
    void addTo(juce::Component& sheet) {
        for (auto* component : std::initializer_list<juce::Component*> { &rangeLabel, &range, &lengthLabel, &length }) { sheet.addChildComponent(component); }
        rangeLabel.setVisible(loop.has_value());
        range.setVisible(loop.has_value());
        lengthLabel.setVisible(rows() > 0);
        length.setVisible(rows() > 0);
    }
    void layout(juce::Rectangle<int>& area) {
        if (loop.has_value()) { motion::ui::Sheet::formRow(area, rangeLabel, range); }
        if (rows() > 0) { motion::ui::Sheet::formRow(area, lengthLabel, length, 0); }
    }
    // The stretch chosen, in the composition's time.
    Span chosen() const { return loop.has_value() && range.getSelected() == 1 ? *loop : Span {0, duration}; }
    bool whole() const { return !(loop.has_value() && range.getSelected() == 1); }

private:
    void update() {
        const auto span = chosen();
        const auto frames = juce::roundToInt((span.end - span.start) * grid.frameRate);
        auto text = juce::String(grid.durationLabel(span.start, span.end));
        if (video) {
            text << motion::style::dot();
            if (grid.display != motion::TimeDisplay::frames) { text << frames << (frames == 1 ? " frame" : " frames") << " at "; }
            text << motion::style::trimmed(grid.frameRate, 3) << " fps";
        }
        length.setText(text, juce::dontSendNotification);
    }
    motion::TimeGrid grid;
    double duration;
    std::optional<Span> loop;
    bool video;
    juce::Label rangeLabel { "Export range caption", "Range" }, lengthLabel { "Export length caption", "Length" }, length;
    motion::ui::SegmentedControl range {"Export range", {"Whole", "Loop"}};
};

// How the composition is encoded: its canvas (the project's, which a size
// picked here becomes on Export), the range and its length, then codec,
// quality and whether the soundtrack goes with it.
class MotionVideoExportSettings final : public motion::ui::Sheet {
public:
    MotionVideoExportSettings(VideoEncodingConfiguration initial, const juce::String& composition, const MotionExportRange::Options& range)
        : Sheet("Export video", composition, "Export..."), config(std::move(initial)), span(range, true) {
        nameAction("Choose file and export...");
        for (auto* component : std::initializer_list<juce::Component*> { &canvasLabel, &canvas, &codecLabel, &qualityLabel, &soundtrackLabel, &codec, &quality, &soundtrack, &note }) {
            addAndMakeVisible(component);
        }
        span.addTo(*this);
        canvas.setName("Export canvas");
        canvas.show(config.renderSize);
        canvas.onPreset = [this](VisualiserRenderSize size) { setCanvas(size); };
        canvas.onCustom = [this] { if (onCustomCanvas) { onCustomCanvas(canvas, config.renderSize); } };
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
        for (auto* label : { &canvasLabel, &codecLabel, &qualityLabel, &soundtrackLabel, &note }) { styleCaption(*label); }
        note.setText(config.preserveAlpha ? "Transparent background: ProRes 4444 with alpha." : juce::String(), juce::dontSendNotification);
        primary.onClick = [this] {
            config.codec = static_cast<VideoCodec>(codec.getSelectedId() - 1);
            config.crf = juce::roundToInt(51.0 - quality.getValue() * 0.5);
            const auto& info = VideoEncodingConstants::getVideoCodecInfo(config.codec);
            config.fileExtension = config.preserveAlpha ? "mov" : info.defaultFileExtension;
            config.audioCodecArgs = info.proRes ? juce::StringArray { "-c:a", "pcm_s16le" }
                                               : juce::StringArray { "-c:a", "aac", "-b:a", "384k" };
            config.includeAudio = soundtrack.getToggleState();
            if (onExport) { onExport(config, span.chosen()); }
        };
        updateQuality();
        const auto rows = 4 + span.rows();
        setSize(widthFor(), heightFor(rows, config.preserveAlpha ? 28 : 0));
    }
    std::function<void(VideoEncodingConfiguration, MotionExportRange::Span)> onExport;
    // Custom... opens the canvas popover from the field, at the size shown.
    std::function<void(juce::Component& anchor, VisualiserRenderSize shown)> onCustomCanvas;
    // The size to export at.
    void setCanvas(VisualiserRenderSize size) {
        config.renderSize = size;
        canvas.show(size);
    }

protected:
    void layoutBody(juce::Rectangle<int> area) override {
        formRow(area, canvasLabel, canvas);
        span.layout(area);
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
    MotionExportRange span;
    MotionCanvasField canvas;
    juce::Label note;
    juce::Label canvasLabel { "Export canvas caption", "Canvas" }, codecLabel { "Video codec caption", "Codec" }, qualityLabel { "Video quality caption", "Quality" }, soundtrackLabel { "Audio caption", "Audio" };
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
    MotionAudioExportSettings(Mode initial, bool hasSound, double sampleRate, const juce::String& composition, const MotionExportRange::Options& range)
        : Sheet("Export audio", composition, "Export..."), rate(sampleRate), span(range, false) {
        nameAction("Choose file and export...");
        for (auto* component : std::initializer_list<juce::Component*> { &fileLabel, &file, &signalLabel, &signal }) {
            addAndMakeVisible(component);
        }
        span.addTo(*this);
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
            if (onExport) { onExport(chosen(), span.chosen()); }
        };
        update();
        setSize(widthFor(), heightFor(2 + span.rows()));
    }
    std::function<void(Mode, MotionExportRange::Span)> onExport;

protected:
    void layoutBody(juce::Rectangle<int> area) override {
        formRow(area, fileLabel, file, 0);
        formRow(area, signalLabel, signal);
        span.layout(area);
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
    MotionExportRange span;
    juce::Label file;
    juce::Label fileLabel { "Audio export file caption", "File" }, signalLabel { "Audio export form caption", "Signal" };
    juce::ComboBox signal;
};
