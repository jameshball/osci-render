#pragma once

#include "MotionStyle.h"
#include "PreviewGesture.h"

#include "../MotionProcessor.h"
#include "ScrubField.h"
#include "FormControls.h"

// Below the Scope's animated rows (its Picture), its few fixed options on
// the same grid, under Display. Scope: the display the beam is shown on,
// which sets how it waits dark at each jump (Analog scope, Laser, Fast
// vector), XY only for a scope with no brightness input, or Custom, which
// shows the three timings (dwell, travel, settle). Then the overlay drawn
// over the beam, and upsampling. Timing edits are one undo step each; drags
// preview live and commit once.
class MotionScopePanel final : public juce::Component, private juce::ChangeListener, private juce::AudioProcessorParameter::Listener, private juce::AsyncUpdater {
public:
    // The scope has just been set to XY only.
    std::function<void()> onXYOnly;
    // Custom's timings have been shown or hidden.
    std::function<void()> onHeightChanged;
    explicit MotionScopePanel(MotionProcessor& owner) : processor(owner) {
        setName("Scope options");
        motion::style::inspector::styleHeading(displayTitle, "Display");
        addAndMakeVisible(displayTitle);
        for (auto [label, text] : {std::pair {&kindCaption, "Scope"}, std::pair {&overlayCaption, "Overlay"}, std::pair {&upsampleCaption, "Upsample"}}) { caption(*label, text); }
        kind.setName("Scope kind");
        kind.setTitle("Scope kind");
        for (std::size_t index = 0; index < motion::scopeProfilePresets.size(); ++index) {
            const auto& preset = motion::scopeProfilePresets[index];
            kind.addItem(juce::String(preset.name.data(), preset.name.size()), static_cast<int>(index + 1));
        }
        kind.addItem("XY only", xyOnlyId);
        kind.addItem("Custom", customId);
        kind.setTooltip("The display you use: how long the beam waits dark between shapes. XY only is a scope with no brightness input");
        motion::style::styleField(kind);
        kind.setJustificationType(juce::Justification::centredRight);
        kind.onChange = [this] {
            if (updating) { return; }
            choose(kind.getSelectedId());
        };
        addAndMakeVisible(kind);
        auto& parameters = processor.visualiserParameters;
        overlay.setName("Scope overlay");
        overlay.setTitle("Scope overlay");
        auto* screen = parameters.screenOverlay;
        // The shared parameter calls no overlay "Empty"; here it is "None".
        for (int id = 1; id <= screen->max.load(); ++id) { overlay.addItem(id == static_cast<int>(ScreenOverlay::Empty) ? juce::String("None") : screen->getText(screen->getNormalisedValue(static_cast<float>(id))), id); }
        motion::style::styleField(overlay);
        // Its value sits at the right of the value columns, like the values below it.
        overlay.setJustificationType(juce::Justification::centredRight);
        overlay.onChange = [this] {
            if (updating) { return; }
            processor.lastUndoParamId = {};
            processor.visualiserParameters.screenOverlay->setUnnormalisedValueNotifyingHost(static_cast<float>(overlay.getSelectedId()));
        };
        addAndMakeVisible(overlay);
        upsample.setName("Upsample audio");
        upsample.setTitle("Upsample audio");
        upsample.setTooltip(parameters.upsamplingEnabled->getDescription());
        upsample.onClick = [this] {
            processor.lastUndoParamId = {};
            processor.visualiserParameters.upsamplingEnabled->setBoolValueNotifyingHost(upsample.getToggleState());
        };
        addAndMakeVisible(upsample);
        for (std::size_t index = 0; index < fields.size(); ++index) {
            auto& field = fields[index];
            const auto& spec = specs[index];
            const auto label = juce::String(spec.label.data(), spec.label.size());
            caption(field.caption, label);
            field.editor.setSpec(spec);
            field.editor.setName("Scope " + label.toLowerCase());
            field.editor.setTitle("Scope " + label.toLowerCase());
            field.editor.setComponentID("motion.scope." + juce::String(spec.id.data(), spec.id.size()));
            field.editor.setTooltip(index == 0 ? "How long the beam stays dark at both ends of every jump"
                : index == 1 ? "Dark move time per unit of screen distance" : "Wait after each jump before drawing, for slow scopes and galvos");
            field.editor.onBegin = [this] { gesture.begin(); };
            field.editor.onChange = [this, index](double value) { previewValue(index, value); };
            field.editor.onEnd = [this] { endGesture(); };
            field.editor.onCancel = [this] { refresh(); };
            field.editor.onCommit = [this, index](double value) { commitValue(index, value); };
            addChildComponent(field.editor);
        }
        processor.document.addChangeListener(this);
        screen->addListener(this);
        parameters.upsamplingEnabled->addListener(this);
        refresh();
    }
    ~MotionScopePanel() override {
        processor.document.removeChangeListener(this);
        processor.visualiserParameters.screenOverlay->removeListener(this);
        processor.visualiserParameters.upsamplingEnabled->removeListener(this);
        cancelPendingUpdate();
    }

