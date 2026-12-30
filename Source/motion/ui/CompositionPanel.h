#pragma once

#include "../MotionProcessor.h"
#include "MotionStyle.h"
#include "CanvasSizeEditor.h"
#include "TypedLabel.h"
#include "TypedNumber.h"
#include "../render/CompositionRenderer.h"
#include <array>
#include <functional>
#include <optional>
#include <utility>

namespace motion::composition {
// As Properties opens a section: a rule after the rows above, then the
// heading clear of it, then the rows a gap below.
inline constexpr int sectionGap = motion::style::padding + motion::style::gap, ruleGap = 10;
inline constexpr int headingBlock = motion::style::inspector::headingHeight + motion::style::gap;
}

// What the project is about, as the start screen shows it under its name.
// It follows the composition's effects (MotionEditor puts it after them),
// and its field is as tall as what is written: one line when empty, up to
// seven.
class MotionProjectAbout final : public juce::Component, private juce::AsyncUpdater {
public:
    explicit MotionProjectAbout(MotionProcessor& owner) : processor(owner) {
        setName("Project about");
        motion::style::inspector::styleHeading(title, "About");
        addAndMakeVisible(title);
        about.setName("Project description");
        about.setTitle("Project description");
        about.setMultiLine(true, true);
        about.setReturnKeyStartsNewLine(false);
        about.setScrollbarsShown(false);
        about.setInputRestrictions(motion::Project::longestDescription);
        about.setFont(motion::style::body());
        about.setTextToShowWhenEmpty("Describe this project for the start screen", osci::Colours::textMuted().withAlpha(.6f));
        motion::style::styleField(about);
        about.setIndents(8, topIndent);
        about.onReturnKey = [this] {
            apply();
            about.giveAwayKeyboardFocus();
        };
        about.onFocusLost = [this] { apply(); };
        about.onTextChange = [this] { fit(); };
        about.onEscapeKey = [this] {
            about.setText(processor.document.mainProject().description, false);
            fit();
            about.giveAwayKeyboardFocus();
        };
        addAndMakeVisible(about);
    }

    ~MotionProjectAbout() override { cancelPendingUpdate(); }

    std::function<void()> onHeightChanged;

    // Only the project has a description, not a composition entered.
    void setShown(bool value) {
        if (shown == value) { return; }
        shown = value;
        refresh();
        if (onHeightChanged) { onHeightChanged(); }
    }
    int preferredHeight() const { return shown ? motion::composition::sectionGap + motion::composition::ruleGap + motion::composition::headingBlock + fieldHeight : 0; }
    void refresh() {
        if (!shown || about.hasKeyboardFocus(true)) { return; }
        about.setText(processor.document.mainProject().description, false);
        fit();
    }
    void resized() override {
        auto area = getLocalBounds();
        area.removeFromTop(motion::composition::sectionGap);
        rule = area.getY();
        area.removeFromTop(motion::composition::ruleGap);
        title.setBounds(area.removeFromTop(motion::style::inspector::headingHeight));
        area.removeFromTop(motion::style::gap);
        // Nothing to key beside it, so it takes the whole width.
        about.setBounds(area.removeFromTop(fieldHeight));
        // Laid out by Properties, which lays out again once this is done.
        fit(false);
    }
    void paint(juce::Graphics& g) override {
        g.setColour(motion::style::hairline());
        g.fillRect(0, rule, getWidth(), 1);
    }

private:
    static constexpr int topIndent = 5, tallest = 120;
    // The text's own height, not the editor's (which never shrinks below
    // the field it fills): one line for the placeholder. `now` says
    // whether to tell the owner at once, or after the layout under way.
    void fit(bool now = true) {
        if (about.getWidth() <= 0) { return; }
        const auto font = motion::style::body();
        auto lines = font.getHeight();
        const auto text = about.getText();
        const auto wrap = about.getWidth() - about.getLeftIndent() * 2 - about.getBorder().getLeftAndRight() - 4;
        if (text.isNotEmpty() && wrap > 0) {
            juce::AttributedString string;
            string.setWordWrap(juce::AttributedString::byWord);
            string.append(text, font);
            juce::TextLayout layout;
            layout.createLayout(string, static_cast<float>(wrap));
            lines = std::max(lines, layout.getHeight());
        }
        const auto wanted = juce::jlimit(motion::style::controlHeight, tallest, juce::roundToInt(std::ceil(lines)) + topIndent * 2);
        if (wanted == fieldHeight) { return; }
        fieldHeight = wanted;
        about.setSize(about.getWidth(), fieldHeight);
        if (!now) {
            triggerAsyncUpdate();
        } else if (onHeightChanged) {
            onHeightChanged();
        }
    }
    void handleAsyncUpdate() override { if (onHeightChanged) { onHeightChanged(); } }
    void apply() {
        const auto text = about.getText().replaceCharacters("\r\n", "  ").trim();
        if (text != processor.document.mainProject().description) {
            processor.document.edit("Change the description", [text](motion::Project& project) { project.description = text; });
        }
    }

