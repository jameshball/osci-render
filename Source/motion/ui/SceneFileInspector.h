#pragma once

#include "../MotionProcessor.h"
#include "MotionStyle.h"
#include <functional>

// A 3D scene's file, one row under Surface in its group's Properties: its name,
// and Update, which reads it again. Update is green once the file has
// changed since it was read.
class MotionSceneFileInspector final : public juce::Component {
public:
    explicit MotionSceneFileInspector(MotionProcessor& owner) : processor(owner) {
        setName("3D scene file inspector");
        motion::style::inspector::styleCaption(caption, "File");
        caption.setBorderSize({});
        addAndMakeVisible(caption);
        file.setName("3D scene file");
        file.setFont(motion::style::body());
        file.setBorderSize({});
        file.setMinimumHorizontalScale(1.0f);
        addAndMakeVisible(file);
        update.setButtonText("Update");
        update.setName("Update 3D scene");
        update.setTooltip("Reads the file again. Lights, surfaces, effects, and any motion you have changed stay as they are.");
        update.onClick = [this] { if (onUpdate) { onUpdate(selected); } };
        addAndMakeVisible(update);
    }
    std::function<void(motion::Id)> onUpdate;
    std::function<void()> onHeightChanged;
    // Whether a scene's file is newer than what was read of it.
    std::function<bool(motion::Id)> hasChanged;

    void setSelection(motion::Id group) {
        selected = group;
        refresh();
    }
    int preferredHeight() const { return link() != nullptr ? motion::style::inspector::row : 0; }
    void refresh() {
        const auto previous = lastHeight;
        lastHeight = preferredHeight();
        if (const auto* scene = link()) {
            const auto name = juce::File::createFileWithoutCheckingPath(scene->file).getFileName();
            if (file.getText() != name) { file.setText(name, juce::dontSendNotification); }
            file.setTooltip(scene->file);
            const auto changed = hasChanged && hasChanged(selected);
            if (changed != highlighted) {
                highlighted = changed;
                if (changed) { motion::style::makePrimary(update); } else { update.removeColour(juce::TextButton::buttonColourId); }
                update.repaint();
            }
        }
        resized();
        if (lastHeight != previous && onHeightChanged) { onHeightChanged(); }
    }
    void resized() override {
        const motion::style::PropertyGrid grid(getWidth());
        auto row = getLocalBounds().removeFromTop(motion::style::inspector::row).reduced(0, 2);
        caption.setBounds(row.removeFromLeft(54));
        update.setBounds(row.removeFromRight(76));
        row.removeFromRight(motion::style::gap * 2);
        file.setBounds(row);
    }

private:
    const motion::SceneLink* link() const {
        const auto* group = motion::findGroup(processor.document.project(), selected);
        return group != nullptr && group->scene ? &group->scene : nullptr;
    }

    MotionProcessor& processor;
    motion::Id selected = 0;
    int lastHeight = 0;
    bool highlighted = false;
    juce::Label caption, file;
    juce::TextButton update;
};