    // One section, opened like Properties' own: a hairline across the panel,
    // the heading, then rows on the grid.
    static constexpr int rowHeight = motion::style::controlHeight, rowGap = motion::style::gap;
    static constexpr int hairline = motion::style::gap, headingTop = 10, headingHeight = 26, headingBlock = headingHeight + motion::style::gap, sectionEnd = motion::style::padding + motion::style::gap;
    // Scope, Overlay and Upsample; Custom adds its three timings.
    int preferredHeight() const {
        const auto rows = 3 + (showsTimings() ? static_cast<int>(fields.size()) : 0);
        return hairline + headingBlock + rows * rowHeight + (rows - 1) * rowGap + sectionEnd;
    }
    // Custom, so its timings show: what search does to reveal one.
    void showTimings() {
        if (showsTimings()) { return; }
        custom = true;
        refresh();
        if (onHeightChanged) { onHeightChanged(); }
    }
    void paint(juce::Graphics& g) override {
        g.setColour(motion::style::hairline());
        g.fillRect(0, rule + motion::style::Unfold::offsetAt(*this, rule), getWidth(), 1);
    }

    void refresh() {
        if (gesture.stale()) { gesture.reset(); }
        const auto& parameters = processor.visualiserParameters;
        const auto& scope = processor.document.project().scope;
        updating = true;
        kind.setSelectedId(shownKind(), juce::dontSendNotification);
        // The realistic screens need a square canvas.
        const auto square = VisualiserGeometry::isSquare(processor.recordingParameters.getCanvasSize());
        overlay.setItemEnabled(static_cast<int>(ScreenOverlay::Real), square);
        overlay.setItemEnabled(static_cast<int>(ScreenOverlay::VectorDisplay), square);
        overlay.setSelectedId(static_cast<int>(parameters.screenOverlay->getValueUnnormalised()), juce::dontSendNotification);
        upsample.setToggleState(parameters.upsamplingEnabled->getBoolValue(), juce::dontSendNotification);
        fields[0].editor.setValue(scope.dwellMicros);
        fields[1].editor.setValue(scope.travelMicrosPerUnit);
        fields[2].editor.setValue(scope.settleMicros);
        updating = false;
        layout();
    }

