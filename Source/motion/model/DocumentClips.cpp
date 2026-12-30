// The Document's edits of clips, track heights and compositions, and of
// clips' timings.

#include "Document.h"
#include "DocumentEdits.h"
#include "CompositionGraph.h"
#include "LuaClipBake.h"
#include "ModulationGraph.h"
#include "PropertySchema.h"
#include "../import/SourceDecoding.h"
#include <numbers>
#include <set>

namespace motion {

static const char* const limitsMessage = "A clip ends within 24 hours, its offset is within 24 hours, and it plays at most 1000 times as fast.";

juce::Result Document::duplicateClip(Id sourceId, Id& duplicateId) {
    duplicateId = 0;
    std::vector<Id> copies;
    const auto result = duplicateClips({sourceId}, copies);
    if (result.wasOk()) { duplicateId = copies.front(); }
    return result;
}

bool Document::setTrackHeight(Id trackId, int height) {
    return setTrackHeights({{trackId, height}});
}

bool Document::setTrackHeights(const std::vector<std::pair<Id, int>>& heights) {
    std::map<Id, int> wanted;
    for (const auto& [id, height] : heights) { wanted[id] = Track::rowHeight(height); }
    std::set<Id> found;
    forEachComposition(state, [&](const Composition& composition) {
        for (const auto& track : composition.tracks) { if (wanted.contains(track.id)) { found.insert(track.id); } }
        for (const auto& group : composition.groups) { if (wanted.contains(group.id)) { found.insert(group.id); } }
    });
    // Tracks and groups both have rows.
    const auto rowDiffers = [&](const auto& row) {
        const auto height = wanted.find(row.id);
        return height != wanted.end() && row.height != height->second;
    };
    const auto trackDiffers = [&](const Track& track) { return rowDiffers(track); };
    const auto differs = [&](const Composition& composition) {
        return std::any_of(composition.tracks.begin(), composition.tracks.end(), trackDiffers)
            || std::any_of(composition.groups.begin(), composition.groups.end(), [&](const Group& group) { return rowDiffers(group); });
    };
    // View state: no undo step, no revision bump and no change broadcast (it
    // affects neither playback nor any other view); the timeline relayouts
    // itself and the next save writes it.
    bool changed = false;
    auto next = state;
    changeEachComposition(next, differs, [&](Composition& composition) {
        changed = true;
        composition.tracks.changeEach(trackDiffers, [&](Track& track) { track.height = wanted.at(track.id); });
        for (auto& group : composition.groups) {
            if (rowDiffers(group)) { group.height = wanted.at(group.id); }
        }
    });
    if (changed) {
        state = std::move(next);
        refreshScope();
    }
    return found.size() == wanted.size();
}

// Copied particles come out of, and are drawn as, the copies of what they did
// before, where those were copied with them. `owners`: each copy, by its original.
static void followCopies(Project& candidate, const std::vector<Id>& copies, const std::map<Id, Id>& owners) {
    const auto follows = [&](const Clip& clip) { return (owners.contains(clip.particles.from) || owners.contains(clip.particles.drawnAs)) && std::find(copies.begin(), copies.end(), clip.id) != copies.end(); };
    candidate.tracks.changeEach([&](const Track& track) { return std::any_of(track.clips.begin(), track.clips.end(), follows); }, [&](Track& track) {
        for (auto& clip : track.clips) {
            if (!follows(clip)) { continue; }
            for (auto* used : {&clip.particles.from, &clip.particles.drawnAs}) {
                if (owners.contains(*used)) { *used = owners.at(*used); }
            }
        }
    });
}

juce::Result Document::pasteClips(const std::vector<CopiedClip>& clips, double time, std::vector<Id>& pastedIds) {
    pastedIds.clear();
    const auto& state = project();
    if (clips.empty()) { return juce::Result::fail("The clipboard has no clips."); }
    if (!std::isfinite(time) || time < 0) { return juce::Result::fail("Paste at a valid position."); }
    double first = std::numeric_limits<double>::infinity();
    for (const auto& copied : clips) {
        if (!copied.clip.valid()) { return juce::Result::fail("A copied clip is no longer valid."); }
        if (copied.clip.asset != 0 && findAsset(state.assets, copied.clip.asset) == nullptr) {
            return juce::Result::fail("A copied clip's source is not in this composition.");
        }
        if (copied.clip.composition != 0 && !canReferenceComposition(copied.clip.composition)) {
            return juce::Result::fail("A copied composition can't be placed here.");
        }
        first = std::min(first, copied.clip.timing(state.tempo()).start);
    }
    auto highest = highestId();
    auto candidate = state;
    std::map<Id, Id> overflowTracks, owners;
    for (const auto& copied : clips) {
        auto clip = copied.clip;
        if (static_cast<Id>(clip.effects.size() + state.routes.size()) + 2 > maximumId - highest) { return noIdentitiesLeft(); }
        auto timing = clip.timing(state.tempo());
        timing.moveTo(timing.start - first + time);
        if (!clip.setTiming(timing, state.tempo())) { return juce::Result::fail("The pasted selection has invalid timing."); }
        renumber(clip, highest, owners);
        renumber(clip.effects, highest, owners);
        const auto original = std::find_if(candidate.tracks.begin(), candidate.tracks.end(), [&](const auto& track) { return track.id == copied.track; });
        const bool fits = original != candidate.tracks.end() && !original->locked && original->kind == copied.kind && original->canBlend(clip, state.tempo(), &pastedIds);
        if (fits) {
            candidate.tracks.change(original).insertBlending(clip, state.tempo(), &pastedIds);
        } else {
            auto existing = overflowTracks.find(copied.track);
            auto overflow = existing != overflowTracks.end() ? std::find_if(candidate.tracks.begin(), candidate.tracks.end(), [&](const auto& track) { return track.id == existing->second; }) : candidate.tracks.end();
            if (overflow == candidate.tracks.end() || !overflow->canBlend(clip, state.tempo(), &pastedIds)) {
                Track track;
                track.id = ++highest;
                track.kind = copied.kind;
                track.name = copied.trackName.empty() ? clip.name : copied.trackName;
                track.group = original != candidate.tracks.end() ? original->group : 0;
                const auto position = original != candidate.tracks.end() ? original + 1 : candidate.tracks.end();
                overflow = candidate.tracks.insert(position, std::move(track));
                overflowTracks[copied.track] = overflow->id;
            }
            candidate.tracks.change(overflow).insertBlending(clip, state.tempo(), &pastedIds);
        }
        candidate.duration = std::max(candidate.duration, clip.timing(state.tempo()).end());
        pastedIds.push_back(clip.id);
    }
    followCopies(candidate, pastedIds, owners);
    // Pasting while the originals exist copies their routes too.
    cloneDrivers(candidate, owners, [&highest] { return ++highest; });
    // Instances pasted may take the project past what compositions may hold.
    const auto graph = validateCompositionGraph(mergeScope(candidate));
    if (!graph) {
        pastedIds.clear();
        return juce::Result::fail(graph.error);
    }
    lastId = highest;
    std::vector<std::string> names;
    for (const auto& copied : clips) { names.push_back(copied.clip.name); }
    edit(clipStep("Paste", names), [&candidate](Project& project) { project = candidate; });
    return juce::Result::ok();
}

juce::Result Document::pasteKeys(Id clipId, const std::vector<CopiedKey>& keys, double time) {
    if (keys.empty()) { return juce::Result::fail("The clipboard has no keys."); }
    const auto target = findPropertyTarget(project(), clipId);
    if (!target.has_value() || target->kind == TargetKind::effect) { return juce::Result::fail("Select a clip, group or camera to paste keys onto."); }
    if (target->locked) { return juce::Result::fail("Unlock the track before pasting keys."); }
    const auto changed = tryEdit(keys.size() > 1 ? "Paste keys" : "Paste key", [&](Project& updated) {
        const auto found = findPropertyTarget(updated, clipId);
        if (!found.has_value()) { return false; }
        bool any = false;
        for (const auto& copied : keys) {
            auto* curve = found->curve(copied.property);
            if (curve == nullptr) { continue; }
            auto key = copied.key;
            key.time = found->localTime(time + copied.offset);
            if (!key.valid()) { continue; }
            curve->setKey(key);
            any = true;
        }
        return any;
    });
    return changed ? juce::Result::ok() : juce::Result::fail("None of the copied properties exist on the selection.");
}

juce::Result Document::duplicateClips(const std::vector<Id>& sourceIds, std::vector<Id>& duplicateIds) {
    const auto& state = project();
    duplicateIds.clear();
    const std::set<Id> requested(sourceIds.begin(), sourceIds.end());
    if (requested.empty() || requested.size() != sourceIds.size()) { return juce::Result::fail("Select distinct clips to duplicate."); }
    double first = std::numeric_limits<double>::infinity(), last = 0;
    std::vector<std::pair<std::size_t, Clip>> copies;
    for (std::size_t index = 0; index < state.tracks.size(); ++index) {
        const auto& track = state.tracks[index];
        for (const auto& clip : track.clips) {
            if (!requested.contains(clip.id)) { continue; }
            if (track.locked) { return juce::Result::fail("Unlock selected tracks before duplicating clips."); }
            const auto timing = clip.timing(state.tempo());
            if (!clip.valid() || !timing.valid() || clip.effects.size() > maximumEffectsPerOwner
                || std::any_of(clip.effects.begin(), clip.effects.end(), [](const auto& effect) { return !effect.valid(); })) {
                return juce::Result::fail("A selected clip has invalid timing, properties or effects.");
            }
            first = std::min(first, timing.start);
            last = std::max(last, timing.end());
            copies.emplace_back(index, clip);
        }
    }
    if (copies.size() != requested.size()) { return juce::Result::fail("A selected clip no longer exists."); }
    // Provisional identities are published only after every placement succeeds.
    auto highest = highestId();
    auto candidate = state;
    std::vector<Id> ids;
    std::map<Id, Id> owners;
    for (auto& [index, copy] : copies) {
        const auto required = static_cast<Id>(copy.effects.size() + state.routes.size()) + 1;
        if (required > maximumId - highest) { return noIdentitiesLeft(); }
        auto timing = copy.timing(state.tempo());
        timing.moveTo(timing.start + (last - first));
        if (copies.size() == 1) {
            copy.start = copy.end();
        } else if (!copy.setTiming(timing, state.tempo())) {
            return juce::Result::fail("The duplicated selection has invalid timing.");
        }
        renumber(copy, highest, owners);
        renumber(copy.effects, highest, owners);
        if (!candidate.tracks.change(index).insertBlending(copy, state.tempo(), &ids)) {
            return juce::Result::fail("There is not enough free space after the selection. Move the following clips first.");
        }
        candidate.duration = std::max(candidate.duration, copy.timing(state.tempo()).end());
        ids.push_back(copy.id);
    }
    followCopies(candidate, ids, owners);
    // A duplicate keeps its routed modulators, like its own keys.
    cloneDrivers(candidate, owners, [&highest] { return ++highest; });
    // Instances duplicated may take the project past what compositions may hold.
    const auto graph = validateCompositionGraph(mergeScope(candidate));
    if (!graph) { return juce::Result::fail(graph.error); }
    lastId = highest;
    std::vector<std::string> names;
    for (const auto& copy : copies) { names.push_back(copy.second.name); }
    edit(clipStep("Duplicate", names), [candidate = std::move(candidate)](Project& project) { project = candidate; });
    duplicateIds = std::move(ids);
    return juce::Result::ok();
}

juce::Result Document::splitClip(Id clipId, double time) {
    auto candidate = project();
    const auto tempo = candidate.tempo();
    // Each clip split, and the half after the cut. What comes out of one is
    // split with it, or it would stop at the cut.
    std::map<Id, Id> halves;
    std::vector<Id> waiting {clipId};
    while (!waiting.empty()) {
        const auto id = waiting.back();
        waiting.pop_back();
        const auto* clip = findClip(candidate, id);
        const auto* track = findClipTrack(candidate, id);
        if (clip == nullptr || track == nullptr) { return juce::Result::fail("The clip no longer exists."); }
        const auto name = juce::String(clip->name);
        const auto timing = clip->timing(tempo);
        const auto after = timing.start >= time;
        if (track->locked) { return juce::Result::fail(id == clipId ? "Unlock the track to split its clip." : "Unlock the track of " + name + " first: it comes out of this clip."); }
        const auto from = halves.find(clip->particles.from);
        const auto half = after ? id : newId();
        if (after) {
            if (id == clipId) { return juce::Result::fail("Put the playhead over the clip to split it."); }
            changeClip(candidate, id)->particles.from = from->second;
            continue;
        }
        if (timing.end() <= time) {
            if (id == clipId) { return juce::Result::fail("Put the playhead over the clip to split it."); }
            continue;
        }
        auto parts = clip->split(time, half, tempo);
        if (!parts.has_value()) { return juce::Result::fail("It can't be split there."); }
        // The right half keeps the left's routes and internal links.
        std::map<Id, Id> owners {{id, half}};
        for (auto& effect : parts->second.effects) {
            const auto clone = newId();
            owners.emplace(effect.id, clone);
            effect.id = clone;
        }
        if (from != halves.end()) { parts->second.particles.from = from->second; }
        *changeClip(candidate, id) = std::move(parts->first);
        if (!changeClipTrack(candidate, id)->insertBlending(std::move(parts->second), tempo)) { return juce::Result::fail(name + " is blending with another clip here. Split it outside the blend, or remove the blend first."); }
        cloneDrivers(candidate, owners, [this] { return newId(); });
        halves.emplace(id, half);
        for (const auto& other : candidate.tracks) {
            for (const auto& each : other.clips) {
                if (each.particles.from == id && !halves.contains(each.id) && std::find(waiting.begin(), waiting.end(), each.id) == waiting.end()) { waiting.push_back(each.id); }
            }
        }
    }
    edit(halves.size() > 1 ? "Split clips" : "Split clip", [&candidate](Project& project) { project = candidate; });
    return juce::Result::ok();
}

juce::Result Document::extractParts(const std::vector<PartSplit>& splits, std::vector<Id>& partClips) {
    partClips.clear();
    if (splits.empty()) { return juce::Result::fail("Pick some parts first."); }
    const auto& state = project();
    auto candidate = state;
    auto highest = highestId();
    std::map<Id, Id> owners;
    // Sources every one of whose clips is split leave the library first, so
    // the rest can take their names.
    std::map<Id, std::size_t> splitUses;
    for (const auto& split : splits) {
        const auto* clip = findClip(state, split.clip);
        if (clip == nullptr) { return juce::Result::fail("The clip no longer exists."); }
        ++splitUses[clip->asset];
    }
    std::map<Id, std::shared_ptr<const Asset>> originals;
    for (const auto& [asset, uses] : splitUses) {
        originals[asset] = findAsset(state.assets, asset);
        if (assetUses(asset) == uses) { std::erase_if(candidate.assets, [asset = asset](const auto& item) { return item != nullptr && item->id == asset; }); }
    }
    std::vector<Id> created;
    for (const auto& split : splits) {
        const auto& [clipId, part, rest, name] = split;
        if (part == nullptr || rest == nullptr || part->source == nullptr || rest->source == nullptr) { return juce::Result::fail("Couldn't prepare the parts."); }
        const auto partName = name.trim();
        if (partName.isEmpty() || partName.length() > 200 || partName.containsAnyOf("\r\n")) { return juce::Result::fail(juce::String::fromUTF8("Name the part with 1\xe2\x80\x93" "200 characters on one line.")); }
        const auto trackAt = std::find_if(candidate.tracks.begin(), candidate.tracks.end(), [clipId = clipId](const auto& track) { return holdsClip(track, clipId); });
        if (trackAt == candidate.tracks.end()) { return juce::Result::fail("The clip no longer exists."); }
        if (trackAt->locked) { return juce::Result::fail("Unlock the track before extracting parts."); }
        const auto clip = *std::find_if(trackAt->clips.begin(), trackAt->clips.end(), [clipId = clipId](const auto& item) { return item.id == clipId; });
        const auto original = originals[clip.asset];
        if (original == nullptr) { return juce::Result::fail("The clip's source no longer exists."); }
        const auto required = static_cast<Id>(clip.effects.size() + trackAt->effects.size() + state.routes.size()) + 4;
        if (required > maximumId - highest) { return noIdentitiesLeft(); }
        const auto stem = original->name.containsChar('.') ? original->name.upToLastOccurrenceOf(".", false, false) : original->name;
        const auto partStem = partName.endsWithIgnoreCase(part->extension) ? partName.dropLastCharacters(part->extension.length()) : partName;
        // The document keeps its own copies of the halves, named and numbered here.
        const auto add = [&](const Asset& half, const juce::String& named) {
            auto made = std::make_shared<Asset>(half);
            made->id = ++highest;
            made->name = uniqueAssetName(candidate, named + made->extension);
            candidate.assets.push_back(made);
            return made;
        };
        const auto madePart = add(*part, partStem), madeRest = add(*rest, stem);
        auto copy = clip;
        renumber(copy, highest, owners);
        renumber(copy.effects, highest, owners);
        copy.asset = madePart->id;
        copy.name = madePart->name.toStdString();
        // The clip keeps its name, as its source does.
        changeClip(candidate, clipId)->asset = madeRest->id;
        Track track;
        track.id = ++highest;
        track.kind = trackAt->kind;
        track.name = copy.name;
        track.group = trackAt->group;
        track.muted = trackAt->muted;
        track.solo = trackAt->solo;
        track.label = trackAt->label;
        track.effects = trackAt->effects;
        renumber(track.effects, highest, owners);
        if (!track.insert(copy, state.tempo())) { return juce::Result::fail("The clip's timing is not valid."); }
        const auto position = trackAt - candidate.tracks.begin();
        candidate.tracks.insert(candidate.tracks.begin() + position, std::move(track));
        created.push_back(copy.id);
    }
    cloneDrivers(candidate, owners, [&highest] { return ++highest; });
    lastId = highest;
    partClips = std::move(created);
    edit("Extract parts", [candidate = std::move(candidate)](Project& project) { project = candidate; });
    return juce::Result::ok();
}

juce::Result Document::removeClips(const std::vector<Id>& clipIds, bool ripple) {
    const std::set<Id> requested(clipIds.begin(), clipIds.end());
    if (requested.empty() || requested.contains(0) || requested.size() != clipIds.size()) {
        return juce::Result::fail("Select distinct clips to delete.");
    }
    auto candidate = project();
    std::size_t found = 0;
    for (std::size_t index = 0; index < candidate.tracks.size(); ++index) {
        std::vector<ClipTiming> removed;
        for (const auto& clip : candidate.tracks[index].clips) {
            if (!requested.contains(clip.id)) { continue; }
            if (candidate.tracks[index].locked) { return juce::Result::fail("Unlock selected tracks before deleting clips."); }
            const auto timing = clip.timing(candidate.tempo());
            if (!timing.valid()) { return juce::Result::fail("A selected clip has invalid timing."); }
            removed.push_back(timing);
            ++found;
        }
        if (removed.empty()) { continue; }
        auto& track = candidate.tracks.change(index);
        if (ripple && !track.sortClips(candidate.tempo()).has_value()) {
            return juce::Result::fail("Ripple delete can't close up clips that overlap.");
        }
        std::erase_if(track.clips, [&](const auto& clip) { return requested.contains(clip.id); });
        if (!ripple) { continue; }
        // Of clips that blended with a deleted one, the time they shared stays;
        // what two deleted ones shared closes once.
        std::sort(removed.begin(), removed.end(), [](const auto& a, const auto& b) { return a.start < b.start; });
        for (std::size_t each = 0; each < removed.size(); ++each) {
            auto from = removed[each].start, to = removed[each].end();
            if (each > 0) { from = std::max(from, removed[each - 1].end()); }
            for (const auto& clip : track.clips) {
                const auto timing = clip.timing(candidate.tempo());
                if (timing.start < removed[each].start) { from = std::max(from, timing.end()); }
                if (timing.end() > removed[each].end() && timing.start > removed[each].start) { to = std::min(to, timing.start); }
            }
            removed[each].setStart(from);
            removed[each].setEnd(std::max(from, to));
        }
        // Close only the selected occupied intervals on each affected track.
        // Gaps, other tracks, source clocks, keys and composition cues retain
        // their own timing. Use resolved seconds for mixed musical/media clips.
        auto originals = std::move(track.clips);
        track.clips.clear();
        for (auto clip : originals) {
            auto timing = clip.timing(candidate.tempo());
            double displacement = 0;
            for (const auto& interval : removed) {
                if (interval.end() <= timing.start) {
                    displacement += interval.duration();
                } else if (interval.start < timing.end() && timing.start < interval.end()) {
                    return juce::Result::fail("Ripple delete can't close an overlapping clip interval.");
                }
            }
            if (displacement > 0) {
                timing.moveTo(std::max(0.0, timing.start - displacement));
                if (!clip.setTiming(timing, candidate.tempo())) { return juce::Result::fail("Ripple delete produced invalid clip timing."); }
                // Subtracting the same span from touching boundaries can round
                // them in opposite directions. Original intervals were checked
                // above; correct only arithmetic-sized overlaps, never content.
                if (!track.clips.empty()) {
                    const auto previousEnd = track.clips.back().timing(candidate.tempo()).end();
                    const auto first = clip.timing(candidate.tempo()).start;
                    if (first < previousEnd && previousEnd - first <= timeTolerance(first, previousEnd, displacement)) {
                        auto aligned = clip.timing(candidate.tempo());
                        aligned.moveTo(previousEnd);
                        if (!clip.setTiming(aligned, candidate.tempo())) { return juce::Result::fail("Ripple delete produced invalid clip timing."); }
                        clip.nudgeStartPast(previousEnd, candidate.tempo());
                    }
                }
            }
            if (!track.insertBlending(std::move(clip), candidate.tempo())) { return juce::Result::fail("Ripple delete would overlap remaining clips."); }
        }
    }
    if (found != requested.size()) { return juce::Result::fail("A selected clip no longer exists."); }
    edit(clipStep(ripple ? "Ripple delete" : "Delete", project(), clipIds),
        [candidate = std::move(candidate)](Project& value) { value = candidate; });
    return juce::Result::ok();
}

// Whether a clip shows the same thing throughout, so that lasting longer only
// shows it for longer: not another composition, nothing that plays, and nothing
// of it keyed, linked, driven or moving by itself. Nor may it go to nothing at
// its end, which would then be later.
static bool staysStill(const Project& project, const Clip& clip) {
    const auto asset = clip.composition == 0 ? findAsset(project.assets, clip.asset) : nullptr;
    if (asset == nullptr || asset->source == nullptr || asset->liveIdentity != nullptr || asset->hasLines() || Document::hasOwnLength(*asset)) { return false; }
    const auto* generator = generatorOf(*asset);
    if (generator != nullptr && (generator->category == GeneratorCategory::particles || generator->category == GeneratorCategory::music)) { return false; }
    const auto moves = [&project](Id owner, const PropertyMap& properties) {
        return std::any_of(properties.begin(), properties.end(), [](const auto& item) { return item.second.animated() || item.second.link.has_value(); })
            || std::any_of(project.routes.begin(), project.routes.end(), [owner](const auto& route) { return route.target == owner; });
    };
    const auto flow = clip.properties.find("noiseFlow");
    return clip.fadeOut.length <= 0 && (flow == clip.properties.end() || flow->second.base == 0) && !moves(clip.id, clip.properties)
        && std::none_of(clip.effects.begin(), clip.effects.end(), [&moves](const auto& effect) { return effect.type == "glitch" || moves(effect.id, effect.properties); });
}

// Still clips that ran to the end of `project` run to `length`, later than it.
// One that blends into another before then stays, as do those on locked tracks.
static void growStillClips(Project& project, double length) {
    const auto tempo = project.tempo();
    const auto lasts = [&](const Clip& clip) { return std::abs(clip.timing(tempo).end() - project.duration) <= 1.0e-9; };
    for (std::size_t index = 0; index < project.tracks.size(); ++index) {
        const auto& track = project.tracks[index];
        if (track.locked || track.kind != TrackKind::visual || track.clips.empty()) { continue; }
        const auto last = std::max_element(track.clips.begin(), track.clips.end(), [&](const auto& a, const auto& b) { return a.timing(tempo).start < b.timing(tempo).start; });
        if (!lasts(*last) || !staysStill(project, *last)) { continue; }
        auto timing = last->timing(tempo);
        timing.setEnd(length);
        const auto place = static_cast<std::size_t>(last - track.clips.begin());
        project.tracks.change(index).clips[place].setTiming(timing, tempo);
    }
}

juce::Result Document::trimTo(double length, const juce::String& label) {
    auto candidate = project();
    const auto result = endAt(candidate, length);
    if (result.failed()) { return result; }
    edit(label, [candidate = std::move(candidate)](Project& value) { value = candidate; });
    return juce::Result::ok();
}

juce::Result Document::endAt(Project& candidate, double length) {
    if (!std::isfinite(length) || length <= 0) { return juce::Result::fail("Enter a length longer than zero."); }
    const auto tempo = candidate.tempo();
    for (std::size_t index = 0; index < candidate.tracks.size(); ++index) {
        const auto& before = candidate.tracks[index];
        const auto past = std::any_of(before.clips.begin(), before.clips.end(), [&](const Clip& clip) { return clip.timing(tempo).end() > length + 1.0e-9; });
        if (!past) { continue; }
        if (before.locked) { return juce::Result::fail("Unlock " + juce::String(before.name) + " to trim it."); }
        auto& clips = candidate.tracks.change(index).clips;
        std::erase_if(clips, [&](const Clip& clip) { return clip.timing(tempo).start >= length - 1.0e-9; });
        for (auto& clip : clips) {
            auto timing = clip.timing(tempo);
            if (timing.end() <= length) { continue; }
            timing.setDuration(length - timing.start);
            if (!clip.setTiming(timing, tempo)) { return juce::Result::fail("Couldn't trim " + juce::String(clip.name) + "."); }
        }
    }
    if (length > candidate.duration + 1.0e-9) { growStillClips(candidate, length); }
    candidate.duration = length;
    candidate.clampLoop();
    return juce::Result::ok();
}

double Document::soonestEnd(const Project& project) {
    const auto tempo = project.tempo();
    const auto frame = project.frameRate > 0 ? 1.0 / project.frameRate : 1.0 / 60;
    auto soonest = frame;
    for (const auto& track : project.tracks) {
        for (const auto& clip : track.clips) {
            const auto timing = clip.timing(tempo);
            const auto fills = !track.locked && std::abs(timing.end() - project.duration) <= 1.0e-9;
            soonest = std::max(soonest, fills ? std::min(timing.start + frame, timing.end()) : timing.end());
        }
    }
    return soonest;
}

bool Document::onlyFillingClipsPast(double length) const {
    const auto& current = project();
    const auto tempo = current.tempo();
    for (const auto& track : current.tracks) {
        for (const auto& clip : track.clips) {
            const auto timing = clip.timing(tempo);
            if (timing.end() <= length + 1.0e-9) { continue; }
            if (track.locked || timing.start >= length - 1.0e-9 || std::abs(timing.end() - current.duration) > 1.0e-9) { return false; }
        }
    }
    return true;
}

std::size_t Document::compositionReferenceCount(Id definition) const {
    return definition == 0 ? 0 : countClips(state, [definition](const auto& clip) { return clip.composition == definition; });
}

juce::Result Document::removeComposition(Id definition) {
    if (definition == 0 || definition == scopeId || compositionReferenceCount(definition) != 0) {
        return juce::Result::fail("Only unused, closed compositions can be removed from the library.");
    }
    auto candidate = project();
    if (std::erase_if(candidate.definitions, [definition](const auto& value) { return value->id == definition; }) == 0) {
        return juce::Result::fail("The composition no longer exists.");
    }
    edit("Remove unused composition", [candidate = std::move(candidate)](Project& value) { value = candidate; });
    return juce::Result::ok();
}

bool Document::canReferenceComposition(Id definition) const {
    std::set<Id> visited;
    const auto visit = [&](auto&& self, Id id) -> bool {
        if (id == scopeId) { return false; }
        if (!visited.insert(id).second) { return true; }
        const auto found = findDefinition(state, id);
        if (found == nullptr) { return false; }
        for (const auto& track : found->tracks) {
            for (const auto& clip : track.clips) {
                if (clip.composition != 0 && !self(self, clip.composition)) { return false; }
            }
        }
        return true;
    };
    return definition != 0 && visit(visit, definition);
}

Clip Document::makeCompositionClip(Id id, const CompositionDefinition& definition, double time) {
    Clip clip;
    clip.id = id;
    clip.composition = definition.id;
    clip.name = definition.name.toStdString();
    double first = definition.duration, last = 0;
    for (const auto& track : definition.tracks) {
        for (const auto& source : track.clips) {
            const auto timing = source.timing(definition.tempo());
            if (!timing.valid() || timing.start >= definition.duration) { continue; }
            first = std::min(first, timing.start);
            last = std::max(last, std::min(timing.end(), definition.duration));
        }
    }
    if (last <= first) { first = 0; last = definition.duration; }
    clip.start = time;
    clip.offset = first;
    clip.duration = last - first;
    clip.properties = defaultProperties(objectPropertySpecs);
    return clip;
}

juce::Result Document::insertComposition(Id definition, double time, Id trackId, Id groupId, Id& clipId) {
    clipId = 0;
    if (!std::isfinite(time) || time < 0 || !canReferenceComposition(definition)) {
        return juce::Result::fail("That composition contains the one you're editing, so it can't go inside it.");
    }
    auto candidate = project();
    const auto source = findDefinition(candidate, definition);
    if (source == nullptr) { return juce::Result::fail("The composition no longer exists."); }
    auto highest = highestId();
    const auto required = trackId == 0 ? 2u : 1u;
    if (required > maximumId - highest) { return noIdentitiesLeft(); }
    auto clip = makeCompositionClip(++highest, *source, time);
    if (!clip.valid() || !clip.timing(candidate.tempo()).valid()) { return juce::Result::fail("The composition has invalid timing."); }
    if (trackId != 0) {
        const auto track = std::find_if(candidate.tracks.begin(), candidate.tracks.end(), [trackId](const auto& value) { return value.id == trackId; });
        if (track == candidate.tracks.end() || track->locked || track->kind != TrackKind::visual || !candidate.tracks.change(track).insert(clip, candidate.tempo())) {
            return juce::Result::fail("Use an unlocked visual track with room for the composition.");
        }
    } else {
        if (groupId != 0 && findGroup(candidate, groupId) == nullptr) { return juce::Result::fail("The destination group no longer exists."); }
        Track track;
        track.id = ++highest;
        track.name = clip.name;
        track.group = groupId;
        track.clips = {clip};
        candidate.tracks.push_back(std::move(track));
    }
    candidate.duration = std::max(candidate.duration, clip.end());
    const auto graph = validateCompositionGraph(mergeScope(candidate));
    if (!graph) { return juce::Result::fail(graph.error); }
    lastId = highest;
    edit("Insert composition", [candidate = std::move(candidate)](Project& value) { value = candidate; });
    clipId = clip.id;
    return juce::Result::ok();
}

juce::Result Document::makeCompositionUnique(Id clipId, Id& definitionId) {
    definitionId = 0;
    auto candidate = project();
    const auto* track = findClipTrack(candidate, clipId);
    if (track != nullptr && track->locked) { return juce::Result::fail("Unlock the track before making its composition unique."); }
    auto* target = changeClip(candidate, clipId);
    if (target == nullptr || target->composition == 0) { return juce::Result::fail("Select a composition instance."); }
    const auto found = findDefinition(candidate, target->composition);
    if (found == nullptr) { return juce::Result::fail("The referenced composition no longer exists."); }
    auto copy = std::make_shared<CompositionDefinition>(*found);
    std::size_t required = 1 + copy->groups.size() + copy->tracks.size() + copy->cameras.size() + copy->cameraCuts.size() + copy->effects.size() + copy->markers.size()
        + copy->modulators.size() + copy->routes.size();
    for (const auto& group : copy->groups) { required += group.effects.size(); }
    for (const auto& track : copy->tracks) {
        required += track.effects.size() + track.clips.size();
        for (const auto& clip : track.clips) { required += clip.effects.size(); }
    }
    auto highest = highestId();
    if (required > maximumId - highest) { return noIdentitiesLeft(); }
    // Every renumbered property owner, so routes and links can follow.
    std::map<Id, Id> owners;
    copy->id = ++highest;
    copy->name += " copy";
    std::map<Id, Id> groups, cameras;
    for (auto& group : copy->groups) {
        const auto old = group.id;
        renumber(group, highest, owners);
        groups.emplace(old, group.id);
        renumber(group.effects, highest, owners);
    }
    for (auto& group : copy->groups) {
        if (group.parent != 0) {
            if (!groups.contains(group.parent)) { return juce::Result::fail("Invalid composition group hierarchy."); }
            group.parent = groups.at(group.parent);
        }
    }
    for (const auto& track : copy->tracks) {
        if (track.group != 0 && !groups.contains(track.group)) { return juce::Result::fail("Invalid composition group reference."); }
    }
    std::map<Id, Id> tracks;
    copy->tracks.changeAll([&](Track& track) {
        const auto old = track.id;
        track.id = ++highest;
        tracks.emplace(old, track.id);
        renumber(track.effects, highest, owners);
        if (track.group != 0) { track.group = groups.at(track.group); }
        for (auto& clip : track.clips) {
            renumber(clip, highest, owners);
            renumber(clip.effects, highest, owners);
        }
    });
    for (auto& camera : copy->cameras) {
        const auto old = camera.id;
        renumber(camera, highest, owners);
        cameras.emplace(old, camera.id);
    }
    for (auto& cut : copy->cameraCuts) {
        if (!cameras.contains(cut.camera)) { return juce::Result::fail("Invalid composition camera reference."); }
        cut.id = ++highest;
        cut.camera = cameras.at(cut.camera);
    }
    for (auto& marker : copy->markers) { marker.id = ++highest; }
    renumber(copy->effects, highest, owners);
    const auto remap = [&](Id id) { const auto found = owners.find(id); return found != owners.end() ? found->second : Id(0); };
    std::map<Id, Id> modulators;
    for (auto& modulator : copy->modulators) {
        const auto old = modulator.id;
        modulator.id = ++highest;
        modulators.emplace(old, modulator.id);
        listenInstead(modulator, tracks);
    }
    for (auto& route : copy->routes) {
        route.id = ++highest;
        route.modulator = modulators.contains(route.modulator) ? modulators.at(route.modulator) : 0;
        route.target = remap(route.target);
    }
    forEachPropertyMap(*copy, [&](Id, auto& properties) {
        for (auto& [name, curve] : properties) {
            if (curve.link.has_value()) { curve.link->source = remap(curve.link->source); }
        }
    });
    copy->tracks.changeEach([](const Track& track) { return std::any_of(track.clips.begin(), track.clips.end(), [](const Clip& clip) { return clip.particles.from != 0 || clip.particles.drawnAs != 0; }); }, [&](Track& track) {
        for (auto& clip : track.clips) {
            clip.particles.from = remap(clip.particles.from);
            clip.particles.drawnAs = remap(clip.particles.drawnAs);
        }
    });
    for (auto& camera : copy->cameras) {
        camera.target = remap(camera.target);
        camera.parent = remap(camera.parent);
        camera.scene = groups.contains(camera.scene) ? groups.at(camera.scene) : 0;
    }
    pruneReferences(*copy);
    // Only this definition is forked. Media and referenced child definitions
    // remain shared, while all authored identities within this scope are fresh.
    target->composition = copy->id;
    target->name = copy->name.toStdString();
    candidate.definitions.push_back(copy);
    const auto graph = validateCompositionGraph(mergeScope(candidate));
    if (!graph || !validGroupHierarchy(*copy)) { return juce::Result::fail(graph ? "Invalid copied group hierarchy." : graph.error); }
    lastId = highest;
    edit("Make composition unique", [candidate = std::move(candidate)](Project& value) { value = candidate; });
    definitionId = copy->id;
    return juce::Result::ok();
}

juce::Result Document::groupTracks(const std::vector<Id>& ids, Id& made) {
    if (ids.empty()) { return juce::Result::fail("Pick tracks to group."); }
    const auto& current = project();
    // The new group sits where its members did when they shared a parent.
    std::optional<Id> shared;
    bool same = true;
    for (const auto id : ids) {
        const auto* group = findGroup(current, id);
        const auto track = std::find_if(current.tracks.begin(), current.tracks.end(), [id](const auto& item) { return item.id == id; });
        if (group == nullptr && track == current.tracks.end()) { return juce::Result::fail("A track to group no longer exists."); }
        const auto parent = group != nullptr ? group->parent : track->group;
        if (shared.has_value() && *shared != parent) { same = false; }
        shared = parent;
    }
    Group group;
    group.id = newId();
    group.name = "Group " + std::to_string(current.groups.size() + 1);
    group.parent = same && shared.has_value() ? *shared : 0;
    const auto grouped = tryEdit(ids.size() > 1 ? "Group tracks" : "Group track", [&ids, &group](Project& updated) {
        updated.groups.push_back(group);
        for (const auto id : ids) {
            auto* member = findGroup(updated, id);
            if (member != nullptr) { member->parent = group.id; }
            auto* track = updated.tracks.changeById(id);
            if (track != nullptr) { track->group = group.id; }
        }
        return validGroupHierarchy(updated);
    });
    if (!grouped) { return juce::Result::fail("Those tracks can't share a group."); }
    made = group.id;
    return juce::Result::ok();
}

juce::Result Document::ungroup(const std::vector<Id>& groups, juce::String& lost) {
    const auto& current = project();
    std::vector<Id> dissolved;
    for (const auto id : groups) {
        if (findGroup(current, id) != nullptr) { dissolved.push_back(id); }
    }
    if (dissolved.empty()) { return juce::Result::fail("Select a group to ungroup."); }
    // Whether a group's own transform or look was doing anything.
    bool styled = false;
    for (const auto id : dissolved) {
        const auto* group = findGroup(current, id);
        for (const auto& spec : objectPropertySpecs) {
            const auto curve = curveOrDefault(group->properties, spec);
            if (curve.animated() || curve.link.has_value() || std::abs(curve.base - spec.defaultValue) > 1.0e-9) { styled = true; }
        }
        if (std::any_of(current.routes.begin(), current.routes.end(), [id](const auto& route) { return route.target == id; })) { styled = true; }
    }
    lost = styled ? (dissolved.size() > 1 ? "The groups' own transforms and looks no longer apply." : "The group's own transform and look no longer apply.") : juce::String();
    const auto ungrouped = tryEdit(dissolved.size() > 1 ? "Ungroup " + juce::String(static_cast<int>(dissolved.size())) + " groups" : juce::String("Ungroup"), [&](Project& updated) {
        for (const auto id : dissolved) {
            const auto* found = findGroup(updated, id);
            if (found == nullptr) { continue; }
            const auto group = *found;
            // Its tracks and groups, up a level, playing as they did.
            const auto copyEffects = [&](std::vector<EffectInstance>& effects) {
                std::map<Id, Id> owners;
                for (auto effect : group.effects) {
                    const auto clone = newId();
                    owners.emplace(effect.id, clone);
                    effect.id = clone;
                    effects.push_back(std::move(effect));
                }
                cloneDrivers(updated, owners, [this] { return newId(); });
            };
            for (std::size_t index = 0; index < updated.tracks.size(); ++index) {
                if (updated.tracks[index].group != id) { continue; }
                auto* track = updated.tracks.changeById(updated.tracks[index].id);
                track->group = group.parent;
                track->muted = track->muted || group.muted;
                track->solo = track->solo || group.solo;
                copyEffects(track->effects);
            }
            for (auto& child : updated.groups) {
                if (child.parent != id || child.id == id) { continue; }
                child.parent = group.parent;
                child.muted = child.muted || group.muted;
                child.solo = child.solo || group.solo;
                copyEffects(child.effects);
            }
            for (auto& camera : updated.cameras) {
                if (camera.parent == id) { camera.parent = group.parent; }
                if (camera.target == id) { camera.target = group.parent; }
            }
            std::erase_if(updated.groups, [id](const auto& item) { return item.id == id; });
        }
        return validGroupHierarchy(updated);
    });
    if (!ungrouped) { return juce::Result::fail("Those groups can't be ungrouped."); }
    return juce::Result::ok();
}

juce::Result Document::createComposition(const std::vector<Id>& clipIds, juce::String name, Id& instanceId) {
    const auto& state = project();
    instanceId = 0;
    name = name.trim();
    const std::set<Id> selected(clipIds.begin(), clipIds.end());
    if (selected.empty() || selected.size() != clipIds.size() || name.isEmpty() || name.length() > 200) {
        return juce::Result::fail("Select distinct clips and name the composition (up to 200 characters).");
    }
    const auto graph = validateCompositionGraph(mergeScope(state));
    if (!graph || !validGroupHierarchy(state)) { return juce::Result::fail("The existing composition structure is invalid."); }
    auto definition = std::make_shared<CompositionDefinition>();
    // Keep the owning time coordinate: track/group curves and modulation phase
    // must not restart when only part of a group is moved into a composition.
    // The new instance trims this source to the selected interval.
    definition->name = name;
    definition->duration = state.duration;
    definition->bpm = state.bpm;
    definition->tempoChanges = state.tempoChanges;
    definition->frameRate = state.frameRate;
    definition->timeDisplay = state.timeDisplay;
    definition->beatsPerBar = state.beatsPerBar;
    definition->snapBeats = state.snapBeats;
    definition->gridSnap = state.gridSnap;
    double first = std::numeric_limits<double>::infinity(), last = 0;
    std::size_t count = 0, insertion = state.tracks.size();
    std::set<Id> requiredGroups;
    for (std::size_t index = 0; index < state.tracks.size(); ++index) {
        const auto& track = state.tracks[index];
        auto copy = track;
        std::erase_if(copy.clips, [&](const auto& clip) { return !selected.contains(clip.id); });
        if (copy.clips.empty()) { continue; }
        if (track.locked) { return juce::Result::fail("Unlock selected tracks before creating a composition."); }
        insertion = std::min(insertion, index);
        for (const auto& clip : copy.clips) {
            const auto timing = clip.timing(state.tempo());
            if (!clip.valid() || !timing.valid()) { return juce::Result::fail("A selected clip has invalid timing or properties."); }
            first = std::min(first, timing.start);
            last = std::max(last, timing.end());
            ++count;
        }
        // Capture effective visibility across the new scope boundary. Solo is
        // scoped independently inside the definition after this operation.
        copy.muted = !trackIsAudible(state, track);
        copy.solo = false;
        // Ancestors already collected end the walk (their own were too).
        for (auto group = track.group; group != 0 && requiredGroups.insert(group).second;) {
            const auto* found = findGroup(state, group);
            group = found != nullptr ? found->parent : 0;
        }
        definition->tracks.push_back(std::move(copy));
    }
    if (count != selected.size()) { return juce::Result::fail("A selected clip no longer exists."); }
    auto candidate = state;
    auto highest = highestId();
    std::size_t required = 3 + definition->tracks.size() + requiredGroups.size();
    for (const auto& track : definition->tracks) { required += track.effects.size(); }
    for (const auto& group : state.groups) { if (requiredGroups.contains(group.id)) { required += group.effects.size(); } }
    required += 2 * state.routes.size() + state.modulators.size();
    if (required > maximumId - highest) { return noIdentitiesLeft(); }
    definition->id = ++highest;
    // copies: every root owner copied (not moved) into the definition.
    std::map<Id, Id> groupIds, copies;
    for (const auto& group : state.groups) {
        if (!requiredGroups.contains(group.id)) { continue; }
        auto copy = group;
        copy.solo = false;
        renumber(copy, highest, copies);
        groupIds.emplace(group.id, copy.id);
        renumber(copy.effects, highest, copies);
        definition->groups.push_back(std::move(copy));
    }
    for (auto& group : definition->groups) { if (group.parent != 0) { group.parent = groupIds.at(group.parent); } }
    std::map<Id, Id> tracks;
    definition->tracks.changeAll([&](Track& track) {
        const auto old = track.id;
        track.id = ++highest;
        tracks.emplace(old, track.id);
        if (track.group != 0) { track.group = groupIds.at(track.group); }
        renumber(track.effects, highest, copies);
    });
    // Routes follow their targets: clip (and clip effect) routes move into the
    // definition; routes on copied groups are copied. Each modulator they use
    // is copied once, so the definition owns its own clocks.
    std::set<Id> movedTargets(selected.begin(), selected.end());
    for (const auto& track : definition->tracks) {
        for (const auto& clip : track.clips) { for (const auto& effect : clip.effects) { movedTargets.insert(effect.id); } }
    }
    std::map<Id, Id> modulatorIds;
    std::set<Id> movedRoutes;
    for (const auto& route : state.routes) {
        const auto group = copies.find(route.target);
        const bool moved = movedTargets.contains(route.target);
        if (!moved && group == copies.end()) { continue; }
        if (!modulatorIds.contains(route.modulator)) {
            const auto source = std::find_if(state.modulators.begin(), state.modulators.end(), [&](const auto& item) { return item.id == route.modulator; });
            if (source == state.modulators.end()) { continue; }
            auto copy = *source;
            copy.id = ++highest;
            modulatorIds.emplace(route.modulator, copy.id);
            definition->modulators.push_back(std::move(copy));
        }
        auto copy = route;
        copy.id = ++highest;
        copy.modulator = modulatorIds.at(route.modulator);
        if (!moved) { copy.target = group->second; }
        definition->routes.push_back(std::move(copy));
        if (moved) { movedRoutes.insert(route.id); }
    }
    std::erase_if(candidate.routes, [&](const auto& route) { return movedRoutes.contains(route.id); });
    // Links follow copied owners; links to material left in the root cannot
    // cross the composition boundary and are pruned.
    forEachPropertyMap(*definition, [&](Id, auto& properties) {
        for (auto& [property, curve] : properties) {
            if (!curve.link.has_value()) { continue; }
            const auto copy = copies.find(curve.link->source);
            if (copy != copies.end()) { curve.link->source = copy->second; }
        }
    });
    pruneReferences(*definition);
    Clip instance;
    instance.id = ++highest;
    instance.composition = definition->id;
    instance.name = name.toStdString();
    instance.start = first;
    instance.duration = last - first;
    instance.offset = first;
    instance.properties = defaultProperties(objectPropertySpecs);
    Track replacement;
    replacement.id = ++highest;
    replacement.name = name.toStdString();
    replacement.clips = {instance};
    replacement.solo = std::any_of(state.tracks.begin(), state.tracks.end(), [](const auto& track) { return track.solo; })
        || std::any_of(state.groups.begin(), state.groups.end(), [](const auto& group) { return group.solo; });
    const auto isSelected = [&](const Clip& clip) { return selected.contains(clip.id); };
    std::set<Id> emptiedTracks;
    candidate.tracks.changeEach([&](const Track& track) { return std::any_of(track.clips.begin(), track.clips.end(), isSelected); }, [&](Track& track) {
        std::erase_if(track.clips, isSelected);
        if (track.clips.empty()) { emptiedTracks.insert(track.id); }
    });
    candidate.tracks.eraseIf([&](const Track& track) { return emptiedTracks.contains(track.id); });
    // What listens to a track that moved inside whole follows it there.
    std::erase_if(tracks, [&](const auto& moved) { return !emptiedTracks.contains(moved.first); });
    for (auto* modulators : {&candidate.modulators, &definition->modulators}) {
        for (auto& modulator : *modulators) { listenInstead(modulator, tracks); }
    }
    // Prune only ancestors emptied by this operation, retaining unrelated empty
    // tracks/groups and any partial group still containing unselected material.
    for (;;) {
        std::set<Id> emptyGroups;
        for (const auto& group : candidate.groups) {
            if (!requiredGroups.contains(group.id)) { continue; }
            const bool used = std::any_of(candidate.tracks.begin(), candidate.tracks.end(), [&](const auto& track) { return track.group == group.id; })
                || std::any_of(candidate.groups.begin(), candidate.groups.end(), [&](const auto& child) { return child.parent == group.id; });
            if (!used) { emptyGroups.insert(group.id); }
        }
        if (emptyGroups.empty()) { break; }
        std::erase_if(candidate.groups, [&](const auto& group) { return emptyGroups.contains(group.id); });
    }
    candidate.tracks.insert(candidate.tracks.begin() + static_cast<std::ptrdiff_t>(insertion), std::move(replacement));
    definition->duration = std::max(definition->duration, last);
    candidate.duration = std::max(candidate.duration, last);
    candidate.definitions.push_back(definition);
    const auto expanded = validateCompositionGraph(mergeScope(candidate));
    if (!expanded) { return juce::Result::fail(expanded.error); }
    // Publish identities and one undo snapshot only after every check succeeds.
    lastId = highest;
    edit("Create composition", [candidate = std::move(candidate)](Project& project) { project = candidate; });
    instanceId = instance.id;
    return juce::Result::ok();
}

juce::Result Document::setClipTimings(const std::vector<std::pair<Id, ClipTiming>>& timings) {
    if (timings.size() == 1) { return setClipTiming(timings.front().first, timings.front().second); }
    return applyClipTimings(timings, "Change clip timing", {});
}

juce::Result Document::nudgeClips(const std::vector<Id>& clips, double seconds) {
    const auto& state = project();
    const auto tempo = state.tempo();
    std::vector<std::pair<Id, ClipTiming>> timings;
    for (const auto& track : state.tracks) {
        for (const auto& clip : track.clips) {
            if (std::find(clips.begin(), clips.end(), clip.id) == clips.end()) { continue; }
            auto timing = clip.timing(tempo);
            if (timing.start + seconds < -1.0e-9) { return juce::Result::fail("Clips can't move before the start."); }
            timing.moveTo(std::max(0.0, timing.start + seconds));
            timings.emplace_back(clip.id, timing);
        }
    }
    if (timings.empty()) { return juce::Result::ok(); }
    std::vector<Id> moved;
    for (const auto& timing : timings) { moved.push_back(timing.first); }
    return applyClipTimings(timings, clipStep("Nudge", state, moved), "timeline.nudge.clips");
}

// A clip can blend with the one either side of it, no more.
static const char* const tooMuchOverlap = "Clips can only overlap the one before or after them, to blend. This would cover one, or three at once.";

juce::Result Document::applyClipTimings(const std::vector<std::pair<Id, ClipTiming>>& timings, const juce::String& label, const juce::String& control) {
    const auto& state = project();
    const auto tempo = state.tempo();
    auto tracks = state.tracks;
    bool changed = false;
    std::set<std::size_t> touched;
    for (const auto& [clipId, timing] : timings) {
        if (!timing.valid()) { return juce::Result::fail("Enter a start of 0 or more, and a duration and speed above 0."); }
        if (!timing.withinLimits()) { return juce::Result::fail(limitsMessage); }
        const auto track = std::find_if(tracks.begin(), tracks.end(), [clipId](const Track& item) { return holdsClip(item, clipId); });
        if (track == tracks.end()) { return juce::Result::fail("A selected clip no longer exists."); }
        if (track->locked) { return juce::Result::fail("Unlock the track before changing clip timing."); }
        const auto clip = std::find_if(track->clips.begin(), track->clips.end(), [clipId](const Clip& item) { return item.id == clipId; });
        auto next = *clip;
        if (!next.setTiming(timing, tempo)) { return juce::Result::fail("The requested timing is invalid."); }
        changed = changed || !next.sameTiming(*clip);
        const auto position = clip - track->clips.begin();
        touched.insert(static_cast<std::size_t>(track - tracks.begin()));
        tracks.change(track).clips[static_cast<std::size_t>(position)] = std::move(next);
    }
    for (const auto index : touched) {
        if (!tracks[index].onlyBlends(tempo)) { return juce::Result::fail(tooMuchOverlap); }
    }
    if (!changed) { return juce::Result::ok(); }
    auto apply = [tracks = std::move(tracks), touched = std::move(touched)](Project& project) mutable {
        const auto tempo = project.tempo();
        for (const auto index : touched) {
            auto& track = tracks.change(index);
            for (const auto& clip : track.clips) { project.duration = std::max(project.duration, clip.timing(tempo).end()); }
            track.sortClips(tempo);
        }
        project.tracks = std::move(tracks);
    };
    if (control.isEmpty()) {
        edit(label, std::move(apply));
    } else {
        editCoalesced(label, control, std::move(apply));
    }
    return juce::Result::ok();
}

juce::Result Document::setClipTiming(Id clipId, ClipTiming resolvedSeconds) {
    const auto& state = project();
    if (!resolvedSeconds.valid()) { return juce::Result::fail("Enter a start of 0 or more, and a duration and speed above 0."); }
    if (!resolvedSeconds.withinLimits()) { return juce::Result::fail(limitsMessage); }
    for (std::size_t trackIndex = 0; trackIndex < state.tracks.size(); ++trackIndex) {
        const auto& track = state.tracks[trackIndex];
        for (std::size_t clipIndex = 0; clipIndex < track.clips.size(); ++clipIndex) {
            const auto& original = track.clips[clipIndex];
            if (original.id != clipId) { continue; }
            if (track.locked) { return juce::Result::fail("Unlock the track before changing clip timing."); }
            auto changed = original;
            if (!changed.setTiming(resolvedSeconds, state.tempo()) || !track.canChange(changed, state.tempo())) {
                return juce::Result::fail(tooMuchOverlap);
            }
            if (changed.sameTiming(original)) {
                return juce::Result::ok();
            }
            edit("Change clip timing", [trackIndex, clipIndex, changed = std::move(changed)](Project& project) {
                auto& track = project.tracks.change(trackIndex);
                project.duration = std::max(project.duration, changed.timing(project.tempo()).end());
                track.clips[clipIndex] = changed;
                track.sortClips(project.tempo());
            });
            return juce::Result::ok();
        }
    }
    return juce::Result::fail("The selected clip no longer exists.");
}

juce::Result Document::blendClips(const std::vector<Id>& clips, double seconds, std::vector<Id>& blended) {
    blended.clear();
    const auto& state = project();
    const auto tempo = state.tempo();
    const auto listed = [&clips](Id id) { return std::find(clips.begin(), clips.end(), id) != clips.end(); };
    std::vector<std::pair<Id, ClipTiming>> timings;
    bool locked = false;
    for (const auto& track : state.tracks) {
        // The track as it is with each join blended so far.
        auto made = track;
        for (std::size_t index = 1; index < track.clips.size(); ++index) {
            const auto& before = track.clips[index - 1];
            const auto& after = track.clips[index];
            if (!(listed(before.id) && listed(after.id)) || std::abs(after.timing(tempo).start - before.timing(tempo).end()) > Track::shortestBlend) { continue; }
            if (track.locked) { locked = true; continue; }
            auto first = made.clips[index - 1].timing(tempo), second = made.clips[index].timing(tempo);
            // Half either side of the join, leaving each some time of its own.
            const auto half = std::min({seconds, first.duration() * .5, second.duration() * .5}) / 2;
            const auto join = first.end();
            const auto start = std::max(0.0, join - half);
            second.offset = second.localTime(start);
            second.setStart(start);
            first.setEnd(join + half);
            auto trial = made;
            if (!trial.clips[index - 1].setTiming(first, tempo) || !trial.clips[index].setTiming(second, tempo) || !trial.onlyBlends(tempo)) { continue; }
            made = std::move(trial);
            blended.push_back(after.id);
        }
        if (made.clips.size() != track.clips.size()) { continue; }
        for (std::size_t index = 0; index < track.clips.size(); ++index) {
            if (!made.clips[index].sameTiming(track.clips[index])) { timings.emplace_back(track.clips[index].id, made.clips[index].timing(tempo)); }
        }
    }
    if (blended.empty()) { return juce::Result::fail(locked ? "Unlock the track to blend its clips." : "Select clips that meet end to end on a track to blend them."); }
    return applyClipTimings(timings, blended.size() == 1 ? "Blend clips" : "Blend " + juce::String(static_cast<int>(blended.size())) + " joins", {});
}

juce::Result Document::setBlendLength(Id clip, double seconds) {
    const auto& state = project();
    const auto tempo = state.tempo();
    const auto* track = findClipTrack(state, clip);
    if (track == nullptr) { return juce::Result::fail("The clip no longer exists."); }
    if (track->locked) { return juce::Result::fail("Unlock the track to change its blends."); }
    const auto overlaps = track->overlaps(tempo);
    const auto found = std::find_if(overlaps.begin(), overlaps.end(), [clip](const auto& overlap) { return overlap.to == clip; });
    if (found == overlaps.end() || !std::isfinite(seconds)) { return juce::Result::fail("The clip doesn't blend with the one before it."); }
    auto first = findClip(state, found->from)->timing(tempo), second = findClip(state, clip)->timing(tempo);
    // Each keeps a moment to itself, clear of its blend at its other end.
    constexpr double moment = .05;
    auto earliest = first.start, latest = second.end();
    for (const auto& other : overlaps) {
        if (other.to == found->from) { earliest = std::max(earliest, other.end); }
        if (other.from == clip) { latest = std::min(latest, other.start); }
    }
    const auto middle = (found->start + found->end) / 2;
    const auto most = std::min(middle - earliest, latest - middle) - moment;
    const auto half = std::max(std::min(seconds / 2, most), Track::shortestBlend);
    if (!(most > Track::shortestBlend)) { return juce::Result::fail("There's no room to change how long this blend is."); }
    first.setEnd(middle + half);
    second.offset = second.localTime(middle - half);
    second.setStart(middle - half);
    return applyClipTimings({{found->from, first}, {clip, second}}, "Change blend duration", "blend.length." + juce::String(clip));
}

juce::Result Document::removeBlend(Id clip) {
    const auto& state = project();
    const auto tempo = state.tempo();
    const auto* track = findClipTrack(state, clip);
    if (track == nullptr) { return juce::Result::fail("The clip no longer exists."); }
    if (track->locked) { return juce::Result::fail("Unlock the track to change its blends."); }
    for (const auto& overlap : track->overlaps(tempo)) {
        if (overlap.to != clip) { continue; }
        auto first = findClip(state, overlap.from)->timing(tempo), second = findClip(state, clip)->timing(tempo);
        // They meet halfway through it.
        const auto middle = (overlap.start + overlap.end) / 2;
        first.setEnd(middle);
        second.offset = second.localTime(middle);
        second.setStart(middle);
        return applyClipTimings({{overlap.from, first}, {clip, second}}, "Remove blend", {});
    }
    return juce::Result::fail("The clip doesn't blend with the one before it.");
}

juce::Result Document::setLineChange(Id clip, LineChange change) {
    const auto* track = findClipTrack(project(), clip);
    const auto* found = findClip(project(), clip);
    if (track == nullptr || found == nullptr) { return juce::Result::fail("The clip no longer exists."); }
    if (track->locked) { return juce::Result::fail("Unlock the track to change how its lines come and go."); }
    if (found->lines == change) { return juce::Result::ok(); }
    edit("Change how lines come and go", [clip, change](Project& project) { changeClip(project, clip)->lines = change; });
    return juce::Result::ok();
}

juce::Result Document::setClipBlend(Id clip, ClipBlend blend) {
    blend.pieces = std::clamp(blend.pieces, 1, ClipBlend::mostPieces);
    const auto* track = findClipTrack(project(), clip);
    const auto* found = findClip(project(), clip);
    if (track == nullptr || found == nullptr) { return juce::Result::fail("The clip no longer exists."); }
    if (track->locked) { return juce::Result::fail("Unlock the track to change its blends."); }
    if (found->blend == blend) { return juce::Result::ok(); }
    const auto kind = found->blend.kind != blend.kind;
    const auto apply = [clip, blend](Project& project) { changeClip(project, clip)->blend = blend; };
    if (kind) {
        edit("Change blend", apply);
    } else {
        editCoalesced("Change blend pieces", "blend.pieces." + juce::String(clip), apply);
    }
    return juce::Result::ok();
}

juce::Result Document::fadeClip(Project& project, Id clip, bool in, double seconds, ClipBlend how) {
    how.pieces = std::clamp(how.pieces, 1, ClipBlend::mostPieces);
    const auto tempo = project.tempo();
    const auto* track = findClipTrack(project, clip);
    const auto* found = findClip(project, clip);
    if (track == nullptr || found == nullptr) { return juce::Result::fail("The clip no longer exists."); }
    if (track->locked) { return juce::Result::fail("Unlock the track to change how its clips come and go."); }
    if (!std::isfinite(seconds)) { return juce::Result::fail("That isn't a length of time."); }
    const auto timing = found->timing(tempo);
    auto from = timing.start, to = timing.end();
    for (const auto& blend : track->overlaps(tempo)) {
        if (in ? blend.to == clip : blend.from == clip) { return juce::Result::fail("It blends with another clip there."); }
        if (blend.to == clip) { from = blend.end; }
        if (blend.from == clip) { to = blend.start; }
    }
    const auto fadeOver = [&](bool start, double length, ClipBlend way) {
        ClipFade fade {length, way};
        if (length > 0 && found->timeBase == ClipTimeBase::beats) { fade.length = std::max(0.0, start ? tempo.beats(timing.start + length) - found->start : found->end() - tempo.beats(timing.end() - length)); }
        return fade;
    };
    // The other end keeps its own, as much of it as there was room for.
    auto other = in ? found->fadeOut : found->fadeIn;
    for (const auto& fade : track->fades(tempo)) {
        if (fade.clip != clip || fade.in == in) { continue; }
        (in ? to : from) = in ? fade.start : fade.end;
        const auto fitted = fadeOver(!in, fade.end - fade.start, fade.how);
        if (fitted.length < other.length - 1.0e-9) { other = fitted; }
    }
    seconds = std::clamp(seconds, 0.0, std::max(0.0, to - from));
    const auto fade = fadeOver(in, seconds > Track::shortestBlend ? seconds : 0.0, how);
    if ((in ? found->fadeIn : found->fadeOut) == fade) { return juce::Result::ok(); }
    auto& changed = *changeClip(project, clip);
    changed.fadeIn = in ? fade : other;
    changed.fadeOut = in ? other : fade;
    return juce::Result::ok();
}

juce::Result Document::setClipFade(Id clip, bool in, double seconds, ClipBlend how) {
    auto candidate = project();
    const auto made = fadeClip(candidate, clip, in, seconds, how);
    if (made.failed()) { return made; }
    const auto changed = std::pair(findClip(candidate, clip)->fadeIn, findClip(candidate, clip)->fadeOut);
    const auto before = in ? findClip(project(), clip)->fadeIn : findClip(project(), clip)->fadeOut, after = in ? changed.first : changed.second;
    if (before == after) { return juce::Result::ok(); }
    const juce::String end(in ? "in" : "out");
    const auto apply = [clip, changed](Project& project) { std::tie(changeClip(project, clip)->fadeIn, changeClip(project, clip)->fadeOut) = changed; };
    if (before.length > 0 && after.length > 0 && before.how.kind == after.how.kind) {
        editCoalesced("Change fade " + end, "fade." + end + "." + juce::String(clip), apply);
    } else {
        edit((!(after.length > 0) ? "Remove fade " : before.length > 0 ? "Change fade " : "Fade ") + end, apply);
    }
    return juce::Result::ok();
}
}
