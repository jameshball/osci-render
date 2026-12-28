#pragma once

#include "PropertyTarget.h"
#include "PropertySpecs.h"
#include "Generators.h"
#include "KeyEdit.h"
#include <optional>
#include <span>
#include <string_view>

namespace motion {
template <typename Map>
std::span<const PropertySpec> propertySpecs(const BasicPropertyTarget<Map>& target) {
    switch (target.kind) {
        case TargetKind::scope: return beamPropertySpecs;
        case TargetKind::camera: return cameraPropertySpecs;
        case TargetKind::audio: return audioPropertySpecs;
        case TargetKind::clip: case TargetKind::group: case TargetKind::effect: return objectInspectorSpecs;
    }
    return objectInspectorSpecs;
}

// Whether a clip made by `generator` (none for other sources) has a property
// of the object specs. A light draws nothing: it takes no share of the beam,
// lights or reflects nothing of itself, and has no size; it has a place
// (point and spot) and a way it shines (spot and directional), no more. A
// curve, or another source with no `surface` (see hasSurface), has nothing to
// reflect with or draw lines on.
inline bool hasProperty(const GeneratorDefinition* generator, std::string_view id, bool surface = true) {
    const auto category = generator != nullptr ? std::optional(generator->category) : std::nullopt;
    const auto onSurface = id == "reflects" || id == "solid" || isLinesProperty(id);
    if (onSurface && !surface) { return false; }
    if (category == GeneratorCategory::curve) { return !onSurface; }
    // Each is thrown from the clip's place, turned its way: it has no other middle.
    if (category == GeneratorCategory::particles) { return !onSurface && !id.starts_with("anchor."); }
    if (category != GeneratorCategory::light) { return true; }
    if (onSurface || id == "beam" || id == "lit" || id.starts_with("scale.") || id.starts_with("anchor.")) { return false; }
    const auto kind = generator->kind;
    if (id.starts_with("position.")) { return kind == GeneratorKind::pointLight || kind == GeneratorKind::spotLight; }
    if (id.starts_with("rotation.")) { return kind == GeneratorKind::spotLight || kind == GeneratorKind::directionalLight; }
    return true;
}

inline const PropertySpec* findPropertySpec(std::span<const PropertySpec> specs, std::string_view id) {
    for (const auto& spec : specs) {
        if (spec.id == id) { return &spec; }
    }
    return nullptr;
}

// Whether a clip stores a property only once it is edited, rather than from
// the start: a script's slider, an L-system's depth, lyrics' times.
inline bool storedOnceEdited(std::string_view id) {
    return findPropertySpec(luaSliderSpecs, id) != nullptr || findPropertySpec(fractalPropertySpecs, id) != nullptr || findPropertySpec(lyricPropertySpecs, id) != nullptr;
}

// Effects declare their own parameter ranges in the catalogue.
inline PropertySpec effectPropertySpec(const EffectParameterDefinition& parameter) {
    const auto span = parameter.max - parameter.min;
    return {parameter.id, parameter.name, "Effect", "", parameter.min, parameter.max, parameter.defaultValue, span / 200.0, parameter.decimals >= 0 ? parameter.decimals : span >= 10 ? 1 : 2, parameter.unit, parameter.turn};
}

// The asset a clip draws: null when the clip, or its asset, is missing, or
// it draws none (an instance of a composition). Only for projects that hold
// assets; `findClip`, `findAsset` and `generatorOf` come with their assets.
template <typename ProjectType>
auto clipAsset(const ProjectType& project, Id clip) {
    const auto* found = findClip(project, clip);
    return found != nullptr && found->asset != 0 ? findAsset(project.assets, found->asset) : nullptr;
}

// What generates a clip, when the target is a generator's clip. Only
// projects that hold assets have generators.
template <typename ProjectType>
const GeneratorDefinition* generatorFor(const ProjectType& project, Id target) {
    if constexpr (requires { project.assets; }) {
        const auto asset = clipAsset(project, target);
        return asset != nullptr ? generatorOf(*asset) : nullptr;
    }
    return nullptr;
}

// Whether a clip's source is live (Blender, a shared picture, a sound coming
// in): drawn as it arrives, so no lights or surfaces of its own.
template <typename ProjectType>
bool drawsLive(const ProjectType& project, Id target) {
    if constexpr (requires { project.assets; }) {
        const auto asset = clipAsset(project, target);
        return asset != nullptr && asset->liveIdentity != nullptr;
    }
    return false;
}

// Whether a clip's source, other than a generator's (see hasProperty), has a
// surface: faces (a mesh, or a filled shape) for lines to be laid on and to
// reflect with. A source not made yet, or a composition, may have; a live
// source draws what arrives as it is, so has none.
template <typename ProjectType>
bool hasSurface(const ProjectType& project, Id target) {
    if constexpr (requires { project.assets; }) {
        const auto asset = clipAsset(project, target);
        return asset == nullptr || (asset->liveIdentity == nullptr && (generatorOf(*asset) != nullptr || asset->source == nullptr || asset->source->hasFaces()));
    }
    return true;
}

// A generator clip's own parameter, when the target is one.
template <typename ProjectType>
const PropertySpec* generatorSpec(const ProjectType& project, Id target, std::string_view property) {
    const auto* generator = generatorFor(project, target);
    return generator != nullptr ? findPropertySpec(generator->parameters, property) : nullptr;
}

// One of a target's properties as specified: an effect parameter, a
// property of its kind, a Lua slider, or a generator's parameter.
template <typename ProjectType>
std::optional<PropertySpec> specFor(const ProjectType& project, Id target, std::string_view property) {
    const auto* effect = findEffect(project, target);
    if (effect != nullptr) {
        const auto* definition = effectDefinition(effect->type);
        if (definition == nullptr) { return std::nullopt; }
        for (const auto& parameter : definition->parameters) {
            if (parameter.id == property) { return effectPropertySpec(parameter); }
        }
        return std::nullopt;
    }
    const auto found = findPropertyTarget(project, target);
    const auto* spec = found.has_value() ? findPropertySpec(propertySpecs(*found), property) : nullptr;
    if (spec == nullptr) { spec = findPropertySpec(luaSliderSpecs, property); }
    if (spec == nullptr) { spec = generatorSpec(project, target, property); }
    if (spec != nullptr) { return *spec; }
    spec = findPropertySpec(lyricPropertySpecs, property);
    if (spec != nullptr) { return *spec; }
    // An L-system's depth defaults to the one its source was imported at.
    spec = findPropertySpec(fractalPropertySpecs, property);
    if (spec == nullptr) { return std::nullopt; }
    auto depth = *spec;
    const auto asset = clipAsset(project, target);
    if (asset != nullptr) { depth.defaultValue = asset->fractalDepth; }
    return depth;
}

// A property's curve, made at its default when the project never stored it
// (a property added after the project was saved, such as the anchor).
template <typename ProjectType>
Curve* ensurePropertyCurve(ProjectType& project, Id id, std::string_view property) {
    auto target = findPropertyTarget(project, id);
    if (!target.has_value() || target->properties == nullptr) { return nullptr; }
    auto* curve = target->curve(property);
    if (curve != nullptr || target->kind == TargetKind::effect) { return curve; }
    auto* spec = findPropertySpec(propertySpecs(*target), property);
    if (spec == nullptr) { spec = generatorSpec(project, id, property); }
    if (spec == nullptr) { return nullptr; }
    return &target->properties->emplace(std::string(property), Curve(spec->defaultValue)).first->second;
}

// A property's curve to edit, made at its default when the project never
// stored it: those a clip only stores once edited too.
template <typename ProjectType>
Curve* editableCurve(ProjectType& project, Id id, std::string_view property) {
    auto* curve = ensurePropertyCurve(project, id, property);
    if (curve != nullptr || !storedOnceEdited(property)) { return curve; }
    auto target = findPropertyTarget(project, id);
    const auto spec = specFor(project, id, property);
    if (!target.has_value() || target->properties == nullptr || !spec.has_value()) { return nullptr; }
    return &target->properties->emplace(std::string(property), Curve(spec->defaultValue)).first->second;
}

// Gives a property's key the interpolation chosen, as far as it is for that
// property (see keyedit::interpolationFor); false when nothing changed.
template <typename ProjectType>
bool setKeyInterpolation(ProjectType& project, Id id, std::string_view property, double time, Interpolation choice) {
    const auto next = keyedit::interpolationFor(property, choice);
    auto* curve = next.has_value() ? findPropertyCurve(project, id, property) : nullptr;
    if (curve == nullptr) { return false; }
    const auto spec = specFor(project, id, property);
    return keyedit::setInterpolation(*curve, time, *next, spec.has_value() && spec->decimals == 0 && spec->unit.empty());
}

// A property's name as shown.
template <typename ProjectType>
juce::String propertyLabel(const ProjectType& project, Id target, std::string_view property) {
    const auto spec = specFor(project, target, property);
    return spec.has_value() ? juce::String(spec->label.data(), spec->label.size()) : juce::String(property.data(), property.size());
}

// "Owner · Property": what a route or link connects to.
template <typename ProjectType>
juce::String describeProperty(const ProjectType& project, Id target, std::string_view property) {
    const auto found = findPropertyTarget(project, target);
    const auto owner = found.has_value() ? juce::String::fromUTF8(found->name.data(), static_cast<int>(found->name.size())) : juce::String("Missing");
    return owner + juce::String::fromUTF8(separator.data(), static_cast<int>(separator.size())) + propertyLabel(project, target, property);
}

}
