#pragma once

#include "PlainText.h"
#include "Document.h"
#include "ModulationGraph.h"
#include "PropertySchema.h"
#include <vector>

namespace motion {
// One of a target's properties as every view lists it (Properties, the
// Graph, timeline lanes, search).
struct ListedProperty {
    PropertySpec spec;
    // The heading it sits under in Properties: a group's (Transform,
    // Surface...), or what makes the clip (its generator's name, Script
    // sliders, Fractal), or the Scope's Picture.
    std::string_view section;
    // Part of what makes the target (a generator's own numbers, a light's
    // colour, a script's sliders, an L-system's depth): listed first.
    bool makes = false;
    // Whether it does anything here. Lit by lights does nothing without a
    // light in the project, and a light's opacity only dims it as its
    // intensity does: Properties leaves such a one out unless it is in use.
    bool relevant = true;
};

// Whether anything in the project is a light, a composition's contents
// included: a light outside a composition being edited still lights it.
inline bool projectHasLight(const Project& whole) {
    const auto holdsLight = [&](const Composition& composition) {
        return std::any_of(composition.tracks.begin(), composition.tracks.end(), [&](const auto& track) {
            return std::any_of(track.clips.begin(), track.clips.end(), [&](const auto& clip) {
                const auto asset = clip.asset != 0 ? findAsset(whole.assets, clip.asset) : nullptr;
                const auto* generator = asset != nullptr ? generatorOf(*asset) : nullptr;
                return generator != nullptr && generator->category == GeneratorCategory::light;
            });
        });
    };
    return holdsLight(whole) || std::any_of(whole.definitions.begin(), whole.definitions.end(), [&](const auto& definition) { return definition != nullptr && holdsLight(*definition); });
}

// One of the properties a clip on a track of this kind can have: its kind's,
// and what its source adds (a script's sliders, an L-system's depth, lyrics'
// times, a generator's parameters). `asset` is null for a composition's. What
// opens, and what a clip keeps when its source is replaced, both go by this.
inline const PropertySpec* clipPropertySpec(TrackKind kind, const Asset* asset, std::string_view id) {
    const auto* spec = findPropertySpec(kind == TrackKind::audio ? std::span<const PropertySpec>(audioPropertySpecs) : objectPropertySpecs, id);
    if (spec != nullptr || asset == nullptr) { return spec; }
    if (asset->extension.equalsIgnoreCase(".lua")) { return findPropertySpec(luaSliderSpecs, id); }
    if (isFractal(asset->extension)) { return findPropertySpec(fractalPropertySpecs, id); }
    if (asset->hasLines()) { return findPropertySpec(lyricPropertySpecs, id); }
    const auto* generator = generatorOf(*asset);
    return generator != nullptr ? findPropertySpec(generator->parameters, id) : nullptr;
}

// A target's properties in the order Properties shows them: what makes it
// first (an L-system's depth, a generator's numbers, a light's colour, a
// script's sliders), then its kind's. A property its source can't use (a
// light's scale, a curve's surface, a live source's lighting) isn't listed.
// `lights` is whether the whole project has a light (projectHasLight).
inline std::vector<ListedProperty> propertiesOf(const Project& project, Id id, bool lights) {
    std::vector<ListedProperty> listed;
    const auto* effect = findEffect(project, id);
    if (effect != nullptr) {
        const auto* definition = effectDefinition(effect->type);
        if (definition == nullptr) { return listed; }
        for (const auto& parameter : definition->parameters) { listed.push_back({effectPropertySpec(parameter), "Effect"}); }
        return listed;
    }
    const auto target = findPropertyTarget(project, id);
    if (!target.has_value()) { return listed; }
    if (target->kind == TargetKind::scope) {
        for (const auto& spec : beamPropertySpecs) { listed.push_back({spec, "Picture"}); }
        return listed;
    }
    // A live sound is never played back, so there's no loudness of its to set.
    if (target->kind == TargetKind::audio && drawsLive(project, id)) { return listed; }
    const auto* clip = target->kind == TargetKind::clip ? findClip(project, id) : nullptr;
    const auto asset = clip != nullptr && clip->composition == 0 ? findAsset(project.assets, clip->asset) : nullptr;
    const auto* generator = asset != nullptr ? generatorOf(*asset) : nullptr;
    const auto light = generator != nullptr && generator->category == GeneratorCategory::light;
    const auto generatorName = generator != nullptr ? generator->name : std::string_view();
    if (asset != nullptr && isFractal(asset->extension)) {
        auto depth = fractalPropertySpecs[0];
        depth.defaultValue = asset->fractalDepth;
        listed.push_back({depth, "Fractal", true});
    }
    if (asset != nullptr && asset->hasLines()) {
        // The times do nothing where one line cuts to the next.
        for (const auto& spec : lyricPropertySpecs) { listed.push_back({spec, "Lyrics", true, clip->lines != LineChange::cut || spec.id == "lyrics.unsung"}); }
    }
    const auto particles = generator != nullptr && generator->category == GeneratorCategory::particles;
    if (generator != nullptr) {
        for (const auto& spec : generator->parameters) {
            // The colour they start in, straight before the one they end in.
            if (particles && spec.id == "particles.ends.hue") {
                for (const auto& own : objectPropertySpecs) {
                    if (own.group == "Colour") { listed.push_back({own, generatorName, true}); }
                }
            }
            listed.push_back({spec, generatorName, true});
        }
    }
    const auto surface = hasSurface(project, id);
    const auto live = asset != nullptr && asset->liveIdentity != nullptr;
    std::vector<ListedProperty> rest;
    for (const auto& spec : propertySpecs(*target)) {
        if (!hasProperty(generator, spec.id, surface) || (live && spec.id == "lit")) { continue; }
        if (particles && spec.group == "Colour") { continue; }
        // A light's colour is half of what it is.
        if (light && spec.group == "Colour") {
            listed.push_back({spec, generatorName, true});
            continue;
        }
        const auto relevant = spec.id == "lit" ? lights : !(light && spec.id == "opacity");
        rest.push_back({spec, sectionOfGroup(spec.group), false, relevant});
    }
    // A script's sliders: those it reads, and any already animated.
    if (asset != nullptr && asset->extension.equalsIgnoreCase(".lua")) {
        const auto script = plainText(asset->data);
        for (const auto& spec : luaSliderSpecs) {
            const auto name = juce::String("slider_") + juce::String::charToString(static_cast<juce::juce_wchar>(spec.id.back()));
            if (script.contains(name) || clip->properties.contains(std::string(spec.id))) { listed.push_back({spec, "Script sliders", true}); }
        }
    }
    listed.insert(listed.end(), rest.begin(), rest.end());
    return listed;
}

// Why a surface or shading setting does nothing yet, if it doesn't: a
// pattern's detail waits on a pattern, the noise's motion on Noise, hatch
// detail on Hatching. A property counts once it is away from 0, keyed or
// driven, at `time` in the target's own time.
inline std::optional<std::string_view> waitsOn(const Project& project, const PropertyTarget& target, std::string_view property, double time) {
    const auto live = [&](std::string_view id) {
        if (isDriven(project, target.id, id)) { return true; }
        const auto* curve = target.curve(id);
        return curve != nullptr && (curve->animated() || curve->evaluateBase(time) != 0);
    };
    if (property == "hatchDetail") {
        return live("hatching") ? std::nullopt : std::optional<std::string_view>("Choose Hatching in Shading first");
    }
    if (property == "fillDetail") {
        for (auto index = patternsIndex; index < patternsIndex + patternCount; ++index) {
            if (live(objectPropertySpecs[index].id)) { return std::nullopt; }
        }
        return "Turn on a pattern first";
    }
    if (property == "noisePhase" || property == "noiseFlow") {
        return live("noise") || live(property) ? std::nullopt : std::optional<std::string_view>("Turn on Noise first");
    }
    return std::nullopt;
}
}
