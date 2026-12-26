#pragma once

#include "Animation.h"
#include <array>
#include <map>
#include <string_view>

namespace motion {
// Every animatable property's name, range, default and presentation: the one
// source for what targets hold, what loads as valid, and how the inspector,
// Graph and timeline show and edit values.
inline constexpr double unbounded = 1.0e6;
struct PropertySpec {
    std::string_view id, label, group, axis;
    double minimum, maximum, defaultValue, step;
    int decimals;
    std::string_view unit;
    // How much brings it back round to where it was: 360 for an angle or a
    // hue. 0 for what doesn't go round.
    double turn = 0;

    // Whether it counts things, so stands only on whole numbers.
    bool counts() const { return decimals == 0 && unit.empty(); }
    // Whether it is how much of something, from none to all.
    bool share() const { return unit == "%" || (minimum == 0 && maximum == 1); }
    bool bounded() const { return minimum > -unbounded && maximum < unbounded; }
    double clamp(double value) const { return std::clamp(value, minimum, maximum); }
    bool contains(double value) const { return std::isfinite(value) && value >= minimum && value <= maximum; }
};

// The most one object's beam time can be scaled by.
inline constexpr double maximumBeam = 16;
// 2 atan(1/4), in degrees: a 0.5-wide frame fills the view at the default
// distance of 4.
inline constexpr double defaultCameraFieldOfView = 28.072486935852957;

// Clips (visual) and groups. The anchor is the point (in the object's own
// space) that rotation and scale turn about, and that lands on the position,
// as After Effects' anchor point does. Beam scales the object's share of the
// beam's time: 2x draws it twice as slowly (brighter on a scope) and takes the
// time from the others; 0 leaves it out. Lit by lights is how far lights light
// it: at 0 it draws in its own colour whatever lights shine, as a flame or a
// screen gives off its own light. Mirror is how brightly its surfaces show
// the rest of the scene, as a mirror does: at 100 a perfect mirror. A group's
// makes what it holds reflect at least as much. Solid is how far its faces
// hide what is behind them, its own far side included: at 100 (as it starts)
// they hide it all; at 0 it is a wireframe, seen through; part-way, what it
// hides is dimmed. A group's multiplies what it holds by its own, as Lit by
// lights does. The Lines properties are how a surface draws itself: its own
// lines (Edges), its outline as the camera sees it, and patterns over it that
// show its shape, each as bright as set (Fill detail is how many lines across
// a pattern draws).
inline constexpr auto objectPropertySpecs = std::to_array<PropertySpec>({
    {"position.x", "Position X", "Position", "X", -unbounded, unbounded, 0, .01, 3, ""},
    {"position.y", "Position Y", "Position", "Y", -unbounded, unbounded, 0, .01, 3, ""},
    {"position.z", "Position Z", "Position", "Z", -unbounded, unbounded, 0, .01, 3, ""},
    {"rotation.x", "Rotation X", "Rotation", "X", -unbounded, unbounded, 0, 1, 1, "°", 360},
    {"rotation.y", "Rotation Y", "Rotation", "Y", -unbounded, unbounded, 0, 1, 1, "°", 360},
    {"rotation.z", "Rotation Z", "Rotation", "Z", -unbounded, unbounded, 0, 1, 1, "°", 360},
    {"scale.x", "Scale X", "Scale", "X", -unbounded, unbounded, 1, .01, 3, ""},
    {"scale.y", "Scale Y", "Scale", "Y", -unbounded, unbounded, 1, .01, 3, ""},
    {"scale.z", "Scale Z", "Scale", "Z", -unbounded, unbounded, 1, .01, 3, ""},
    // Colour as hue (any number of turns, so keys can go round the wheel),
    // saturation and brightness; white by default.
    {"colour.hue", "Hue", "Colour", "H", -unbounded, unbounded, 0, 1, 0, "°", 360},
    {"colour.saturation", "Saturation", "Colour", "S", 0, 100, 0, 1, 0, "%"},
    {"colour.brightness", "Brightness", "Colour", "B", 0, 100, 100, 1, 0, "%"},
    {"opacity", "Opacity", "Opacity", "", 0, 100, 100, 1, 0, "%"},
    {"anchor.x", "Anchor X", "Anchor", "X", -unbounded, unbounded, 0, .01, 3, ""},
    {"anchor.y", "Anchor Y", "Anchor", "Y", -unbounded, unbounded, 0, .01, 3, ""},
    {"anchor.z", "Anchor Z", "Anchor", "Z", -unbounded, unbounded, 0, .01, 3, ""},
    {"beam", "Beam share", "Beam share", "", 0, maximumBeam, 1, .01, 2, "×"},
    {"lit", "Lit by lights", "Lit by lights", "", 0, 100, 100, 1, 0, "%"},
    {"reflects", "Mirror", "Mirror", "", 0, 100, 0, 1, 0, "%"},
    {"solid", "Solid", "Solid", "", 0, 100, 100, 1, 0, "%"},
    {"edges", "Edges", "Edges", "", 0, 100, 100, 1, 0, "%"},
    {"outline", "Outline", "Outline", "", 0, 100, 0, 1, 0, "%"},
    {"spiral", "Spiral", "Spiral", "", 0, 100, 0, 1, 0, "%"},
    {"noise", "Noise", "Noise", "", 0, 100, 0, 1, 0, "%"},
    {"slices", "Slices", "Slices", "", 0, 100, 0, 1, 0, "%"},
    {"rings", "Rings", "Rings", "", 0, 100, 0, 1, 0, "%"},
    {"fillDetail", "Fill detail", "Fill detail", "", 2, 64, 8, 1, 0, ""},
    {"noisePhase", "Noise phase", "Noise phase", "", -unbounded, unbounded, 0, 1, 0, "°", 360},
    {"noiseFlow", "Noise flow", "Noise flow", "", -10, 10, 0, .01, 2, "/s"},
    // How far its lines are joined up and its short ones left out, for the
    // beam to draw the rest brighter.
    {"simplify", "Simplify", "Simplify", "", 0, 100, 0, 1, 0, "%"},
});
// Where a property is in a list of them, found at compile time: a property
// renamed or gone fails the build rather than reading another.
template <std::size_t size>
consteval std::size_t specIndex(const std::array<PropertySpec, size>& specs, std::string_view id) {
    for (std::size_t index = 0; index < size; ++index) {
        if (specs[index].id == id) { return index; }
    }
    throw "No such property";
}
inline constexpr auto scaleIndex = specIndex(objectPropertySpecs, "scale.x"), colourIndex = specIndex(objectPropertySpecs, "colour.hue"), opacityIndex = specIndex(objectPropertySpecs, "opacity"), anchorIndex = specIndex(objectPropertySpecs, "anchor.x"), beamIndex = specIndex(objectPropertySpecs, "beam"),
                      litIndex = specIndex(objectPropertySpecs, "lit"), reflectsIndex = specIndex(objectPropertySpecs, "reflects"), solidIndex = specIndex(objectPropertySpecs, "solid");
// The Lines properties: edges, outline, the four patterns (in Pattern order:
// spiral, noise, slices, rings), the fill's detail, and how
// the noise morphs: where it is in its loop, and how fast it goes round.
inline constexpr auto edgesIndex = specIndex(objectPropertySpecs, "edges"), outlineIndex = specIndex(objectPropertySpecs, "outline"), patternsIndex = specIndex(objectPropertySpecs, "spiral"),
                      fillDetailIndex = specIndex(objectPropertySpecs, "fillDetail"), noisePhaseIndex = specIndex(objectPropertySpecs, "noisePhase"), noiseFlowIndex = specIndex(objectPropertySpecs, "noiseFlow"), simplifyIndex = specIndex(objectPropertySpecs, "simplify");
inline constexpr std::size_t patternCount = fillDetailIndex - patternsIndex;
inline bool isLinesProperty(std::string_view id) {
    for (auto index = edgesIndex; index <= simplifyIndex; ++index) {
        if (objectPropertySpecs[index].id == id) { return true; }
    }
    return false;
}

// The same properties as Properties shows them: the anchor closes Transform,
// Solid opens Surface, and Mirror closes it, after how the surface draws
// itself.
inline constexpr auto objectInspectorSpecs = [] {
    constexpr std::array<std::string_view, objectPropertySpecs.size()> order {"position.x", "position.y", "position.z", "rotation.x", "rotation.y", "rotation.z",
        "scale.x", "scale.y", "scale.z", "anchor.x", "anchor.y", "anchor.z", "colour.hue", "colour.saturation", "colour.brightness", "opacity", "lit", "beam",
        "solid", "edges", "outline", "spiral", "noise", "slices", "rings", "fillDetail", "noisePhase", "noiseFlow", "simplify", "reflects"};
    std::array<PropertySpec, order.size()> result {};
    for (std::size_t index = 0; index < order.size(); ++index) {
        for (const auto& spec : objectPropertySpecs) {
            if (spec.id == order[index]) { result[index] = spec; }
        }
    }
    return result;
}();
// Whether two lists hold the same properties, each once.
template <std::size_t size>
consteval bool samePropertiesOnce(const std::array<PropertySpec, size>& a, const std::array<PropertySpec, size>& b) {
    for (const auto& spec : a) {
        std::size_t inA = 0, inB = 0;
        for (const auto& other : a) { inA += other.id == spec.id ? 1 : 0; }
        for (const auto& other : b) { inB += other.id == spec.id ? 1 : 0; }
        if (inA != 1 || inB != 1) { return false; }
    }
    return true;
}
static_assert(samePropertiesOnce(objectPropertySpecs, objectInspectorSpecs), "Properties shows every object property, once");

// A sound clip's gain is in dB (-60, its floor, is silent); pan is -1 (left)
// to 1 (right).
inline constexpr auto audioPropertySpecs = std::to_array<PropertySpec>({
    {"gain", "Gain", "Gain", "", -60, 12, 0, .1, 1, " dB"},
    {"pan", "Pan", "Pan", "", -1, 1, 0, .01, 2, ""},
});

// A Lua source's sliders (slider_a .. slider_z in the script), 0..1, animated
// per clip. Changes re-bake that clip's frames in the background.
inline constexpr auto luaSliderSpecs = std::to_array<PropertySpec>({
    {"slider.a", "Slider A", "Slider A", "", 0, 1, 0, .01, 3, ""}, {"slider.b", "Slider B", "Slider B", "", 0, 1, 0, .01, 3, ""},
    {"slider.c", "Slider C", "Slider C", "", 0, 1, 0, .01, 3, ""}, {"slider.d", "Slider D", "Slider D", "", 0, 1, 0, .01, 3, ""},
    {"slider.e", "Slider E", "Slider E", "", 0, 1, 0, .01, 3, ""}, {"slider.f", "Slider F", "Slider F", "", 0, 1, 0, .01, 3, ""},
    {"slider.g", "Slider G", "Slider G", "", 0, 1, 0, .01, 3, ""}, {"slider.h", "Slider H", "Slider H", "", 0, 1, 0, .01, 3, ""},
    {"slider.i", "Slider I", "Slider I", "", 0, 1, 0, .01, 3, ""}, {"slider.j", "Slider J", "Slider J", "", 0, 1, 0, .01, 3, ""},
    {"slider.k", "Slider K", "Slider K", "", 0, 1, 0, .01, 3, ""}, {"slider.l", "Slider L", "Slider L", "", 0, 1, 0, .01, 3, ""},
    {"slider.m", "Slider M", "Slider M", "", 0, 1, 0, .01, 3, ""}, {"slider.n", "Slider N", "Slider N", "", 0, 1, 0, .01, 3, ""},
    {"slider.o", "Slider O", "Slider O", "", 0, 1, 0, .01, 3, ""}, {"slider.p", "Slider P", "Slider P", "", 0, 1, 0, .01, 3, ""},
    {"slider.q", "Slider Q", "Slider Q", "", 0, 1, 0, .01, 3, ""}, {"slider.r", "Slider R", "Slider R", "", 0, 1, 0, .01, 3, ""},
    {"slider.s", "Slider S", "Slider S", "", 0, 1, 0, .01, 3, ""}, {"slider.t", "Slider T", "Slider T", "", 0, 1, 0, .01, 3, ""},
    {"slider.u", "Slider U", "Slider U", "", 0, 1, 0, .01, 3, ""}, {"slider.v", "Slider V", "Slider V", "", 0, 1, 0, .01, 3, ""},
    {"slider.w", "Slider W", "Slider W", "", 0, 1, 0, .01, 3, ""}, {"slider.x", "Slider X", "Slider X", "", 0, 1, 0, .01, 3, ""},
    {"slider.y", "Slider Y", "Slider Y", "", 0, 1, 0, .01, 3, ""}, {"slider.z", "Slider Z", "Slider Z", "", 0, 1, 0, .01, 3, ""},
});

// An L-system's depth, per clip: whole depths are its generations, and a
// depth between two grows the deeper out of the shallower.
inline constexpr auto fractalPropertySpecs = std::to_array<PropertySpec>({
    {"fractal.depth", "Depth", "Depth", "", 0, 15, 3, .05, 2, ""},
});

// How long a line of lyrics takes to come and to go, in its clip's own time,
// and how its words wait to be sung: each line as set where it starts.
inline constexpr auto lyricPropertySpecs = std::to_array<PropertySpec>({
    {"lyrics.in", "In time", "In", "", 0, 10, .4, .01, 2, "s"},
    {"lyrics.out", "Out time", "Out", "", 0, 10, .2, .01, 2, "s"},
    // How bright words are before they are sung.
    {"lyrics.unsung", "Unsung words", "Unsung words", "", 0, 100, 100, 1, 0, "%"},
});
inline constexpr auto lyricInIndex = specIndex(lyricPropertySpecs, "lyrics.in"), lyricOutIndex = specIndex(lyricPropertySpecs, "lyrics.out"), lyricUnsungIndex = specIndex(lyricPropertySpecs, "lyrics.unsung");

// Hatching: the scene shaded by a Hilbert curve over the frame, denser where
// more light falls, rather than by brightness. Hatch detail is how many of
// its cells span the frame where the light is full.
inline constexpr auto cameraPropertySpecs = std::to_array<PropertySpec>({
    {"position.x", "Position X", "Position", "X", -unbounded, unbounded, 0, .01, 3, ""},
    {"position.y", "Position Y", "Position", "Y", -unbounded, unbounded, 0, .01, 3, ""},
    {"position.z", "Position Z", "Position", "Z", -unbounded, unbounded, 4, .01, 3, ""},
    {"rotation.x", "Rotation X", "Rotation", "X", -unbounded, unbounded, 0, 1, 1, "°", 360},
    {"rotation.y", "Rotation Y", "Rotation", "Y", -unbounded, unbounded, 0, 1, 1, "°", 360},
    {"rotation.z", "Rotation Z", "Rotation", "Z", -unbounded, unbounded, 0, 1, 1, "°", 360},
    // How far round what it looks at it has turned, about the vertical: a
    // saw on it circles the target.
    {"orbit", "Orbit", "Orbit", "", -unbounded, unbounded, 0, 1, 1, "°", 360},
    {"fov", "Field of view", "Field of view", "", 1, 179, defaultCameraFieldOfView, .5, 1, "°"},
    {"hatching", "Hatching", "Hatching", "", 0, 100, 0, 1, 0, "%"},
    {"hatchDetail", "Hatch detail", "Hatch detail", "", 8, 256, 64, 1, 0, ""},
});
inline constexpr auto cameraHatchingIndex = specIndex(cameraPropertySpecs, "hatching"), cameraHatchDetailIndex = specIndex(cameraPropertySpecs, "hatchDetail");
inline constexpr auto cameraOrbitIndex = specIndex(cameraPropertySpecs, "orbit"), cameraFovIndex = specIndex(cameraPropertySpecs, "fov");

// The Scope's picture: one row each, in the visualiser's own ranges.
inline constexpr auto beamPropertySpecs = std::to_array<PropertySpec>({
    // How many times a second the picture is drawn, whatever the frame rate:
    // at 60 fps and 120 Hz each frame is drawn twice.
    {"frequency", "Frequency", "Frequency", "", 10, 1000, 60, .1, 1, " Hz"},
    {"intensity", "Intensity", "Intensity", "", 0, 50, 5, .02, 2, ""},
    {"focus", "Focus", "Focus", "", .3, 10, 1, .02, 2, ""},
    // Persistence and Ambient by plainer names; their ids stay.
    {"persistence", "Trails", "Trails", "", 0, 6, .5, .01, 2, ""},
    {"afterglow", "Afterglow", "Afterglow", "", 0, 10, 1, .02, 2, ""},
    {"glow", "Glow", "Glow", "", 0, 1, .3, .005, 2, ""},
    {"hue", "Hue", "Hue", "", 0, 359, 125, 1, 0, "°", 360},
    {"lineSaturation", "Saturation", "Saturation", "", 0, 5, 1, .01, 2, ""},
    {"ambient", "Background", "Background", "", 0, 5, 0, .01, 2, ""},
    {"visualiserSmoothing", "Smoothing", "Smoothing", "", 0, 1, 0, .005, 2, ""},
});

inline constexpr auto beamFrequencyIndex = specIndex(beamPropertySpecs, "frequency");

// The heading each group of properties sits under in Properties. A
// generator's own numbers, a Lua script's sliders and an L-system's depth sit
// under what makes the clip; the Scope's under Picture.
inline constexpr auto propertySections = std::to_array<std::pair<std::string_view, std::string_view>>({
    {"Position", "Transform"}, {"Rotation", "Transform"}, {"Scale", "Transform"}, {"Anchor", "Transform"}, {"Orbit", "Transform"}, {"Field of view", "Lens"},
    {"Colour", "Appearance"}, {"Opacity", "Appearance"}, {"Lit by lights", "Appearance"}, {"Beam share", "Appearance"},
    {"Solid", "Surface"}, {"Edges", "Surface"}, {"Outline", "Surface"}, {"Spiral", "Surface"}, {"Noise", "Surface"}, {"Slices", "Surface"}, {"Rings", "Surface"},
    {"Fill detail", "Surface"}, {"Noise phase", "Surface"}, {"Noise flow", "Surface"}, {"Simplify", "Surface"}, {"Mirror", "Surface"},
    {"Hatching", "Shading"}, {"Hatch detail", "Shading"},
    {"Gain", "Audio"}, {"Pan", "Audio"},
});
inline constexpr std::string_view sectionOfGroup(std::string_view group) {
    for (const auto& [named, section] : propertySections) {
        if (named == group) { return section; }
    }
    return {};
}
template <std::size_t size>
consteval bool everyGroupHasSection(const std::array<PropertySpec, size>& specs) {
    for (const auto& spec : specs) {
        if (sectionOfGroup(spec.group).empty()) { return false; }
    }
    return true;
}
static_assert(everyGroupHasSection(objectPropertySpecs) && everyGroupHasSection(cameraPropertySpecs) && everyGroupHasSection(audioPropertySpecs), "every property sits under a heading");

// Every list's properties are named, each differently.
template <std::size_t size>
consteval bool namedOnce(const std::array<PropertySpec, size>& specs) {
    for (std::size_t index = 0; index < size; ++index) {
        if (specs[index].id.empty()) { return false; }
        for (std::size_t other = index + 1; other < size; ++other) {
            if (specs[other].id == specs[index].id) { return false; }
        }
    }
    return true;
}
static_assert(namedOnce(objectPropertySpecs) && namedOnce(audioPropertySpecs) && namedOnce(luaSliderSpecs) && namedOnce(fractalPropertySpecs) && namedOnce(lyricPropertySpecs) && namedOnce(cameraPropertySpecs) && namedOnce(beamPropertySpecs), "every property has a name of its own");

// A new target's properties: each spec's default, unanimated.
template <std::size_t size>
PropertyMap defaultProperties(const std::array<PropertySpec, size>& specs) {
    PropertyMap properties;
    for (const auto& spec : specs) { properties.emplace(spec.id, Curve(spec.defaultValue)); }
    return properties;
}

// A target's curve for a spec, or the spec's default when it has none.
inline Curve curveOrDefault(const PropertyMap& properties, const PropertySpec& spec) {
    const auto found = properties.find(spec.id);
    return found != properties.end() ? found->second : Curve(spec.defaultValue);
}

// Exactly these specs' properties, each valid and with every value in range.
template <std::size_t size>
bool validProperties(const PropertyMap& properties, const std::array<PropertySpec, size>& specs) {
    if (properties.size() != specs.size()) { return false; }
    for (const auto& spec : specs) {
        const auto found = properties.find(spec.id);
        if (found == properties.end() || !found->second.valid() || !spec.contains(found->second.base)) { return false; }
        for (const auto& key : found->second.keyframes()) {
            if (!spec.contains(key.value)) { return false; }
        }
    }
    return true;
}
}
