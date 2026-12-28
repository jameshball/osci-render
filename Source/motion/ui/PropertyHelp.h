#pragma once

#include <JuceHeader.h>
#include <algorithm>
#include <array>
#include <string_view>

namespace motion::ui {
// What a number does, for those whose name can't say it all: shown as its
// field's tooltip. Nothing for the rest.
inline juce::String propertyHelp(std::string_view id) {
    struct Help { std::string_view id, words; };
    static constexpr auto known = std::to_array<Help>({
        {"particles.far", "How far each one is thrown"},
        {"particles.wide", "How widely they spread. 360° is every way"},
        {"particles.weight", "How fast they fall. Below 0 they rise"},
        {"particles.lasts", "How long each one lives"},
        {"particles.tail", "How much of its way each one draws behind it"},
        {"particles.hollow", "Leaves the middle empty. At 100% they go out as a ring"},
        {"particles.swirl", "How much they drift off course on the way"},
        {"particles.floor", "The height they land on"},
        {"particles.bounce", "How high they bounce off the floor"},
        {"generator.fall", "How long it takes to drop back after a sound"},
        {"generator.gap", "How much of each bar's place is left empty"},
        {"lyrics.in", "How long each line takes to come in"},
        {"lyrics.out", "How long each line takes to go"},
        {"lyrics.unsung", "How bright words are before they're sung"},
        {"glitch.slide", "How far the torn bands slide"},
        {"glitch.torn", "How many of the bands are torn"},
        {"glitch.split", "How far red, green and blue come apart"},
        {"glitch.bands", "How many bands the picture is torn into"},
        {"glitch.rate", "How often it tears again"},
        {"jelly.wobble", "How much it goes on wobbling"},
        {"jelly.settle", "How long until it's still"},
        {"sensitivity", "Higher catches quieter hits"},
        {"fall", "How long each hit takes to fall away"},
        {"rise", "How long it takes to get to the top, before the hit"},
        {"hold", "How long it stays at the top"},
        {"step.settle", "How long each step takes"},
    });
    const auto found = std::find_if(known.begin(), known.end(), [id](const Help& help) { return help.id == id; });
    return found != known.end() ? juce::String::fromUTF8(found->words.data(), static_cast<int>(found->words.size())) : juce::String();
}
}
