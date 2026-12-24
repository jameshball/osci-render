#pragma once

#include "../MotionProcessor.h"
#include "FormControls.h"
#include "MotionStyle.h"
#include "ScrubField.h"
#include <array>
#include <functional>
#include <optional>

// How a selected clip's image, video or shared picture is traced, under its
// timing in Properties. The settings belong to the source, so every clip of
// it follows; a change traces it again, and can be undone.
class MotionSourceSettingsPanel final : public juce::Component {
public:
    explicit MotionSourceSettingsPanel(MotionProcessor& owner) : processor(owner) {
        setName("Source settings inspector");
        motion::style::inspector::styleHeading(title, {});
        addAndMakeVisible(title);
        note.setFont(motion::style::caption());
        note.setColour(juce::Label::textColourId, osci::Colours::textSubtle());
        note.setJustificationType(juce::Justification::centredRight);
        note.setBorderSize({});
        addAndMakeVisible(note);
        mode.setTooltip("Sketch draws what stands out, as a pencil would: best for faces. Outlines follow the picture's edges. Scanlines fill it with horizontal passes. Hilbert draws one curve, denser where brighter, which shows on any scope.");
        mode.onChange = [this](int index) {
            auto next = current();
            auto& raster = next;
            const auto previous = raster.mode;
            raster.mode = modes[static_cast<std::size_t>(index)];
            // Detail and points left as the last trace had them follow the
            // new one's; ones chosen stay.
            if (raster.resolution == defaultResolution(previous)) { raster.resolution = defaultResolution(raster.mode); }
            if (raster.pointsPerFrame == defaultPoints(previous)) { raster.pointsPerFrame = defaultPoints(raster.mode); }
            if (raster.mode == motion::RasterSettings::Mode::hilbert && previous != raster.mode) { raster.shading = defaultShading(processor.document.project().scope.xyOnly); }
            apply(next);
        };
        addAndMakeVisible(mode);
        const std::array<const char*, fieldCount> names {"Lines", "Threshold", "Detail", "Points", "Invert", "Smooth", "Frame rate"};
        for (std::size_t index = 0; index < fieldCount; ++index) {
            motion::style::inspector::styleCaption(captions[index], names[index]);
            addChildComponent(captions[index]);
        }
        lines.setName("Sketch lines");
        lines.setTitle("Sketch lines");
        lines.setSpec(linesSpec);
        lines.setTooltip("How much of the picture is drawn");
        threshold.setName("Image threshold");
        threshold.setTitle("Image threshold");
        threshold.setSpec(thresholdSpec);
        threshold.setTooltip("Pixels darker than this are blanked");
        frameRate.setName("Video frame rate");
        frameRate.setTitle("Video frame rate");
        frameRate.setSpec(frameRateSpec);
        frameRate.setTooltip("Frames traced each second of the video");
        // A drag previews its number; the source prepares once, on release.
        for (auto* field : {&lines, &threshold, &frameRate}) {
            field->onCommit = [this](double) { applyFields(); };
            field->onEnd = [this] { applyFields(); };
            addChildComponent(field);
        }
        detail.setName("Image detail");
        detail.setTitle("Image detail");
        detail.setTooltip("The size the picture is traced at; lower simplifies outlines");
        points.setName("Image points per frame");
        points.setTitle("Image points per frame");
        points.setTooltip("Points drawn each frame; more draws a complex picture in full");
        shading.setTooltip("How the curve shows brightness. Density: by how dense it is, on any scope. Brightness: in the picture's colours, for a scope with brightness (XYRGB).");
        shading.onChange = [this](int) { applyFields(); };
        addChildComponent(shading);
        for (auto* combo : {&detail, &points}) {
            motion::style::styleField(*combo);
            combo->onChange = [this] { applyFields(); };
            addChildComponent(combo);
        }
        invert.setTooltip("For dark artwork on a light background");
        smooth.setTooltip("Draws slopes and curves as a pen would, instead of in pixel steps");
        for (auto* field : {&invert, &smooth}) {
            field->toggle.onClick = [this] { applyFields(); };
            addChildComponent(field);
        }
    }

