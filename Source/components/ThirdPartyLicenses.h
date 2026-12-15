#pragma once

#include <JuceHeader.h>
#include <osci_gui/osci_gui.h>

// The licenses of the open-source software a product ships. Each product's
// .jucer embeds a "third-party-*.txt" resource for every component it
// includes, so the list shows exactly what that product contains. A file
// starts with "Key: value" lines (Name, Version, License, URL), then a blank
// line, then the license text.
namespace ThirdPartyLicenses {

struct Notice {
    juce::String name, version, license, url, text;
};

inline juce::String reflow(const juce::String& text) {
    // License files are wrapped at ~72 columns; join each paragraph's lines so
    // they wrap to the reader's width instead. Headings, indented, listed and
    // numbered lines keep their own line, and divider lines are dropped.
    juce::StringArray lines;
    lines.addLines(text.trimEnd());
    juce::String result;
    bool previousJoinable = false;
    auto endParagraph = [&result] {
        if (result.isNotEmpty() && !result.endsWith("\n\n")) {
            result << (result.endsWith("\n") ? "\n" : "\n\n");
        }
    };
    for (auto& line : lines) {
        const auto trimmed = line.trim();
        if (trimmed.isEmpty() || trimmed.containsOnly("-=_*~# ")) {
            endParagraph();
            previousJoinable = false;
            continue;
        }
        const bool heading = trimmed.length() < 60 && trimmed.containsAnyOf("ABCDEFGHIJKLMNOPQRSTUVWXYZ") && trimmed == trimmed.toUpperCase();
        const bool startsItem = line.startsWithChar(' ') || line.startsWithChar('\t') || trimmed.startsWithChar('-') || trimmed.startsWithChar('*') || trimmed.startsWithChar('(') || (juce::CharacterFunctions::isDigit(trimmed[0]) && trimmed.upToFirstOccurrenceOf(" ", false, false).endsWithChar('.'));
        if (heading) {
            endParagraph();
            result << trimmed << "\n";
            previousJoinable = false;
            continue;
        }
        if (previousJoinable && !startsItem) {
            result << " " << trimmed;
        } else {
            if (result.isNotEmpty() && !result.endsWith("\n")) {
                result << "\n";
            }
            result << (startsItem ? line.trimEnd() : trimmed);
        }
        previousJoinable = true;
    }
    return result.trim();
}

inline std::vector<Notice> load() {
    std::vector<Notice> notices;
    for (int i = 0; i < BinaryData::namedResourceListSize; ++i) {
        const auto* resourceName = BinaryData::namedResourceList[i];
        const juce::String file = BinaryData::getNamedResourceOriginalFilename(resourceName);
        if (!file.startsWith("third-party-") || !file.endsWith(".txt")) {
            continue;
        }
        int size = 0;
        const auto* data = BinaryData::getNamedResource(resourceName, size);
        const auto contents = juce::String::fromUTF8(data, size).replace("\r\n", "\n");
        Notice notice;
        notice.text = reflow(contents.fromFirstOccurrenceOf("\n\n", false, false));
        juce::StringArray header;
        header.addLines(contents.upToFirstOccurrenceOf("\n\n", false, false));
        for (auto& line : header) {
            const auto key = line.upToFirstOccurrenceOf(":", false, false).trim();
            const auto value = line.fromFirstOccurrenceOf(":", false, false).trim();
            if (key == "Name") {
                notice.name = value;
            } else if (key == "Version") {
                notice.version = value;
            } else if (key == "License") {
                notice.license = value;
            } else if (key == "URL") {
                notice.url = value;
            }
        }
        notices.push_back(notice);
    }
    std::sort(notices.begin(), notices.end(), [](const Notice& a, const Notice& b) {
        return a.name.compareIgnoreCase(b.name) < 0;
    });
    return notices;
}

// Read-only text on the card behind it: no background, outline or hover tint.
class Reader final : public juce::TextEditor {
public:
    void paint(juce::Graphics&) override {}
    void paintOverChildren(juce::Graphics&) override {}
};

class Component final : public juce::Component {
public:
    explicit Component(const juce::String& productName) {
        const auto notices = load();
        intro.setText(productName + " is built with the open-source software below. Each is used under the license that follows it.", juce::dontSendNotification);
        intro.setFont(juce::FontOptions(13.0f));
        intro.setColour(juce::Label::textColourId, osci::Colours::textMuted());
        intro.setJustificationType(juce::Justification::topLeft);
        intro.setBorderSize({});
        addAndMakeVisible(intro);

        reader.setMultiLine(true);
        reader.setReadOnly(true);
        reader.setCaretVisible(false);
        reader.setScrollbarsShown(true);
        reader.setIndents(16, 14);

        auto add = [this](const juce::String& text, juce::FontOptions font, juce::Colour colour) {
            reader.setFont(font);
            reader.setColour(juce::TextEditor::textColourId, colour);
            reader.insertTextAtCaret(text);
        };
        for (size_t i = 0; i < notices.size(); ++i) {
            const auto& notice = notices[i];
            if (i > 0) {
                add("\n\n\n", juce::FontOptions(10.0f), osci::Colours::text());
            }
            add(notice.name + "\n", juce::FontOptions(16.0f, juce::Font::bold), osci::Colours::text());
            juce::StringArray details;
            details.add(notice.license);
            if (notice.version.isNotEmpty()) {
                details.add(notice.version);
            }
            if (notice.url.isNotEmpty()) {
                details.add(notice.url);
            }
            details.removeEmptyStrings();
            add(details.joinIntoString("  \xc2\xb7  ") + "\n\n", juce::FontOptions(12.0f), osci::Colours::accentColor());
            add(notice.text, juce::FontOptions(13.0f), osci::Colours::textMuted());
        }
        reader.setCaretPosition(0);
        addAndMakeVisible(reader);
        setSize(preferredSize.x, preferredSize.y);
    }

    void paint(juce::Graphics& g) override {
        g.setColour(osci::Colours::darkerer());
        g.fillRoundedRectangle(card.toFloat(), 6.0f);
    }

    void resized() override {
        auto area = getLocalBounds();
        intro.setBounds(area.removeFromTop(32));
        card = area;
        reader.setBounds(card.reduced(2, 6));
    }

    static constexpr juce::Point<int> preferredSize { 640, 540 };

private:
    juce::Label intro;
    Reader reader;
    juce::Rectangle<int> card;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Component)
};

inline std::unique_ptr<osci::OverlayComponent> createOverlay(const juce::String& productName) {
    return std::make_unique<osci::ComponentOverlay>(std::make_unique<Component>(productName), "Third-party licenses", Component::preferredSize, true);
}

} // namespace ThirdPartyLicenses