    MotionProcessor& processor;
    bool shown = false;
    int rule = 0, fieldHeight = motion::style::controlHeight;
    juce::Label title;
    juce::TextEditor about;
};

// With nothing selected, Properties shows the composition's own settings in
// the same two-column rows as a clip's timing: its Timing (how long it runs,
// its frame rate and meter), then the project's Format (the canvas it is
// drawn and exported at, and its sample rate). The beam's frequency is the
// Scope's, where it can be keyed like its other settings. The project's
// description follows the composition's effects (about()).
class MotionCompositionPanel final : public juce::Component {
public:
    explicit MotionCompositionPanel(MotionProcessor& owner) : processor(owner), aboutSection(owner) {
        setName("Composition settings");
        motion::style::inspector::styleHeading(timingTitle, "Timing");
        motion::style::inspector::styleHeading(formatTitle, "Format");
        addAndMakeVisible(timingTitle);
        addAndMakeVisible(formatTitle);
        const std::array<const char*, 3> timingLabels {"Duration", "Frames", "Meter"};
        const std::array<const char*, 2> formatLabels {"Canvas", "Samples"};
        for (std::size_t index = 0; index < timingCaptions.size(); ++index) {
            motion::style::inspector::styleCaption(timingCaptions[index], timingLabels[index]);
            addAndMakeVisible(timingCaptions[index]);
        }
        for (std::size_t index = 0; index < formatCaptions.size(); ++index) {
            motion::style::inspector::styleCaption(formatCaptions[index], formatLabels[index]);
            addAndMakeVisible(formatCaptions[index]);
        }
        length.setName("Composition duration");
        length.setTitle("Composition duration");
        length.setTooltip("Type " + motion::style::lengthHint());
        length.setEditable(false, true);
        length.setJustificationType(juce::Justification::centredRight);
        length.setFont(motion::style::body());
        length.setColour(juce::Label::backgroundColourId, osci::Colours::veryDark());
        addAndMakeVisible(length);
        length.take = [this](const juce::String& text) { return takeLength(text); };
        length.onSettled = [this] { refresh(); };
        length.onShow = [this] { if (onShow) { onShow(); } };
        frameRate.setName("Composition frame rate");
        const std::array<const char*, 8> rateNames {"23.976 fps", "24 fps", "25 fps", "29.97 fps", "30 fps", "50 fps", "60 fps", "120 fps"};
        for (std::size_t index = 0; index < rateNames.size(); ++index) { frameRate.addItem(rateNames[index], static_cast<int>(index) + 1); }
        meter.setName("Composition meter");
        for (const auto beats : {2, 3, 4, 5, 6, 7}) { meter.addItem(juce::String(beats) + "/4", beats); }
        frameRate.setTooltip("Frames per second: choose one or type any rate. How often the picture changes; the Scope's Frequency is how often it is drawn");
        // Any rate can be typed (23.976, 12, 90...), not only the list's.
        frameRate.setEditableText(true);
        canvas.setName("Composition canvas");
        addAndMakeVisible(canvas);
        for (auto* combo : std::initializer_list<juce::ComboBox*> {&frameRate, &meter}) {
            motion::style::styleField(*combo);
            addAndMakeVisible(*combo);
        }
        frameRate.onChange = [this] {
            const auto index = frameRate.getSelectedId() - 1;
            if (!updating && index >= 0 && index < static_cast<int>(rates.size())) { setFrameRate(rates[static_cast<std::size_t>(index)]); }
        };
        frameRate.take = [this](const juce::String& text) { return takeFrameRate(text); };
        frameRate.onSettled = [this] { refresh(); };
        meter.onChange = [this] { if (!updating) { applyMeter(); } };
        canvas.onPreset = [this](VisualiserRenderSize size) {
            setProjectCanvas(processor.document, size);
            refresh();
        };
        canvas.onCustom = [this] { if (onCustomCanvas) { onCustomCanvas(canvas); } };
        // What the project is drawn and exported at: the beam's time to draw.
        sampleRate.setName("Composition sample rate");
        sampleRate.setTitle("Sample rate");
        sampleRate.setTooltip("What the project is drawn and exported at (" + motion::style::kilohertz(motion::Project::defaultSampleRate) + " by default). A higher rate gives the beam time to draw more each cycle.");
        for (std::size_t index = 0; index < sampleRates.size(); ++index) { sampleRate.addItem(motion::style::kilohertz(sampleRates[index]), static_cast<int>(index) + 1); }
        motion::style::styleField(sampleRate);
        sampleRate.onChange = [this] { if (!updating) { applySampleRate(); } };
        addAndMakeVisible(sampleRate);
    }

