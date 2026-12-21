#pragma once

#include <JuceHeader.h>
#include <osci_gui/osci_gui.h>

// The licenses of the open-source software a product ships. Each product's
// .jucer embeds a "third-party-*.txt" resource for every component it
// includes, so the list shows exactly what that product contains. A file
// starts with "Key: value" lines (Name, Version, License, URL), then a blank
// line, then the license text. "Platform:" limits a file to the OS that ships
// that component, and "Kind: text" marks a full license text that several
// components share, listed once after them.
namespace ThirdPartyLicenses {

struct Notice {
    juce::String name, version, license, url, text;
    bool isLicenseText = false;
};

// Platform names as a file's "Platform:" line gives them.
inline bool runsOn(const juce::String& platform) {
    if (platform.isEmpty()) {
        return true;
    }
#if JUCE_MAC
    return platform == "macOS";
#elif JUCE_WINDOWS
    return platform == "Windows";
#elif JUCE_LINUX
    return platform == "Linux";
#else
    return false;
#endif
}

inline juce::String reflow(const juce::String& text) {
    // License files are wrapped at ~72 columns; join each paragraph's lines so
    // they wrap to the reader's width instead. Headings and listed or numbered
    // lines keep their own line, and divider lines are dropped.
    juce::StringArray lines;
    lines.addLines(text.trimEnd());
    juce::String result;
    bool previousJoinable = false;
    auto endParagraph = [&result] {
        if (result.isNotEmpty() && !result.endsWith("\n\n")) {
            result << (result.endsWith("\n") ? "\n" : "\n\n");
        }
    };
    auto isCapitals = [](const juce::String& t) {
        return t.containsAnyOf("ABCDEFGHIJKLMNOPQRSTUVWXYZ") && t == t.toUpperCase();
    };
    for (int i = 0; i < lines.size(); ++i) {
        const auto& line = lines[i];
        const auto trimmed = line.trim();
        if (trimmed.isEmpty() || trimmed.containsOnly("-=_*~# ")) {
            endParagraph();
            previousJoinable = false;
            continue;
        }
        // A short line in capitals that opens a paragraph, unless the next line
        // carries on in capitals (an all-caps disclaimer).
        const bool heading = !previousJoinable && trimmed.length() < 60 && isCapitals(trimmed) && !(i + 1 < lines.size() && isCapitals(lines[i + 1].trim()));
        const bool startsItem = trimmed.startsWithChar('-') || trimmed.startsWithChar('*') || trimmed.startsWithChar('(') || (juce::CharacterFunctions::isDigit(trimmed[0]) && trimmed.upToFirstOccurrenceOf(" ", false, false).endsWithChar('.'));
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
            result << trimmed;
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
        juce::String platform;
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
            } else if (key == "Platform") {
                platform = value;
            } else if (key == "Kind") {
                notice.isLicenseText = value == "text";
            }
        }
        if (runsOn(platform)) {
            notices.push_back(notice);
        }
    }
    std::sort(notices.begin(), notices.end(), [](const Notice& a, const Notice& b) {
        if (a.isLicenseText != b.isLicenseText) {
            return b.isLicenseText;
        }
        return a.name.compareIgnoreCase(b.name) < 0;
    });
    return notices;
}

// Every notice laid out once for the current width. Only the notices in view
// are drawn, so a long list opens and scrolls at once.
class List final : public juce::Component {
public:
    explicit List(std::vector<Notice> noticesToShow) : notices(std::move(noticesToShow)) {}

    void layOut(int width) {
        if (width == laidOutWidth || width <= 0) {
            return;
        }
        laidOutWidth = width;
        layouts.clear();
        tops.clear();
        float y = kPad;
        bool licenseTextsStarted = false;
        for (const auto& notice : notices) {
            juce::AttributedString text;
            if (notice.isLicenseText && !licenseTextsStarted) {
                licenseTextsStarted = true;
                text.append("LICENSE TEXTS\n\n", juce::FontOptions(11.0f, juce::Font::bold), osci::Colours::textMuted());
            }
            text.append(notice.name + "\n", juce::FontOptions(16.0f, juce::Font::bold), osci::Colours::text());
            juce::StringArray details { notice.license, notice.version, notice.url };
            details.removeEmptyStrings();
            if (!details.isEmpty()) {
                text.append(details.joinIntoString("  \xc2\xb7  ") + "\n", juce::FontOptions(12.0f), osci::Colours::accentColor());
            }
            text.append("\n" + notice.text, juce::FontOptions(13.0f), osci::Colours::textMuted());
            auto& layout = layouts.emplace_back();
            layout.createLayout(text, (float)width - 2.0f * kPad);
            tops.push_back(y);
            y += layout.getHeight() + kGap;
        }
        setSize(width, (int)std::ceil(y - kGap + kPad));
    }

    void paint(juce::Graphics& g) override {
        const auto clip = g.getClipBounds().toFloat();
        for (size_t i = 0; i < layouts.size(); ++i) {
            const juce::Rectangle<float> area(kPad, tops[i], layouts[i].getWidth(), layouts[i].getHeight());
            if (area.intersects(clip)) {
                layouts[i].draw(g, area);
            }
        }
    }

private:
    static constexpr float kPad = 16.0f;
    static constexpr float kGap = 36.0f;
    std::vector<Notice> notices;
    std::vector<juce::TextLayout> layouts;
    std::vector<float> tops;
    int laidOutWidth = 0;
};

class Component final : public juce::Component {
public:
    explicit Component(const juce::String& productName) : list(load()) {
        // A word joiner after each slash keeps the links on one line.
        const auto link = [](const juce::String& url) { return url.replace("/", juce::String(juce::CharPointer_UTF8("/\xe2\x81\xa0"))); };
        introText.append(juce::String(juce::CharPointer_UTF8("\xc2\xa9 ")) + ProjectInfo::companyName + " and contributors. " + productName + " is open-source software: you may share and modify it under the GNU General Public License v3 (" + link("gnu.org/licenses/gpl-3.0") + "). It comes with no warranty. Its source code is at " + link("github.com/jameshball/osci-render") + ". It is built with the open-source software below, each used under the license that follows it.", juce::FontOptions(13.0f), osci::Colours::textMuted());

        viewport.setViewedComponent(&list, false);
        viewport.setScrollBarsShown(true, false);
        viewport.setSingleStepSizes(0, 48);
        addAndMakeVisible(viewport);
        setSize(preferredSize.x, preferredSize.y);
    }

    void paint(juce::Graphics& g) override {
        intro.draw(g, juce::Rectangle<float>(0.0f, 0.0f, (float)getWidth(), intro.getHeight()));
        g.setColour(osci::Colours::darkerer());
        g.fillRoundedRectangle(card.toFloat(), 6.0f);
    }

    void resized() override {
        auto area = getLocalBounds();
        intro.createLayout(introText, (float)area.getWidth());
        area.removeFromTop((int)std::ceil(intro.getHeight()) + 16);
        card = area;
        viewport.setBounds(card.reduced(2, 6));
        list.layOut(viewport.getWidth() - viewport.getScrollBarThickness());
    }

    static constexpr juce::Point<int> preferredSize { 640, 540 };

private:
    juce::AttributedString introText;
    juce::TextLayout intro;
    juce::Viewport viewport;
    List list;
    juce::Rectangle<int> card;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Component)
};

inline std::unique_ptr<osci::OverlayComponent> createOverlay(const juce::String& productName) {
    return std::make_unique<osci::ComponentOverlay>(std::make_unique<Component>(productName), "Third-party licenses", Component::preferredSize, true);
}

} // namespace ThirdPartyLicenses
