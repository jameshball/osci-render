#pragma once

#include <JuceHeader.h>
#include "../model/DecimalComma.h"
#include "../model/PropertySpecs.h"
#include <cmath>
#include <cstdlib>
#include <optional>

namespace motion::ui {
// A typed number, finite and complete ("2x" is not 2), with an optional unit
// after it ("2.5 s", or "2,5 s", reads as 2.5 when `unit` is "s").
inline std::optional<double> parseNumber(juce::String text, juce::StringRef unit = {}) {
    text = text.trim();
    if (unit.isNotEmpty() && text.endsWithIgnoreCase(unit)) { text = text.dropLastCharacters(unit.length()).trim(); }
    // Plain decimal only: strtod also reads hex ("0x1F" as 31).
    if (text.isEmpty() || !text.containsOnly("0123456789+-.,eE")) { return std::nullopt; }
    const auto number = motion::DecimalComma::read(text.toStdString());
    if (!number.has_value()) { return std::nullopt; }
    char* end = nullptr;
    const auto value = std::strtod(number->c_str(), &end);
    if (end == nullptr || *end != '\0' || !std::isfinite(value)) { return std::nullopt; }
    return value;
}

// What to type instead of `typed`, which can't be read: a way that can only
// mean one thing when its comma could mean two, else `usual`.
inline juce::String typeInstead(const juce::String& typed, const juce::String& usual) {
    const auto help = motion::DecimalComma::help(typed.toStdString());
    return help.empty() ? usual : juce::String(help);
}

// A property's value as its field shows it: its decimals, then its unit.
inline juce::String formatValue(const motion::PropertySpec& spec, double value, bool withUnit = true) {
    // JUCE reads 0 decimal places as "as many as it takes": whole is whole.
    auto text = spec.decimals > 0 ? juce::String(value, spec.decimals) : juce::String(std::round(value), 1).upToFirstOccurrenceOf(".", false, false);
    if (text == "-" + juce::String(0.0, spec.decimals)) { text = text.substring(1); }
    return withUnit ? text + juce::String(juce::CharPointer_UTF8(spec.unit.data()), spec.unit.size()) : text;
}

// A value typed for a property, with or without its unit ("-6", "-6 dB").
inline std::optional<double> parseValue(const motion::PropertySpec& spec, const juce::String& text) {
    return parseNumber(text, juce::String(juce::CharPointer_UTF8(spec.unit.data()), spec.unit.size()).trim());
}
}
