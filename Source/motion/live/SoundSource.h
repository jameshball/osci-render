#pragma once

#include "../model/PlainText.h"
#include <JuceHeader.h>
#include <algorithm>
#include <optional>
#include <vector>

// Live sound: what a microphone, an instrument or a sound card's input hears
// now. Its clips lie on sound tracks and are silent: Music modulators follow
// it while the playhead is over one. Export needs a recording of it.
namespace motion::livesound {
// More than any sound card has that anyone would play into.
inline constexpr int mostChannels = 64;
inline const juce::String extension = ".livesound";
inline bool isSource(const juce::String& extensionOrName) { return extensionOrName.endsWithIgnoreCase(extension); }

// The input, as the source remembers it: by the name people know it by, and
// an id that stays the same; and which of a sound card's channels, from 0, in
// order (none: the first two).
struct Input {
    juce::String name, id;
    std::vector<int> channels {};
    bool operator==(const Input&) const = default;
};

inline juce::MemoryBlock encode(const Input& input) {
    juce::XmlElement root("live-sound");
    root.setAttribute("name", input.name);
    root.setAttribute("id", input.id);
    if (!input.channels.empty()) {
        juce::StringArray numbers;
        for (const auto channel : input.channels) { numbers.add(juce::String(channel + 1)); }
        root.setAttribute("channels", numbers.joinIntoString(","));
    }
    const auto text = root.toString(juce::XmlElement::TextFormat().singleLine().withoutHeader());
    return {text.toRawUTF8(), text.getNumBytesAsUTF8()};
}

inline std::optional<Input> decode(const juce::MemoryBlock& data) {
    const auto root = juce::parseXML(plainText(data));
    if (root == nullptr || !root->hasTagName("live-sound") || root->getStringAttribute("id").isEmpty()) { return std::nullopt; }
    Input input {root->getStringAttribute("name"), root->getStringAttribute("id")};
    for (const auto& number : juce::StringArray::fromTokens(root->getStringAttribute("channels"), ",", {})) {
        const auto channel = number.getIntValue() - 1;
        if (channel >= 0 && channel < mostChannels) { input.channels.push_back(channel); }
    }
    std::sort(input.channels.begin(), input.channels.end());
    input.channels.erase(std::unique(input.channels.begin(), input.channels.end()), input.channels.end());
    return input;
}

// Which are listened to of so many there are.
inline std::vector<int> listenedTo(const std::vector<int>& chosen, int count) {
    std::vector<int> result;
    for (const auto channel : chosen) { if (channel < count) { result.push_back(channel); } }
    if (result.empty()) { for (int channel = 0; channel < std::min(2, count); ++channel) { result.push_back(channel); } }
    return result;
}
// How they are said, as outputs are: "3", "3–4", "1, 3, 5".
inline juce::String said(const std::vector<int>& channels) {
    if (channels.empty()) { return {}; }
    if (channels.size() > 1 && channels.back() - channels.front() == static_cast<int>(channels.size()) - 1) { return juce::String(channels.front() + 1) + juce::String::fromUTF8("\xe2\x80\x93") + juce::String(channels.back() + 1); }
    juce::StringArray numbers;
    for (const auto channel : channels) { numbers.add(juce::String(channel + 1)); }
    return numbers.joinIntoString(", ");
}
}