    void resized() override { layout(); }

private:
    static constexpr int xyOnlyId = 100, customId = 101;
    static constexpr auto specs = std::to_array<motion::PropertySpec>({
        {"dwell", "Dwell", "Scope", "", 0, motion::ScopeProfile::maximumDwellMicros, 12, 1, 0, " µs"},
        {"travel", "Travel per unit", "Scope", "", 0, motion::ScopeProfile::maximumTravelMicrosPerUnit, 30, 1, 0, " µs"},
        {"settle", "Settle", "Scope", "", 0, motion::ScopeProfile::maximumSettleMicros, 0, 1, 0, " µs"},
    });
    struct Field {
        juce::Label caption;
        motion::ui::ScrubField editor;
    };
    // XY only, a preset whose timings match, or Custom: chosen, or timings
    // no preset has.
    int shownKind() const {
        const auto& scope = processor.document.project().scope;
        if (scope.xyOnly) { return xyOnlyId; }
        if (custom) { return customId; }
        for (std::size_t index = 0; index < motion::scopeProfilePresets.size(); ++index) {
            auto profile = motion::scopeProfilePresets[index].profile;
            profile.freshOrder = scope.freshOrder;
            if (profile == scope) { return static_cast<int>(index + 1); }
        }
        return customId;
    }
    bool showsTimings() const { return shownKind() == customId; }
    void choose(int id) {
        const auto before = showsTimings();
        const auto current = processor.document.project().scope;
        custom = id == customId;
        if (id == xyOnlyId) {
            if (!current.xyOnly) {
                processor.document.edit("Set the scope to XY only", [](motion::Project& project) { project.scope.xyOnly = true; });
                if (onXYOnly) { onXYOnly(); }
            }
        } else if (id == customId) {
            // The timings as they are, now with brightness.
            if (current.xyOnly) { processor.document.edit("Give the scope brightness", [](motion::Project& project) { project.scope.xyOnly = false; }); }
        } else if (id >= 1 && id <= static_cast<int>(motion::scopeProfilePresets.size())) {
            const auto& preset = motion::scopeProfilePresets[static_cast<std::size_t>(id - 1)];
            auto profile = preset.profile;
            profile.freshOrder = current.freshOrder;
            if (!(profile == current)) {
                processor.document.edit("Set the scope to " + juce::String(preset.name.data(), preset.name.size()).toLowerCase(), [profile](motion::Project& project) { project.scope = profile; });
            }
        }
        refresh();
        if (before != showsTimings() && onHeightChanged) { onHeightChanged(); }
    }
    void layout() {
        auto area = getLocalBounds().reduced(motion::style::padding, 0);
        const motion::style::PropertyGrid grid(area.getWidth());
        const auto line = [&](juce::Label& caption) {
            auto row = area.removeFromTop(rowHeight);
            area.removeFromTop(rowGap);
            caption.setBounds(row.withWidth(grid.column + motion::style::gap + grid.column / 2));
            return row;
        };
        area.removeFromTop(hairline);
        rule = area.getY();
        auto heading = area.removeFromTop(headingBlock);
        displayTitle.setBounds(heading.withTrimmedTop(headingTop).withHeight(headingHeight - headingTop));
        // Choices span the value columns, ending where the values do.
        const auto choiceRow = [&](juce::Label& caption, juce::ComboBox& box) {
            box.setBounds(line(caption).withX(area.getX() + grid.column + motion::style::gap).withRight(area.getX() + grid.value + grid.column));
        };
        choiceRow(kindCaption, kind);
        // Custom's timings sit under the choice that shows them.
        const auto timings = showsTimings();
        for (auto& field : fields) {
            field.caption.setVisible(timings);
            field.editor.setVisible(timings);
            if (timings) { field.editor.setBounds(line(field.caption).withX(area.getX() + grid.value).withWidth(grid.column)); }
        }
        choiceRow(overlayCaption, overlay);
        // Switches end where the values do.
        upsample.setBounds(line(upsampleCaption).withX(area.getX() + grid.value + grid.column - motion::ui::Switch::width - 2).withWidth(motion::ui::Switch::width + 2));
        repaint();
    }
    void caption(juce::Label& label, const juce::String& text) {
        label.setText(text, juce::dontSendNotification);
        label.setFont(motion::style::caption());
        label.setColour(juce::Label::textColourId, osci::Colours::textMuted());
        addAndMakeVisible(label);
    }
    void changeListenerCallback(juce::ChangeBroadcaster*) override {
        const auto before = getHeight();
        refresh();
        if (before != preferredHeight() && onHeightChanged) { onHeightChanged(); }
    }
    void parameterValueChanged(int, float) override { triggerAsyncUpdate(); }
    void parameterGestureChanged(int, bool) override {}
    void handleAsyncUpdate() override { refresh(); }
    static void apply(motion::ScopeProfile& scope, std::size_t index, double value) {
        const auto clamped = specs[index].clamp(value);
        if (index == 0) {
            scope.dwellMicros = clamped;
        } else if (index == 1) {
            scope.travelMicrosPerUnit = clamped;
        } else {
            scope.settleMicros = clamped;
        }
    }
    void previewValue(std::size_t index, double value) {
        gesture.preview([index, value](motion::Project& project) { apply(project.scope, index, value); });
    }
    void endGesture() {
        gesture.commit("Change scope timing");
        refresh();
    }
    void commitValue(std::size_t index, double value) {
        auto scope = processor.document.project().scope;
        apply(scope, index, value);
        if (scope == processor.document.project().scope) { refresh(); return; }
        const auto control = "scope." + juce::String(specs[index].id.data(), specs[index].id.size());
        processor.document.editCoalesced("Change scope timing", control, [scope](motion::Project& project) { project.scope = scope; });
    }

    MotionProcessor& processor;
    juce::Label displayTitle, kindCaption, overlayCaption, upsampleCaption;
    juce::ComboBox kind, overlay;
    motion::ui::Switch upsample {"Upsample audio"};
    int rule = 0;
    std::array<Field, 3> fields;
    motion::ui::PreviewGesture gesture {processor.document};
    // Custom was chosen: its timings stay shown even when they match a preset.
    bool custom = false;
    bool updating = false;
};
