#include "Document.h"
#include "ModulationGraph.h"
#include "Particles.h"
#include <set>

// A clip of particles' own settings: how they come out and what of, what sets
// them off, and what each is drawn as.

namespace motion {
void Document::startParticles(Clip& clip, const particles::Dials& dials) {
    clip.particles.way = dials.way;
    clip.particles.look = dials.look;
    for (const auto& field : particles::dialFields) { clip.properties[std::string(generator_specs::particles[field.index].id)] = Curve(dials.*field.dial); }
    for (const auto& [property, value] : std::initializer_list<std::pair<const char*, double>> {
             {"particles.area.x", dials.area.x}, {"particles.area.y", dials.area.y}, {"particles.area.z", dials.area.z}, {"particles.floor", dials.floor.value_or(generator_specs::noFloor)},
             {"colour.hue", dials.colour.hue}, {"colour.saturation", dials.colour.saturation}, {"colour.brightness", dials.colour.brightness}}) { clip.properties[property] = Curve(value); }
    // As the colour they start in, until they are given another.
    for (const auto* channel : {"particles.ends.hue", "particles.ends.saturation", "particles.ends.brightness"}) { clip.properties.erase(channel); }
}

void Document::drawParticlesAs(Clip& clip, Id drawing) {
    clip.particles.look = particles::Look::clip;
    clip.particles.drawnAs = drawing;
    clip.properties["particles.size"] = Curve(.12);
    const auto many = clip.properties.find("particles.many");
    if (many != clip.properties.end() && many->second.keyframes().empty() && many->second.base > 24) { many->second = Curve(24); }
}

// Changes a clip of particles, if there is one to change.
static juce::Result changeParticles(Document& document, Id clip, const juce::String& step, const std::function<void(Project&, Clip&)>& change) {
    const auto* track = findClipTrack(document.project(), clip);
    if (track == nullptr) { return juce::Result::fail("The clip no longer exists."); }
    if (track->locked) { return juce::Result::fail("Unlock the track to change its particles."); }
    document.edit(step, [&](Project& project) { change(project, *changeClip(project, clip)); });
    return juce::Result::ok();
}

juce::Result Document::setParticleWay(Id clip, particles::Way way) {
    // The way they come out already: choosing it again mustn't start them over.
    const auto* found = findClip(project(), clip);
    if (found != nullptr && found->particles.way == way) { return juce::Result::ok(); }
    return changeParticles(*this, clip, juce::String("Change how particles come out"), [way](Project& project, Clip& changed) {
        const auto look = changed.particles.look;
        const auto out = comesOutOfParticles(project.assets, project, changed);
        startParticles(changed, particles::startOf(way, out));
        // One that only makes sense out of another stays with it, as does a clip.
        if (look == particles::Look::clip) {
            drawParticlesAs(changed, changed.particles.drawnAs);
        } else if (out) {
            changed.particles.look = look;
        }
    });
}

juce::Result Document::burstWithMusic(Id clip, Modulator modulator) {
    const auto* found = findClip(project(), clip);
    if (found == nullptr || found->particles.way != particles::Way::burst) { return juce::Result::fail("Choose Burst first."); }
    modulator.id = newId();
    // A loud hit throws half as many again.
    const ModulationRoute route {newId(), modulator.id, clip, "particles.many", 20, ModulationMode::add};
    if (!modulator.valid() || !route.valid()) { return juce::Result::fail("Invalid modulator settings."); }
    return changeParticles(*this, clip, "Burst with the music", [&modulator, &route](Project& project, Clip& changed) {
        project.modulators.push_back(modulator);
        project.routes.push_back(route);
        // Bursts overlap, so each is smaller than one alone, unless it was set.
        auto& many = changed.properties["particles.many"];
        if (many.steady() && many.base == particles::startOf(particles::Way::burst).many) { many = Curve(40); }
    });
}

juce::Result Document::burstOnce(Id clip) {
    return changeParticles(*this, clip, "Burst once", [clip](Project& project, Clip& changed) {
        std::set<Id> setOff;
        for (const auto* modulator : burstsSetOffBy(project, changed)) { setOff.insert(modulator->id); }
        std::erase_if(project.routes, [&](const auto& route) { return route.target == clip && route.property == "particles.many" && setOff.contains(route.modulator); });
        std::erase_if(project.modulators, [&](const auto& modulator) {
            return setOff.contains(modulator.id) && std::none_of(project.routes.begin(), project.routes.end(), [&modulator](const auto& route) { return route.modulator == modulator.id; });
        });
    });
}

juce::Result Document::setParticleLook(Id clip, particles::Look look) {
    const auto* found = findClip(project(), clip);
    if (found != nullptr && found->particles.look == look) { return juce::Result::ok(); }
    return changeParticles(*this, clip, "Change what particles are drawn as", [look](Project& project, Clip& changed) {
        changed.particles.look = look;
        changed.particles.drawnAs = 0;
        // One ripple where each lands, big enough to see.
        if (look == particles::Look::ripple) {
            changed.properties["particles.many"] = Curve(comesOutOfParticles(project.assets, project, changed) ? 1 : 12);
            changed.properties["particles.size"] = Curve(.15);
        }
    });
}

juce::Result Document::setParticlesDrawnAs(Id clip, Id drawing) {
    const auto* found = findClip(project(), clip);
    const auto* drawn = findClip(project(), drawing);
    if (found != nullptr && found->particles.look == particles::Look::clip && found->particles.drawnAs == drawing) { return juce::Result::ok(); }
    if (drawn == nullptr || !hasOwnLines(project().assets, *drawn)) { return juce::Result::fail("Particles can be drawn as a clip with lines of its own."); }
    return changeParticles(*this, clip, "Change what particles are drawn as", [drawing](Project&, Clip& changed) {
        // Another clip instead is as many, and as big, as the last was.
        if (changed.particles.look == particles::Look::clip) {
            changed.particles.drawnAs = drawing;
        } else {
            drawParticlesAs(changed, drawing);
        }
    });
}

juce::Result Document::setParticleSource(Id clip, Id from) {
    const auto* found = findClip(project(), clip);
    if (found != nullptr && found->particles.from == from) { return juce::Result::ok(); }
    // Never round in a ring.
    if (from == clip || comesOutOf(project(), from, clip)) { return juce::Result::fail("Those already come out of these."); }
    return changeParticles(*this, clip, "Change what particles come out of", [from](Project& project, Clip& changed) {
        const auto before = comesOutOfParticles(project.assets, project, changed);
        changed.particles.from = from;
        // Off a drawing's lines they are as they were; only a burst or a jet can
        // come out of other particles, and starts small.
        if (before || !comesOutOfParticles(project.assets, project, changed)) { return; }
        const auto way = changed.particles.way == particles::Way::jet ? particles::Way::jet : particles::Way::burst;
        const auto look = changed.particles.look;
        startParticles(changed, particles::startOf(way, true));
        changed.particles.look = look;
    });
}
}
