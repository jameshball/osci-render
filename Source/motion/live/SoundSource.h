#pragma once

#include "../model/PlainText.h"
#include <JuceHeader.h>
#include <optional>

// Live sound: what a microphone, an instrument or a sound card's input hears
// now. Its clips lie on sound tracks and are silent: Music modulators follow
// it while the playhead is over one. Export needs a recording of it.
namespace motion::livesound {
inline const juce::String extension = ".livesound";
inline bool isSource(const juce::String& extensionOrName) { return extensionOrName.endsWithIgnoreCase(extension); }

// The input, as the source remembers it: by the name people know it by, and
// an id that stays the same.
struct Input {
    juce::String name, id;
    bool operator==(const Input&) const = default;
};

inline juce::MemoryBlock encode(const Input& input) {
    juce::XmlElement root("live-sound");
    root.setAttribute("name", input.name);
    root.setAttribute("id", input.id);
    const auto text = root.toString(juce::XmlElement::TextFormat().singleLine().withoutHeader());
    return {text.toRawUTF8(), text.getNumBytesAsUTF8()};
}

inline std::optional<Input> decode(const juce::MemoryBlock& data) {
    const auto root = juce::parseXML(plainText(data));
    if (root == nullptr || !root->hasTagName("live-sound") || root->getStringAttribute("id").isEmpty()) { return std::nullopt; }
    return Input {root->getStringAttribute("name"), root->getStringAttribute("id")};
}
}
