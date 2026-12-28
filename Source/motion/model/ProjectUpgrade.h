#pragma once

#include "Animation.h"
#include "ColourSpace.h"
#include "LoadNotes.h"
#include "Modulation.h"
#include <array>
#include <optional>
#include <set>
#include <stdexcept>

namespace motion::upgrade {
// Every saved project says which schema it was written in. One saved by an
// earlier version is brought up to this one's here, a step for each schema
// it is behind, before anything reads it: the loaders only ever see the
// schema this version writes, and each step is written once and kept, so a
// project from any earlier version opens. A step that can't carry something
// over exactly says so in the notes the project opens with.
inline constexpr int currentSchema = 3;

namespace detail {
inline constexpr std::array<const char*, 3> rgbNames {"red", "green", "blue"};
inline constexpr std::array<const char*, 3> hsbNames {"colour.hue", "colour.saturation", "colour.brightness"};

inline bool isRgb(const juce::String& name) { return name == "red" || name == "green" || name == "blue"; }

// A saved property's base and keys as a curve; its link is dropped by the
// caller. Keys that aren't valid are left out, as loading would.
inline Curve readCurve(const juce::XmlElement* property, double fallback) {
    if (property == nullptr) { return Curve(fallback); }
    Curve curve(property->getDoubleAttribute("base", fallback));
    for (auto* point : property->getChildWithTagNameIterator("key")) {
        try {
            curve.setKey({point->getDoubleAttribute("time"), point->getDoubleAttribute("value"), static_cast<Interpolation>(std::clamp(point->getIntAttribute("interpolation", 2), 0, 3)),
                point->getDoubleAttribute("in"), point->getDoubleAttribute("out"), point->getDoubleAttribute("inInfluence", Keyframe::defaultInfluence), point->getDoubleAttribute("outInfluence", Keyframe::defaultInfluence)});
        } catch (const std::invalid_argument&) {
        }
    }
    return curve;
}

// One object's Red, Green and Blue (0..1 gains, white when absent) as Hue,
// Saturation and Brightness. Still colours convert exactly. Animated ones
// get a key wherever any channel had one, each the colour it showed there;
// the hue takes the short way between keys and a grey keeps its neighbour's
// hue, but the colours between keys can differ a little.
inline void convertObject(juce::XmlElement& owner, LoadNotes& notes) {
    std::array<juce::XmlElement*, 3> found {};
    for (auto* property : owner.getChildWithTagNameIterator("property")) {
        for (std::size_t channel = 0; channel < 3; ++channel) {
            if (property->getStringAttribute("name") == rgbNames[channel] && found[channel] == nullptr) { found[channel] = property; }
        }
    }
    if (found[0] == nullptr && found[1] == nullptr && found[2] == nullptr) { return; }
    const auto name = owner.getStringAttribute("name");
    std::array<Curve, 3> curves;
    std::set<double> times;
    for (std::size_t channel = 0; channel < 3; ++channel) {
        if (found[channel] != nullptr && found[channel]->getChildByName("link") != nullptr) { notes.note("Link on a colour's Red, Green or Blue, left out", name); }
        curves[channel] = readCurve(found[channel], 1.0);
        for (const auto& key : curves[channel].keyframes()) { times.insert(key.time); }
    }
    const auto at = [&](double time) { return std::array<double, 3> {curves[0].evaluate(time), curves[1].evaluate(time), curves[2].evaluate(time)}; };
    std::array<Curve, 3> converted;
    if (times.empty()) {
        const auto colour = rgbToHsb({curves[0].base, curves[1].base, curves[2].base});
        converted = {Curve(colour.hue), Curve(colour.saturation), Curve(colour.brightness)};
    } else {
        // Each key's colour; greys take the hue of the nearest coloured key
        // before them, or after them when none is before.
        std::vector<double> keyed(times.begin(), times.end());
        std::vector<Hsb> colours;
        std::vector<bool> grey;
        for (const auto time : keyed) {
            const auto rgb = at(time);
            colours.push_back(rgbToHsb(rgb));
            grey.push_back(std::max({rgb[0], rgb[1], rgb[2]}) - std::min({rgb[0], rgb[1], rgb[2]}) <= 0);
        }
        std::optional<double> hue;
        for (std::size_t index = 0; index < colours.size(); ++index) {
            if (grey[index]) { continue; }
            colours[index].hue = hue.has_value() ? nearestHue(colours[index].hue, *hue) : colours[index].hue;
            hue = colours[index].hue;
        }
        const auto first = std::find(grey.begin(), grey.end(), false);
        std::optional<double> carried;
        if (first != grey.end()) { carried = colours[static_cast<std::size_t>(first - grey.begin())].hue; }
        for (std::size_t index = 0; index < colours.size(); ++index) {
            if (!grey[index]) { carried = colours[index].hue; }
            if (grey[index] && carried.has_value()) { colours[index].hue = *carried; }
        }
        // A key's easing is the first channel's that had a key there.
        const auto easing = [&](double time) {
            for (const auto& curve : curves) {
                for (const auto& key : curve.keyframes()) {
                    if (key.time == time) { return key.interpolation; }
                }
            }
            return Interpolation::smooth;
        };
        converted = {Curve(colours.front().hue), Curve(colours.front().saturation), Curve(colours.front().brightness)};
        for (std::size_t index = 0; index < keyed.size(); ++index) {
            const auto interpolation = easing(keyed[index]);
            converted[0].setKey({keyed[index], colours[index].hue, interpolation});
            converted[1].setKey({keyed[index], colours[index].saturation, interpolation});
            converted[2].setKey({keyed[index], colours[index].brightness, interpolation});
        }
        notes.note("Colour keys now in hue, saturation and brightness: colours between keys may differ a little", name);
    }
    for (std::size_t channel = 0; channel < 3; ++channel) {
        auto* property = found[channel] != nullptr ? found[channel] : owner.createNewChildElement("property");
        property->deleteAllChildElements();
        property->setAttribute("name", hsbNames[channel]);
        property->setAttribute("base", converted[channel].base);
        for (const auto& key : converted[channel].keyframes()) {
            auto* point = property->createNewChildElement("key");
            point->setAttribute("time", key.time);
            point->setAttribute("value", key.value);
            point->setAttribute("interpolation", static_cast<int>(key.interpolation));
        }
    }
}

// Every object under `item`, and every link from a colour channel (another
// property following an object's Red, say), which has nothing to follow now.
inline void convertTree(juce::XmlElement& item, LoadNotes& notes) {
    convertObject(item, notes);
    for (auto* child : item.getChildIterator()) { convertTree(*child, notes); }
    std::vector<juce::XmlElement*> stale;
    for (auto* link : item.getChildWithTagNameIterator("link")) {
        if (isRgb(link->getStringAttribute("property"))) { stale.push_back(link); }
    }
    for (auto* link : stale) {
        notes.note("Link from a colour's Red, Green or Blue, left out");
        item.removeChildElement(link, true);
    }
    std::vector<juce::XmlElement*> routes;
    for (auto* route : item.getChildWithTagNameIterator("route")) {
        if (isRgb(route->getStringAttribute("property"))) { routes.push_back(route); }
    }
    for (auto* route : routes) {
        notes.note("Modulator route to a colour's Red, Green or Blue, left out");
        item.removeChildElement(route, true);
    }
}
}

// Schema 1 to 2: an object's colour is Hue, Saturation and Brightness, not
// Red, Green and Blue.
inline void colourAsHsb(juce::XmlElement& project, LoadNotes& notes) { detail::convertTree(project, notes); }

// Schema 2 to 3: loudness was steadied, and what goes round (an angle, a hue)
// came to go round when driven past its end. Modulators made before are kept
// as they were.
inline void keepOlderMovement(juce::XmlElement& item) {
    for (auto* child : item.getChildIterator()) {
        if (child->hasTagName("modulator") && child->getIntAttribute("waveform") == static_cast<int>(ModulationWaveform::soundtrack)) { child->setAttribute("asBefore", true); }
        if (child->hasTagName("route")) { child->setAttribute("stops", true); }
        keepOlderMovement(*child);
    }
}

// `project` (a saved project's root, as read) brought up to `currentSchema`
// when it is older. Newer ones are refused before this.
inline void toCurrent(juce::XmlElement& project, LoadNotes& notes) {
    const auto schema = project.getIntAttribute("schema");
    if (schema < 2) { colourAsHsb(project, notes); }
    if (schema < 3) {
        keepOlderMovement(project);
        // The order things are drawn in came to be kept from frame to frame.
        for (auto* composition : {&project, project.getChildByName("composition")}) {
            if (composition != nullptr) { composition->setAttribute("freshOrder", true); }
        }
    }
    project.setAttribute("schema", currentSchema);
}
}