    std::function<void(motion::Id, motion::RasterSettings)> onApply;
    std::function<void()> onHeightChanged;

    // A change being prepared shows here until the source has it, or until
    // it fails.
    void clearPending() { pending.reset(); refresh(); }
    void setSelection(motion::Id clip) {
        selected = clip;
        refresh();
    }
    int preferredHeight() const {
        const auto* asset = sourceAsset();
        if (asset == nullptr) { return 0; }
        const auto visible = visibleFields();
        const auto shown = static_cast<int>(std::count(visible.begin(), visible.end(), true));
        const auto lines = (shown + 1) / 2 + (hilbert() ? 2 : 1);
        // Spaced as Timing above is.
        return motion::style::inspector::headingHeight + motion::style::gap + lines * motion::style::inspector::row + 4;
    }
    void refresh() {
        const auto previous = lastHeight;
        const auto* asset = sourceAsset();
        if (pending.has_value() && (asset == nullptr || asset->id != pending->id || asset != pending->base)) { pending.reset(); }
        if (asset != nullptr) {
            const auto raster = current();
            title.setText("Trace", juce::dontSendNotification);
            const auto uses = processor.document.assetUses(asset->id);
            note.setText(uses > 1 ? "Used by " + juce::String(static_cast<juce::int64>(uses)) + " clips" : juce::String(), juce::dontSendNotification);
            mode.setSelected(static_cast<int>(std::find(modes.begin(), modes.end(), raster.mode) - modes.begin()));
            lines.setValue(raster.lines * 100);
            threshold.setValue(std::clamp(raster.threshold * 100, 0.0, 100.0));
            frameRate.setValue(raster.videoFrameRate);
            fillChoices(detail, {64, 128, 256, 512}, raster.resolution, " px");
            fillChoices(points, {512, 1024, 2048, 4096, 8192, 16384}, static_cast<int>(raster.pointsPerFrame), {});
            shading.setSelected(raster.shading == motion::RasterSettings::Shading::colour ? 1 : 0);
            invert.toggle.setToggleState(raster.invert, juce::dontSendNotification);
            smooth.toggle.setToggleState(raster.smooth, juce::dontSendNotification);
            const auto locked = isLocked();
            for (auto* component : std::initializer_list<juce::Component*> {&mode, &lines, &threshold, &frameRate, &detail, &points, &shading, &invert, &smooth}) { component->setEnabled(!locked); }
        }
        lastHeight = preferredHeight();
        resized();
        if (lastHeight != previous && onHeightChanged) { onHeightChanged(); }
    }
    void resized() override {
        auto area = getLocalBounds();
        auto heading = area.removeFromTop(motion::style::inspector::headingHeight);
        title.setBounds(heading);
        note.setBounds(heading);
        area.removeFromTop(motion::style::gap);
        // The full width, as nothing here can be keyed; how a Hilbert curve
        // shades under the trace.
        mode.setBounds(area.removeFromTop(motion::style::inspector::row).reduced(0, 3));
        shading.setVisible(hilbert());
        if (hilbert()) { shading.setBounds(area.removeFromTop(motion::style::inspector::row).reduced(0, 3)); }
        const auto visible = visibleFields();
        const std::array<juce::Component*, fieldCount> fields {&lines, &threshold, &detail, &points, &invert, &smooth, &frameRate};
        for (std::size_t index = 0; index < fieldCount; ++index) {
            fields[index]->setVisible(visible[index]);
            captions[index].setVisible(visible[index]);
        }
        motion::style::inspector::layoutFields(area, captions, fields, true);
    }

private:
    static constexpr std::size_t fieldCount = 7;
    // As the control shows them, left to right.
    static constexpr std::array modes {motion::RasterSettings::Mode::sketch, motion::RasterSettings::Mode::contours, motion::RasterSettings::Mode::scanlines, motion::RasterSettings::Mode::hilbert};
    static constexpr motion::PropertySpec linesSpec {"source.lines", "Lines", "Image", "", 0, 100, 50, .5, 0, "%"};
    static constexpr motion::PropertySpec thresholdSpec {"source.threshold", "Threshold", "Image", "", 0, 100, 2, .1, 1, "%"};
    static constexpr motion::PropertySpec frameRateSpec {"source.frameRate", "Frame rate", "Video", "", 1, 120, 30, .5, 1, " fps"};
    static int defaultResolution(motion::RasterSettings::Mode mode) { return mode == motion::RasterSettings::Mode::scanlines ? 64 : motion::RasterSettings().resolution; }
    static std::size_t defaultPoints(motion::RasterSettings::Mode mode) { return mode == motion::RasterSettings::Mode::hilbert ? 16384 : motion::RasterSettings().pointsPerFrame; }

public:
    // A Hilbert curve shows brightness by density on a scope with X and Y
    // alone, and in colour on one with brightness.
    static motion::RasterSettings::Shading defaultShading(bool xyOnly) { return xyOnly ? motion::RasterSettings::Shading::density : motion::RasterSettings::Shading::colour; }
    // What a change from `from` to `to` is called in Undo.
    static juce::String changeName(const motion::Asset& asset, const motion::RasterSettings& from, const motion::RasterSettings& to) {
        const juce::String kind = osci::files::isVideo(asset.extension) ? "video" : "image";
        using Mode = motion::RasterSettings::Mode;
        if (from.mode != to.mode) { return "Trace " + kind + (to.mode == Mode::scanlines ? " as scanlines" : to.mode == Mode::hilbert ? " as a Hilbert curve" : to.mode == Mode::sketch ? " as a sketch" : " as outlines"); }
        if (from.resolution != to.resolution) { return "Change " + kind + " detail"; }
        if (from.pointsPerFrame != to.pointsPerFrame) { return "Change points per frame"; }
        if (from.lines != to.lines) { return "Change " + kind + " lines"; }
        if (from.threshold != to.threshold) { return "Change " + kind + " threshold"; }
        if (from.invert != to.invert) { return to.invert ? "Invert " + kind : "Stop inverting " + kind; }
        if (from.smooth != to.smooth) { return to.smooth ? "Smooth " + kind : "Stop smoothing " + kind; }
        if (from.videoFrameRate != to.videoFrameRate) { return "Change video frame rate"; }
        if (from.shading != to.shading) { return to.shading == motion::RasterSettings::Shading::colour ? "Shade by brightness" : "Shade by density"; }
        return "Change " + kind + " settings";
    }
    // Whether this panel holds `asset`'s settings.
    static bool holds(const motion::Asset& asset) {
        const auto extension = asset.extension.toLowerCase();
        if (motion::texture::isSource(extension)) { return true; }
        return asset.liveIdentity == nullptr && (osci::files::isVideo(extension) || osci::files::isImage(extension));
    }

private:
    // A switch in a field, its caption laid over it as the others' are.
    struct SwitchField final : public juce::Component, public juce::SettableTooltipClient {
        explicit SwitchField(const juce::String& name) : toggle(name) {
            setName(name + " field");
            addAndMakeVisible(toggle);
        }
        void paint(juce::Graphics& g) override {
            g.setColour(motion::style::fieldFill(*this).withMultipliedAlpha(isEnabled() ? 1.0f : .6f));
            g.fillRoundedRectangle(getLocalBounds().toFloat(), static_cast<float>(motion::style::radiusControl));
        }
        void resized() override { toggle.setBounds(getLocalBounds().removeFromRight(motion::ui::Switch::width + 12)); }
        motion::ui::Switch toggle;
    };

