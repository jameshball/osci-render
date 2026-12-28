#pragma once

#include "PropertyTarget.h"
#include <algorithm>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>

namespace motion {
// Visits every property map in one composition scope with its owner's id.
template <typename CompositionType, typename Visitor>
void forEachPropertyMap(CompositionType& composition, Visitor&& visit) {
    const auto effects = [&](auto& list) { for (auto& effect : list) { visit(effect.id, effect.properties); } };
    effects(composition.effects);
    for (auto& group : composition.groups) { visit(group.id, group.properties); effects(group.effects); }
    for (std::size_t index = 0; index < composition.tracks.size(); ++index) {
        auto& track = itemAt(composition.tracks, index);
        effects(track.effects);
        for (auto& clip : track.clips) { visit(clip.id, clip.properties); effects(clip.effects); }
    }
    for (auto& camera : composition.cameras) { visit(camera.id, camera.properties); }
    if constexpr (requires { composition.beam; }) { visit(composition.beam.id, composition.beam.properties); }
}

template <typename CompositionType>
bool hasPropertyCurve(const CompositionType& composition, Id target, const std::string& property) {
    return findPropertyCurve(composition, target, property) != nullptr;
}

// Whether something besides its own keys moves a property: a modulator's
// route, or a link to another property.
template <typename CompositionType>
bool isDriven(const CompositionType& composition, Id target, std::string_view property) {
    const auto* curve = findPropertyCurve(composition, target, property);
    if (curve != nullptr && curve->link.has_value()) { return true; }
    return std::any_of(composition.routes.begin(), composition.routes.end(), [&](const auto& route) { return route.target == target && route.property == property; });
}

// Visual properties (Lua sliders included: their bakes follow them) can be
// driven by routes and links; audio clip gain and pan use their curves only.
template <typename CompositionType>
bool drivableProperty(const CompositionType& composition, Id target, const std::string& property) {
    const auto found = findPropertyTarget(composition, target);
    return found.has_value() && found->kind != TargetKind::audio && found->curve(property) != nullptr;
}

// The same rule for many references at once: every owner's properties by
// id, built in one pass.
class DrivableProperties {
public:
    template <typename CompositionType>
    explicit DrivableProperties(const CompositionType& composition) {
        forEachPropertyMap(composition, [this](Id owner, const PropertyMap& properties) { owners.emplace(owner, &properties); });
        for (const auto& track : composition.tracks) {
            if (track.kind != TrackKind::audio) { continue; }
            for (const auto& clip : track.clips) { owners.erase(clip.id); }
        }
    }
    bool contains(Id owner, std::string_view property) const {
        const auto found = owners.find(owner);
        return found != owners.end() && found->second->contains(property);
    }

private:
    std::map<Id, const PropertyMap*> owners;
};

// A visual media clip (the kind that can be a camera target).
template <typename CompositionType>
bool hasVisualClip(const CompositionType& composition, Id clipId) {
    for (const auto& track : composition.tracks) {
        for (const auto& clip : track.clips) {
            if (clip.id == clipId) { return track.kind == TrackKind::visual && clip.composition == 0; }
        }
    }
    return false;
}

// True when following links from (target, property) with `link` in place
// would return to it, or run deeper than any sane chain.
template <typename CompositionType>
bool linkCreatesCycle(const CompositionType& composition, Id target, const std::string& property, const PropertyLink& link) {
    auto node = std::make_pair(link.source, link.property);
    for (int depth = 0; depth < 64; ++depth) {
        if (node.first == target && node.second == property) { return true; }
        const auto* curve = findPropertyCurve(composition, node.first, node.second);
        if (curve == nullptr || !curve->link.has_value()) { return false; }
        node = std::make_pair(curve->link->source, curve->link->property);
    }
    return true;
}

// After cloning property owners (old id -> new id), gives each clone the
// routes of its original and points links between cloned owners at the
// clones, so a copy behaves like its original rather than following it.
template <typename CompositionType, typename NewId>
void cloneDrivers(CompositionType& composition, const std::map<Id, Id>& owners, NewId&& newId) {
    std::vector<ModulationRoute> added;
    for (const auto& route : composition.routes) {
        const auto owner = owners.find(route.target);
        if (owner == owners.end()) { continue; }
        auto copy = route;
        copy.id = newId();
        copy.target = owner->second;
        added.push_back(std::move(copy));
    }
    composition.routes.insert(composition.routes.end(), added.begin(), added.end());
    std::set<Id> clones;
    for (const auto& [original, clone] : owners) { clones.insert(clone); }
    forEachPropertyMap(composition, [&](Id owner, auto& properties) {
        if (!clones.contains(owner)) { return; }
        for (auto& [name, curve] : properties) {
            if (!curve.link.has_value()) { continue; }
            const auto source = owners.find(curve.link->source);
            if (source != owners.end()) { curve.link->source = source->second; }
        }
    });
}

// The audio tracks a Music modulator can listen to by themselves, by name, in
// the timeline's order: the project's, then those inside its compositions.
template <typename ProjectType>
std::vector<std::pair<Id, std::string>> audioTracks(const ProjectType& project) {
    std::vector<std::pair<Id, std::string>> found;
    const auto collect = [&found](const auto& composition, const std::string& inside) {
        for (const auto& track : composition.tracks) {
            if (track.kind == TrackKind::audio && !track.clips.empty()) { found.emplace_back(track.id, inside + track.name); }
        }
    };
    collect(project, "");
    for (const auto& definition : project.definitions) {
        if (definition != nullptr) { collect(*definition, definition->name.toStdString() + ": "); }
    }
    return found;
}

// Whether there's any sound to hear, inside its compositions too.
template <typename ProjectType>
bool hasSound(const ProjectType& project) { return !audioTracks(project).empty(); }

// Whether all there is to hear on a track (0: on all of them) is coming in
// live: what needs the whole song first, particles say, has nothing to go by.
template <typename ProjectType>
bool onlyLiveSound(const ProjectType& project, Id track) {
    bool any = false, all = true;
    const auto look = [&](const auto& composition) {
        for (const auto& each : composition.tracks) {
            if (each.kind != TrackKind::audio || (track != 0 && each.id != track)) { continue; }
            for (const auto& clip : each.clips) {
                const auto asset = findAsset(project.assets, clip.asset);
                any = true;
                all = all && asset != nullptr && asset->liveIdentity != nullptr;
            }
        }
    };
    look(project);
    for (const auto& definition : project.definitions) {
        if (definition != nullptr) { look(*definition); }
    }
    return any && all;
}

// What a new modulator is called: `base`, with a number after it when others
// have the name ("Orbit 2"), or from the first of them ("LFO 1") when `counted`.
// `itself` is one already here that doesn't count.
inline std::string numberedName(const Composition& composition, const std::string& base, bool counted, Id itself = 0) {
    for (int number = 1;; ++number) {
        const auto name = number == 1 && !counted ? base : base + " " + std::to_string(number);
        if (std::none_of(composition.modulators.begin(), composition.modulators.end(), [&](const auto& item) { return item.id != itself && item.name == name; })) { return name; }
    }
}

// A Music modulator whose track has gone listens to everything again. Over the
// whole project: one inside a composition may listen to a track outside it.
template <typename ProjectType>
bool pruneListening(ProjectType& project) {
    std::set<Id> tracks;
    forEachComposition(project, [&tracks](const auto& composition) {
        for (const auto& track : composition.tracks) {
            if (track.kind == TrackKind::audio) { tracks.insert(track.id); }
        }
    });
    const auto lost = [&tracks](const auto& modulator) { return modulator.shape.track != 0 && !tracks.contains(modulator.shape.track); };
    bool any = false;
    changeEachComposition(project, [&lost](const auto& composition) { return std::any_of(composition.modulators.begin(), composition.modulators.end(), lost); }, [&](auto& composition) {
        any = true;
        for (auto& modulator : composition.modulators) {
            if (lost(modulator)) { modulator.shape.track = 0; }
        }
    });
    return any;
}

// Hears of nothing pruneReferences drops.
struct NoDrop {
    void operator()(const char*, const std::string&) const {}
};

// Drops routes from a modulator or to a property that's missing, links to a
// property that's missing, from one that can't be driven, or that would go
// round in a loop, and camera targets/parents that are missing, so removing
// a clip never leaves the composition unloadable. Loading and editing share
// it; `dropped(what, name)` hears of each (the loader notes them).
template <typename CompositionType, typename Dropped = NoDrop>
void pruneReferences(CompositionType& composition, Dropped&& dropped = {}) {
    std::set<Id> modulators;
    for (const auto& modulator : composition.modulators) { modulators.insert(modulator.id); }
    const DrivableProperties drivable(composition);
    std::erase_if(composition.routes, [&](const auto& route) {
        const auto missing = !modulators.contains(route.modulator) || !drivable.contains(route.target, route.property);
        if (missing) { dropped("Modulation of something that's missing", route.property); }
        return missing;
    });
    std::vector<std::pair<Id, std::string>> broken;
    // Read-only walk: a mutable one would copy every shared track.
    forEachPropertyMap(std::as_const(composition), [&](Id owner, const auto& properties) {
        for (const auto& [name, curve] : properties) {
            if (!curve.link.has_value()) { continue; }
            if (!drivable.contains(owner, name) || !hasPropertyCurve(composition, curve.link->source, curve.link->property) || linkCreatesCycle(composition, owner, name, *curve.link)) { broken.emplace_back(owner, name); }
        }
    });
    for (const auto& [owner, name] : broken) {
        dropped("Property link to something missing, or in a loop", name);
        auto* curve = findPropertyCurve(composition, owner, name);
        if (curve != nullptr) { curve->link.reset(); }
    }
    for (auto& camera : composition.cameras) {
        // Of a scene whose group has gone, it is a camera like any other.
        if (camera.scene != 0 && findGroup(composition, camera.scene) == nullptr) {
            camera.scene = 0;
            camera.sceneObject = {};
        }
        if (camera.parent != 0 && findGroup(composition, camera.parent) == nullptr) {
            dropped("Camera carried by a group that's missing", camera.name);
            camera.parent = 0;
        }
        if (camera.target != 0 && findGroup(composition, camera.target) == nullptr && !hasVisualClip(composition, camera.target)) {
            dropped("Camera aimed at something that's missing", camera.name);
            camera.target = 0;
        }
    }
    // Particles that came out of a clip that's gone come out by themselves, and
    // those drawn as one are dots.
    const auto gone = [&composition](Id id) { return id != 0 && !hasVisualClip(composition, id); };
    const auto orphaned = [&gone](const auto& clip) { return gone(clip.particles.from) || gone(clip.particles.drawnAs); };
    std::set<Id> orphans;
    for (const auto& track : composition.tracks) {
        for (const auto& clip : track.clips) {
            if (orphaned(clip)) { orphans.insert(clip.id); }
        }
    }
    if (orphans.empty()) { return; }
    composition.tracks.changeEach([&](const auto& track) { return std::any_of(track.clips.begin(), track.clips.end(), [&](const auto& clip) { return orphans.contains(clip.id); }); }, [&](auto& track) {
        for (auto& clip : track.clips) {
            if (gone(clip.particles.from)) {
                dropped("Particles that came out of something that's missing", clip.name);
                clip.particles.from = 0;
            }
            if (gone(clip.particles.drawnAs)) {
                dropped("Particles drawn as something that's missing, made dots", clip.name);
                clip.particles.drawnAs = 0;
                clip.particles.look = particles::Look::dot;
            }
        }
    });
}

// The Music modulators whose hits set off a clip's bursts of particles: those
// on hits, or stepping at them, that drive how many there are.
inline std::vector<const Modulator*> burstsSetOffBy(const Composition& composition, const Clip& clip) {
    std::vector<const Modulator*> found;
    if (clip.particles.way != particles::Way::burst) { return found; }
    for (const auto& route : composition.routes) {
        if (route.target != clip.id || route.property != "particles.many") { continue; }
        const auto modulator = std::find_if(composition.modulators.begin(), composition.modulators.end(), [&route](const auto& item) { return item.id == route.modulator; });
        if (modulator != composition.modulators.end() && modulator->shape.waveform == ModulationWaveform::soundtrack && modulator->shape.follows != MusicFollows::loudness) { found.push_back(&*modulator); }
    }
    return found;
}
}