    // Shows this panel, to ask about a duration given to it while hidden.
    std::function<void()> onShow;
    std::function<void()> onHeightChanged;
    // Custom... chosen for the canvas: the popover that sets any size, from
    // this field.
    std::function<void(juce::Component& anchor)> onCustomCanvas;
    // The rates a project can be drawn at, from what audio runs at to four
    // times 192 kHz.
    static constexpr std::array<double, 8> sampleRates {44100, 48000, 88200, 96000, 176400, 192000, 384000, 768000};
    // The project's description, which MotionEditor shows after the effects.
    MotionProjectAbout& about() { return aboutSection; }
    // The canvas can't change while a video exports at it.
    void setCanvasEnabled(bool value) { canvas.setEnabled(value); }

    void setShown(bool value) {
        if (shown == value) { return; }
        shown = value;
        refresh();
        if (onHeightChanged) { onHeightChanged(); }
    }
    int preferredHeight() const {
        if (!shown) {
            return 0;
        }
        // Timing has two rows, Format one.
        return 2 * motion::composition::headingBlock + 3 * motion::style::inspector::row + motion::composition::sectionGap + motion::composition::ruleGap + 10;
    }
    void refresh() {
        aboutSection.setShown(shown && processor.document.editingComposition() == 0);
        if (!shown) { return; }
        aboutSection.refresh();
        const auto& project = processor.document.project();
        updating = true;
        // As the clip's Timing reads a duration: in the ruler's units.
        if (!length.isBeingEdited()) { length.setText(juce::String(project.timeGrid().durationLabel(0, project.duration)), juce::dontSendNotification); }
        int rate = 0;
        for (std::size_t index = 0; index < rates.size(); ++index) { if (std::abs(project.frameRate - rates[index]) < 1.0e-9) { rate = static_cast<int>(index) + 1; } }
        frameRate.setSelectedId(rate, juce::dontSendNotification);
        if (rate == 0) { frameRate.setText(rateText(project.frameRate), juce::dontSendNotification); }
        meter.setSelectedId(project.beatsPerBar, juce::dontSendNotification);
        const auto& main = processor.document.mainProject();
        int sampleRateId = 0;
        for (std::size_t index = 0; index < sampleRates.size(); ++index) {
            if (std::abs(main.sampleRate - sampleRates[index]) < .5) { sampleRateId = static_cast<int>(index) + 1; }
        }
        sampleRate.setSelectedId(sampleRateId, juce::dontSendNotification);
        if (sampleRateId == 0) { sampleRate.setText(motion::style::kilohertz(main.sampleRate), juce::dontSendNotification); }
        canvas.show({main.exportSettings.width, main.exportSettings.height});
        updating = false;
    }
    void resized() override {
        auto area = getLocalBounds();
        timingTitle.setBounds(area.removeFromTop(motion::style::inspector::headingHeight));
        area.removeFromTop(motion::style::gap);
        motion::style::inspector::layoutFields(area, timingCaptions, {&length, &frameRate, &meter}, true);
        area.removeFromTop(motion::composition::sectionGap);
        rule = area.getY();
        area.removeFromTop(motion::composition::ruleGap);
        formatTitle.setBounds(area.removeFromTop(motion::style::inspector::headingHeight));
        area.removeFromTop(motion::style::gap);
        motion::style::inspector::layoutFields(area, formatCaptions, {&canvas, &sampleRate}, true);
        repaint();
    }
    void paint(juce::Graphics& g) override {
        g.setColour(motion::style::hairline());
        g.fillRect(0, rule + motion::style::Unfold::offsetAt(*this, rule), getWidth(), 1);
    }

private:
    // The frame rates offered, in the frame rate list's order.
    static constexpr std::array<double, 8> rates {24000.0 / 1001, 24, 25, 30000.0 / 1001, 30, 50, 60, 120};
    int rule = 0;
    std::optional<motion::ui::Remark> takeLength(const juce::String& typed) {
        using motion::ui::Remark;
        auto& document = processor.document;
        const auto& project = document.project();
        const auto grid = project.timeGrid();
        const auto text = typed.trim().toStdString();
        const auto value = grid.parseDuration(text, 0);
        // At least one frame: anything shorter has nothing to draw.
        const auto frame = project.frameRate > 0 ? 1.0 / project.frameRate : 1.0 / 60.0;
        if (!value.has_value()) {
            const auto help = grid.help(text);
            return Remark::refused(help.empty() ? "Type a length, like " + juce::String(grid.durationLabel(0, project.duration)) : juce::String(help));
        }
        if (*value < frame - 1.0e-9 || *value > 24 * 3600) { return Remark::refused("Type a length from " + juce::String(grid.durationLabel(0, frame)) + " to 24 hours"); }
        const auto past = clipsPast(*value);
        // Clips that filled the composition are trimmed with it; and longer,
        // still clips that filled it go on filling it.
        if (past.count > 0 && !document.onlyFillingClipsPast(*value)) { return tooShort(*value, past); }
        if (past.count == 0 && std::abs(*value - project.duration) <= 1.0e-9) { return std::nullopt; }
        const auto trimmed = document.trimTo(*value, "Change composition duration");
        return trimmed.failed() ? std::optional(Remark::failed(trimmed)) : std::nullopt;
    }
    // The clips that end after `length`: how many, how many of those start
    // after it too, one's name, and the first locked track with one.
    struct Past {
        int count = 0, gone = 0;
        juce::String name, locked;
    };
    Past clipsPast(double length) const {
        const auto& project = processor.document.project();
        Past past;
        for (const auto& track : project.tracks) {
            for (const auto& clip : track.clips) {
                const auto timing = clip.timing(project.tempo());
                if (timing.end() <= length + 1.0e-9) { continue; }
                ++past.count;
                past.gone += timing.start >= length - 1.0e-9 ? 1 : 0;
                past.name = clip.name.empty() ? track.name : clip.name;
                if (track.locked && past.locked.isEmpty()) { past.locked = track.name; }
            }
        }
        return past;
    }
    // Shorter than its clips: says what runs past, and offers to trim them to
    // the new end.
    motion::ui::Remark tooShort(double length, const Past& past) {
        const auto grid = processor.document.project().timeGrid();
        const auto shown = [&grid](double value) { return juce::String(grid.durationLabel(0, value)); };
        const auto brief = [](const juce::String& name) { return name.length() > 28 ? name.substring(0, 27).trimEnd() + juce::String::fromUTF8("\xe2\x80\xa6") : name; };
        const auto one = past.count == 1;
        const auto who = one ? brief(past.name) : juce::String(past.count) + " clips";
        if (past.locked.isNotEmpty()) { return motion::ui::Remark::refused(who + (one ? " runs past " : " run past ") + shown(length) + ". Unlock " + brief(past.locked) + " to trim " + (one ? "it" : "them")); }
        const auto words = past.gone == past.count ? who + (one ? " is past " : " are past ") + shown(length) + " and would be deleted"
            : who + (one ? " runs past " : " run past ") + shown(length) + (past.gone > 0 ? ", " + juce::String(past.gone) + " would be deleted" : juce::String());
        const auto label = "Trim to " + shown(length);
        return {motion::ui::Remark::Kind::question, words, {{label, [this, length, label] { return processor.document.trimTo(length, label); }}, {"Keep " + shown(processor.document.project().duration), {}}}};
    }
    // The project's, so every composition in it: one undo step.
    void applySampleRate() {
        const auto index = sampleRate.getSelectedId() - 1;
        if (index < 0 || index >= static_cast<int>(sampleRates.size())) { return; }
        const auto rate = sampleRates[static_cast<std::size_t>(index)];
        if (std::abs(processor.document.mainProject().sampleRate - rate) >= .5) {
            processor.document.edit("Change the sample rate", [rate](motion::Project& project) { project.sampleRate = rate; });
        }
    }
    // A typed rate, without its "fps", to three places at most.
    static juce::String rateText(double rate) {
        auto text = juce::String(rate, 3);
        while (text.containsChar('.') && (text.endsWithChar('0') || text.endsWithChar('.'))) { text = text.dropLastCharacters(1); }
        return text + " fps";
    }
    std::optional<motion::ui::Remark> takeFrameRate(const juce::String& text) {
        const auto typed = motion::ui::parseNumber(text, "fps");
        if (!typed.has_value()) { return motion::ui::Remark::refused(motion::ui::typeInstead(text, "Type a rate, like 23.976")); }
        const auto rate = std::clamp(*typed, minimumRate, maximumRate);
        setFrameRate(rate);
        if (rate == *typed) { return std::nullopt; }
        return motion::ui::Remark::clamped(rateText(rate) + (rate < *typed ? " is the most" : " is the least"));
    }
    void setFrameRate(double rate) {
        if (std::abs(processor.document.project().frameRate - rate) < 1.0e-9) { return; }
        processor.document.edit("Change frame rate", [rate](motion::Project& project) { project.frameRate = rate; });
    }
    // What a video exports at (and a source prepares frames for at most).
    static constexpr double minimumRate = 10, maximumRate = 240;
    // A beat grid of a whole bar stays a whole bar.
    void applyMeter() {
        const auto beats = meter.getSelectedId();
        if (beats < 2 || beats > 7 || beats == processor.document.project().beatsPerBar) { return; }
        processor.document.edit("Change meter", [beats](motion::Project& project) {
            if (std::abs(project.snapBeats - project.beatsPerBar) < 1.0e-9) { project.snapBeats = beats; }
            project.beatsPerBar = beats;
        });
    }
    MotionProcessor& processor;
    MotionProjectAbout aboutSection;
    bool shown = false, updating = false;
    juce::Label timingTitle, formatTitle;
    motion::ui::TypedLabel length;
    std::array<juce::Label, 3> timingCaptions;
    std::array<juce::Label, 2> formatCaptions;
    motion::ui::TypedCombo frameRate;
    juce::ComboBox meter, sampleRate;
    MotionCanvasField canvas;
};