    std::array<bool, fieldCount> visibleFields() const {
        const auto* asset = sourceAsset();
        if (asset == nullptr) { return {}; }
        const auto video = osci::files::isVideo(asset->extension);
        // A sketch works out what to leave out, and is always drawn in full.
        if (current().mode == motion::RasterSettings::Mode::sketch) { return {true, false, true, false, false, false, video}; }
        return {false, true, true, true, true, current().mode == motion::RasterSettings::Mode::contours, video};
    }
    bool hilbert() const {
        return sourceAsset() != nullptr && current().mode == motion::RasterSettings::Mode::hilbert;
    }
    static void fillChoices(juce::ComboBox& combo, std::vector<int> choices, int chosen, const juce::String& unit) {
        if (std::find(choices.begin(), choices.end(), chosen) == choices.end()) {
            choices.push_back(chosen);
            std::sort(choices.begin(), choices.end());
        }
        combo.clear(juce::dontSendNotification);
        for (std::size_t index = 0; index < choices.size(); ++index) { combo.addItem(juce::String(choices[index]) + unit, choices[index]); }
        combo.setSelectedId(chosen, juce::dontSendNotification);
    }
    const motion::Asset* sourceAsset() const {
        const auto& project = processor.document.project();
        const auto* clip = motion::findClip(project, selected);
        auto asset = clip != nullptr ? motion::findAsset(project.assets, clip->asset) : nullptr;
        // A shared picture is the main composition's, wherever it's used.
        if (asset == nullptr && clip != nullptr) { asset = motion::findAsset(processor.document.mainProject().assets, clip->asset); }
        return asset != nullptr && holds(*asset) && !asset->missing ? asset.get() : nullptr;
    }
    bool isLocked() const {
        const auto* track = motion::findClipTrack(processor.document.project(), selected);
        return track != nullptr && track->locked;
    }
    motion::RasterSettings current() const {
        const auto* asset = sourceAsset();
        if (asset == nullptr) { return {}; }
        return pending.has_value() ? pending->settings : asset->rasterSettings;
    }
    void applyFields() {
        auto next = current();
        auto& raster = next;
        raster.lines = lines.getValue() / 100.0;
        raster.threshold = threshold.getValue() / 100.0;
        raster.videoFrameRate = frameRate.getValue();
        if (detail.getSelectedId() > 0) { raster.resolution = detail.getSelectedId(); }
        if (points.getSelectedId() > 0) { raster.pointsPerFrame = static_cast<std::size_t>(points.getSelectedId()); }
        raster.shading = shading.getSelected() == 1 ? motion::RasterSettings::Shading::colour : motion::RasterSettings::Shading::density;
        raster.invert = invert.toggle.getToggleState();
        raster.smooth = smooth.toggle.getToggleState();
        apply(next);
    }
    void apply(const motion::RasterSettings& next) {
        const auto* asset = sourceAsset();
        if (asset == nullptr || isLocked() || next == current() || !next.validate().empty()) { refresh(); return; }
        pending = Pending {asset->id, asset, next};
        if (onApply) { onApply(asset->id, next); }
        refresh();
    }

    struct Pending {
        motion::Id id;
        const motion::Asset* base;
        motion::RasterSettings settings;
    };
    MotionProcessor& processor;
    motion::Id selected = 0;
    int lastHeight = 0;
    std::optional<Pending> pending;
    juce::Label title, note;
    motion::ui::SegmentedControl mode {"Image trace mode", {"Sketch", "Outlines", "Scanlines", "Hilbert"}};
    std::array<juce::Label, fieldCount> captions;
    motion::ui::ScrubField lines, threshold, frameRate;
    juce::ComboBox detail, points;
    motion::ui::SegmentedControl shading {"Image shading", {"Density", "Brightness"}};
    SwitchField invert {"Invert image"}, smooth {"Smooth outlines"};
};
