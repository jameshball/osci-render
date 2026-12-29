#pragma once

#include "Sheet.h"

// A 3D file that Blender opens, on a computer without one that can be found.
class MotionNeedsBlenderSheet final : public motion::ui::Sheet {
public:
    explicit MotionNeedsBlenderSheet(const juce::File& file) : Sheet("This file needs Blender", file.getFileName(), "Get Blender") {
        const auto kind = file.getFileExtension().toLowerCase();
        text.setText("osci-motion uses Blender to read " + kind + " files, and couldn't find it on this computer.\n\nInstall Blender (it's free), then add the file again. Or export an FBX or GLB, which doesn't need Blender.", juce::dontSendNotification);
        text.setFont(motion::style::body());
        text.setColour(juce::Label::textColourId, osci::Colours::text().withAlpha(.85f));
        text.setJustificationType(juce::Justification::topLeft);
        text.setBorderSize({});
        text.setMinimumHorizontalScale(1.0f);
        addAndMakeVisible(text);
        look.setButtonText("Find Blender...");
        look.setName("Find Blender");
        look.onClick = [this] { if (onFind) { onFind(); } };
        addAndMakeVisible(look);
        primary.onClick = [this] {
            juce::URL("https://www.blender.org/download/").launchInDefaultBrowser();
            close();
        };
        setSize(420, headerHeight + headerGap + bodyHeightOf + footerGap + footerHeight);
    }
    std::function<void()> onFind;
    // What was chosen isn't it: said here, over which nothing else shows.
    void notBlender(const juce::File& chosen) {
        text.setText(chosen.getFileName() + " isn't Blender.\n\nChoose the Blender app itself, or install it (it's free) and add the file again.", juce::dontSendNotification);
    }

    void resized() override {
        Sheet::resized();
        // Beside Get Blender, with Cancel the furthest from it.
        auto line = cancel.getBounds();
        look.setBounds(line.withLeft(line.getRight() - 124));
        cancel.setBounds(look.getBounds().withRight(look.getX() - 8).withLeft(look.getX() - 8 - 84));
    }

protected:
    void layoutBody(juce::Rectangle<int> area) override { text.setBounds(area); }

private:
    static constexpr int bodyHeightOf = 4 * lineHeight;
    juce::Label text;
    juce::TextButton look;
};
