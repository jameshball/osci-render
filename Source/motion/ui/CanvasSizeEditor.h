#pragma once

#include "../../visualiser/RecordingSettings.h"
#include "../model/Document.h"
#include "Sheet.h"
#include "ScrubField.h"
#include <array>
#include <optional>

// Shared framing controls for the output canvas and video export: a preset,
// then width and height, as form rows with the caption column the owner uses.
class MotionCanvasSizeEditor final : public juce::Component {
public:
    static constexpr int rows = 3;
    MotionCanvasSizeEditor(VisualiserRenderSize size, int captionWidth, int rowHeight, int rowGap) : caption(captionWidth), row(rowHeight), gap(rowGap) {
        for (auto* component : std::initializer_list<juce::Component*> { &preset, &presetLabel, &widthLabel, &heightLabel, &width, &height }) { addAndMakeVisible(component); }
        preset.setName("Canvas preset");
        preset.addItem("Custom", 1);
        preset.addItem("Square" + motion::style::dot() + "1024 " + juce::String::fromUTF8("\xc3\x97") + " 1024", 2);
        preset.addItem("Landscape" + motion::style::dot() + "1920 " + juce::String::fromUTF8("\xc3\x97") + " 1080", 3);
        preset.addItem("Portrait" + motion::style::dot() + "1080 " + juce::String::fromUTF8("\xc3\x97") + " 1920", 4);
        width.setName("Video width");
        height.setName("Video height");
        for (auto* label : { &presetLabel, &widthLabel, &heightLabel }) {
            label->setFont(motion::style::body());
            label->setColour(juce::Label::textColourId, osci::Colours::textMuted());
            label->setBorderSize({});
        }
        for (auto* field : { &width, &height }) {
            field->setSpec(sizeSpec);
            field->setFill(motion::style::fieldFill(*this));
            field->onChange = [this](double) { refreshPreset(); };
            field->onCommit = field->onChange;
        }
        setSizeValue(size);
        preset.onChange = [this] {
            switch (preset.getSelectedId()) {
                case 2: setSizeValue({ 1024, 1024 }); break;
                case 3: setSizeValue({ 1920, 1080 }); break;
                case 4: setSizeValue({ 1080, 1920 }); break;
                default: break;
            }
        };
    }
    int preferredHeight() const { return rows * row + (rows - 1) * gap; }
    std::function<void()> onChange;
    // Fields recess into whichever panel holds the editor.
    void parentHierarchyChanged() override {
        for (auto* field : { &width, &height }) { field->setFill(motion::style::fieldFill(*this)); }
    }
    std::optional<VisualiserRenderSize> value() const {
        const auto w = juce::roundToInt(width.getValue()), h = juce::roundToInt(height.getValue());
        if (w < smallest || w > largest || h < smallest || h > largest || w % 2 != 0 || h % 2 != 0) { return std::nullopt; }
        return VisualiserRenderSize { w, h };
    }
    void resized() override {
        auto bounds = getLocalBounds();
        auto line = bounds.removeFromTop(row);
        presetLabel.setBounds(line.removeFromLeft(caption));
        preset.setBounds(line);
        for (auto [label, field] : { std::pair { &widthLabel, &width }, std::pair { &heightLabel, &height } }) {
            bounds.removeFromTop(gap);
            line = bounds.removeFromTop(row);
            label->setBounds(line.removeFromLeft(caption));
            field->setBounds(line.removeFromLeft(motion::ui::Sheet::number));
        }
    }
private:
    void setSizeValue(VisualiserRenderSize size) {
        width.setValue(size.width);
        height.setValue(size.height);
        refreshPreset();
    }
    void refreshPreset() {
        const auto w = juce::roundToInt(width.getValue()), h = juce::roundToInt(height.getValue());
        const auto id = w == 1024 && h == 1024 ? 2 : w == 1920 && h == 1080 ? 3 : w == 1080 && h == 1920 ? 4 : 1;
        preset.setSelectedId(id, juce::dontSendNotification);
        if (onChange) { onChange(); }
    }
    int caption, row, gap;
    juce::ComboBox preset;
    // Sizes the renderer takes: even, from 128 to 4096 pixels.
    static constexpr int smallest = VisualiserGeometry::minCanvasDimension, largest = VisualiserGeometry::maxCanvasDimension;
    static constexpr motion::PropertySpec sizeSpec {"size", "Size", "", "", smallest, largest, 1024, 2, 0, " px"};
    juce::Label presetLabel { "Canvas preset caption", "Preset" }, widthLabel { "Video width caption", "Width" }, heightLabel { "Video height caption", "Height" };
    motion::ui::ScrubField width, height;
};

