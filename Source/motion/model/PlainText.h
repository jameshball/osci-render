#pragma once

#include <JuceHeader.h>

namespace motion {
// What a file's bytes say, whatever wrote it: UTF-8, UTF-16 or, failing those,
// a letter a byte. Read as UTF-8 without asking, a script with an accent in an
// older encoding is a string that runs past its own end when it's drawn.
inline juce::String plainText(const void* data, std::size_t size) {
    // Nothing but UTF-8's mark: JUCE reads on past it.
    if (size == 3 && juce::CharPointer_UTF8::isByteOrderMark(data)) { return {}; }
    return juce::String::createStringFromData(data, static_cast<int>(size));
}
inline juce::String plainText(const juce::MemoryBlock& data) { return plainText(data.getData(), data.getSize()); }
}
