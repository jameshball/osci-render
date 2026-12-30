#pragma once

#include "../MotionProcessor.h"
#include "TypedLabel.h"
#include "TypedNumber.h"
#include <array>
#include <functional>

// A clip's timing, shown as the first section of the Properties inspector.
// Times use the ruler's format; the document converts musical clips back into
// their canonical beat domain.
class MotionClipTimingPanel : public juce::Component {
public:
    explicit MotionClipTimingPanel(MotionProcessor& owner) : processor(owner) {
        setName("Clip timing inspector");
        motion::style::inspector::styleHeading(title, "Timing");
        addAndMakeVisible(title);
        const std::array<const char*, 4> labels {"Start", "Duration", "Offset", "Speed"};
        const std::array<const char*, 4> names {"Clip start", "Clip duration", "Clip source offset", "Clip speed"};
        const std::array<juce::String, 4> hints {"Type " + motion::style::timeHint(), "Type " + motion::style::lengthHint(), "Slips the source and its animation inside the clip",
            "Playback multiplier; the clip's duration stays the same"};
        for (std::size_t i = 0; i < values.size(); ++i) {
            motion::style::inspector::styleCaption(captions[i], labels[i]);
            addAndMakeVisible(captions[i]);
            auto& value = values[i];
            value.setName(names[i]);
            value.setTitle(names[i]);
            value.setEditable(false, true);
            value.setJustificationType(juce::Justification::centredRight);
            value.setFont(motion::style::body());
            value.setColour(juce::Label::backgroundColourId, osci::Colours::veryDark());
            value.setTooltip(hints[i]);
            value.onEditorShow = [this] { editRevision = processor.document.revision(); editGeneration = processor.document.generation(); };
            value.take = [this, i](const juce::String& text) { return take(i, text); };
            value.onSettled = [this] { refresh(); };
            addAndMakeVisible(value);
        }
        details.setFont(motion::style::caption());
        details.setColour(juce::Label::textColourId, osci::Colours::textMuted());
        details.setJustificationType(juce::Justification::centredLeft);
        details.setBorderSize({});
        addAndMakeVisible(details);
        status.setFont(motion::style::caption());
        status.setColour(juce::Label::textColourId, osci::Colours::textMuted());
        status.setJustificationType(juce::Justification::topLeft);
        addAndMakeVisible(status);
        refresh();
    }
    // The duration, for "Edit clip timing" to go to.
    juce::Component& durationField() { return values[1]; }
    void setSelection(motion::Id id) {
        if (id != selected) { discardEditors(); selected = id; }
        refresh();
    }
    std::function<void()> onHeightChanged;
    bool hasClip() const { return findClip() != nullptr; }
    int preferredHeight() const { return hasClip() ? motion::style::inspector::headingHeight + motion::style::gap + (slips() ? 2 : 1) * motion::style::inspector::row + (status.isVisible() ? 30 : 0) + 4 : 0; }
    void refresh() {
        if (editGeneration != processor.document.generation() || editRevision != processor.document.revision()) { discardEditors(); }
        const auto* clip = findClip();
        const bool locked = isLocked();
        const auto previousHeight = preferredHeight();
        const auto timing = clip != nullptr ? clip->timing(processor.document.project().tempo()) : motion::ClipTiming();
        const auto grid = processor.document.project().timeGrid();
        const std::array<juce::String, 4> current {juce::String(grid.positionLabel(timing.start)), juce::String(grid.durationLabel(timing.start, timing.end())), format(timing.offset) + "s", format(timing.rate)};
        for (std::size_t i = 0; i < values.size(); ++i) {
            const auto applies = i < 2 || slips();
            values[i].setVisible(applies);
            captions[i].setVisible(applies);
            values[i].setEnabled(clip != nullptr && !locked);
            if (!values[i].isBeingEdited()) { values[i].setText(current[i], juce::dontSendNotification); }
        }
        // Which clock the clip keeps: only the exception, a clip in bars and
        // beats, says so on the heading line; both say so in its tooltip.
        const auto beats = clip != nullptr && clip->timeBase == motion::ClipTimeBase::beats;
        details.setText(beats ? "follows tempo" : juce::String(), juce::dontSendNotification);
        const juce::String clock = clip == nullptr ? juce::String() : beats ? "Follows tempo: keeps its place in bars and beats when the tempo changes"
            : "Ignores tempo: keeps its time in seconds when the tempo changes";
        title.setTooltip(clock);
        details.setTooltip(clock);
        status.setText(locked ? "Track locked: timing is read-only." : juce::String(), juce::dontSendNotification);
        status.setVisible(clip != nullptr && status.getText().isNotEmpty());
        setVisible(clip != nullptr);
        resized();
        if (preferredHeight() != previousHeight && onHeightChanged) { onHeightChanged(); }
    }
    void resized() override {
        auto area = getLocalBounds();
        auto heading = area.removeFromTop(motion::style::inspector::headingHeight);
        // A clip that follows tempo says so beside the heading: "Timing  follows tempo".
        title.setBounds(heading);
        details.setBounds(heading.withTrimmedLeft(juce::roundToInt(juce::TextLayout::getStringWidth(title.getFont(), title.getText())) + 8));
        // Rows a gap below the heading, as Properties' sections have them.
        area.removeFromTop(motion::style::gap);
        motion::style::inspector::layoutFields(area, captions, {&values[0], &values[1], &values[2], &values[3]}, true);
        status.setBounds(area.removeFromTop(30));
    }
    // Three decimals, more only when the value needs them (no trailing zeros).
    static juce::String format(double value) {
        auto text = juce::String(value, 6);
        while (text.contains(".") && text.endsWithChar('0') && text.length() - text.indexOfChar('.') > 4) { text = text.dropLastCharacters(1); }
        return text;
    }
private:
    // A live picture or sound has no other moment to slip or speed to, so those stay
    // out of the way unless they have been changed (they still move its keys).
    bool slips() const {
        const auto* clip = findClip();
        if (clip == nullptr) { return true; }
        const auto asset = motion::findAsset(processor.document.mainProject().assets, clip->asset);
        const auto timing = clip->timing(processor.document.project().tempo());
        return asset == nullptr || asset->liveIdentity == nullptr || (!motion::texture::isSource(asset->extension) && !motion::livesound::isSource(asset->extension)) || timing.offset != 0 || timing.rate != 1;
    }
    const motion::Clip* findClip() const { return motion::findClip(processor.document.project(), selected); }
    bool isLocked() const {
        const auto* track = motion::findClipTrack(processor.document.project(), selected);
        return track != nullptr && track->locked;
    }
    void discardEditors() {
        for (auto& value : values) {
            value.note.withdraw();
            value.hideEditor(true);
        }
    }
    std::optional<motion::ui::Remark> take(std::size_t index, const juce::String& typed) {
        using motion::ui::Remark;
        const auto* clip = findClip();
        if (clip == nullptr || isLocked() || editGeneration != processor.document.generation() || editRevision != processor.document.revision()) { return std::nullopt; }
        const auto text = typed.trim();
        auto timing = clip->timing(processor.document.project().tempo());
        const auto grid = processor.document.project().timeGrid();
        if (index < 2) {
            const auto parsed = index == 0 ? grid.parsePosition(text.toStdString()) : grid.parseDuration(text.toStdString(), timing.start);
            if (!parsed.has_value()) {
                const auto help = grid.help(text.toStdString());
                return Remark::refused(!help.empty() ? juce::String(help) : index == 0 ? "Type a time, like " + juce::String(grid.positionLabel(timing.start > 0 ? timing.start : 1)) : "Type a length, like " + juce::String(grid.durationLabel(timing.start, timing.end())));
            }
            if (index == 0) { timing.moveTo(*parsed); } else { timing.setDuration(*parsed); }
        } else {
            // Offset is in seconds; its "s" is optional.
            const auto parsed = motion::ui::parseNumber(text, index == 2 ? "s" : "");
            if (!parsed.has_value()) { return Remark::refused(motion::ui::typeInstead(text, "Type a number, like 1.5")); }
            (index == 2 ? timing.offset : timing.rate) = *parsed;
        }
        if (!timing.valid() || !timing.withinLimits()) {
            static constexpr std::array<const char*, 4> limits {"A clip ends within 24 hours", "A clip is longer than 0s and ends within 24 hours", "An offset is up to 24 hours", "Type a speed above 0, up to 1000"};
            return Remark::refused(limits[index]);
        }
        const auto result = processor.document.setClipTiming(selected, timing);
        return result.failed() ? std::optional(Remark::failed(result)) : std::nullopt;
    }
    MotionProcessor& processor;
    motion::Id selected = 0;
    std::uint64_t editRevision = 0, editGeneration = 0;
    std::array<juce::Label, 4> captions;
    std::array<motion::ui::TypedLabel, 4> values;
    juce::Label title, details, status;
};