// The project's canvas set: an edit, saved and undone with it, wherever it
// is set from.
inline void setProjectCanvas(motion::Document& document, VisualiserRenderSize size) {
    const auto& current = document.mainProject().exportSettings;
    if (size.width == current.width && size.height == current.height) { return; }
    document.edit("Change the canvas", [size](motion::Project& project) {
        project.exportSettings.width = size.width;
        project.exportSettings.height = size.height;
    });
}

// The project's canvas as a field: the presets, then Custom... for any
// size. The field shows the size; the list names the shapes. Composition's
// Format and Export video share it, so the canvas is set the same way in
// both.
class MotionCanvasField final : public juce::ComboBox {
public:
    MotionCanvasField() {
        setTitle("Canvas");
        setTooltip("The picture's size: what the Preview frames and a video is exported at");
        for (std::size_t index = 0; index < presets.size(); ++index) {
            addItem(juce::String(presets[index].name) + motion::style::dot() + sizeText(presets[index].size), static_cast<int>(index) + 2);
        }
        addSeparator();
        addItem("Custom...", 1);
        motion::style::styleField(*this);
        juce::ComboBox::onChange = [this] {
            if (updating) { return; }
            const auto id = getSelectedId();
            const auto index = id - 2;
            // The field goes back to the size until a choice is applied.
            show(shown);
            if (id == 1) {
                if (onCustom) { onCustom(); }
            } else if (index >= 0 && index < static_cast<int>(presets.size()) && onPreset) {
                onPreset(presets[static_cast<std::size_t>(index)].size);
            }
        };
    }
    // A preset chosen, or Custom... (open the canvas popover from this field).
    std::function<void(VisualiserRenderSize)> onPreset;
    std::function<void()> onCustom;
    // The size alone, preset or not: no item has that text, so a preset
    // picked again still applies.
    void show(VisualiserRenderSize size) {
        shown = size;
        updating = true;
        setText(sizeText(size), juce::dontSendNotification);
        updating = false;
    }
    static juce::String sizeText(VisualiserRenderSize size) { return juce::String(size.width) + juce::String::fromUTF8(" \xc3\x97 ") + juce::String(size.height); }

private:
    struct Preset {
        const char* name;
        VisualiserRenderSize size;
    };
    static constexpr std::array<Preset, 3> presets {{{"Square", {1024, 1024}}, {"Landscape", {1920, 1080}}, {"Portrait", {1080, 1920}}}};
    VisualiserRenderSize shown {1024, 1024};
    bool updating = false;
};

// The output canvas at any size, from Custom... in a Canvas field.
class MotionCanvasSettings final : public motion::ui::Popover {
public:
    explicit MotionCanvasSettings(VisualiserRenderSize size) : Popover("Canvas", "Apply", "Apply canvas"), canvas(size, caption, row, rowGap) {
        addAndMakeVisible(canvas);
        canvas.onChange = [this] { setError({}); };
        primary.onClick = [this] {
            const auto value = canvas.value();
            if (!value.has_value()) { setError(juce::String::fromUTF8("Even sizes, 128\xe2\x80\x93" "4096 px")); return; }
            if (onApply) { onApply(*value); }
        };
        setSize(widthFor(284), heightFor(MotionCanvasSizeEditor::rows));
    }
    std::function<void(VisualiserRenderSize)> onApply;

protected:
    void layoutBody(juce::Rectangle<int> area) override { canvas.setBounds(area.removeFromTop(canvas.preferredHeight())); }

private:
    MotionCanvasSizeEditor canvas;
};
