#pragma once

#include "Animation.h"
#include "Effects.h"
#include "ClipTiming.h"
#include "ParticleChoice.h"
#include "SharedList.h"
#include "Tempo.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace motion {
// Intervals are stored as start + duration. Returns the largest duration whose
// floating end does not pass `end`, so adjacent intervals never overlap.
inline double spanUntil(double start, double end) {
    auto duration = end - start;
    while (duration > 0 && start + duration > end) { duration = std::nextafter(duration, 0.0); }
    return duration;
}

enum class ClipTimeBase { seconds, beats };

struct LuaClipBake;

// How a clip comes in where it overlaps the one before it on its track: that
// one turns into it, fades out as it fades in, or is rubbed out as it is
// drawn. Audio always crossfades.
enum class BlendKind { morph, fade, draw };
inline constexpr std::array<const char*, 3> blendKindNames {"morph", "fade", "draw"};
// As they are shown.
inline constexpr std::array<const char*, 3> blendKindLabels {"Morph", "Fade", "Draw"};
struct ClipBlend {
    static constexpr int mostPieces = 200;
    BlendKind kind = BlendKind::morph;
    // How many pieces a morph breaks lines into, each of which goes to one
    // near it; 1 bends each line whole.
    int pieces = 24;
    bool operator==(const ClipBlend&) const = default;
};

// How a clip comes in out of nothing at its start, or goes to nothing at its
// end: it opens out of a dot, or closes to one; brightens or dims; or is drawn
// or rubbed out. Sound always fades. An end that blends with another clip does
// that instead, and keeps this for when it doesn't.
struct ClipFade {
    // In its clip's own time base, as its duration is; 0 for none.
    double length = 0;
    ClipBlend how {BlendKind::fade};
    bool operator==(const ClipFade&) const = default;
};

// How a clip of lyrics or subtitles changes from line to line: at once, a
// letter at a time, drawn as the last is rubbed out, by moving its lines, or
// by fading.
enum class LineChange { cut, type, draw, morph, fade };
inline constexpr std::array<const char*, 5> lineChangeNames {"cut", "type", "draw", "morph", "fade"};

struct Clip {
    Id id = 0;
    Id asset = 0;
    Id composition = 0;
    std::string name;
    double start = 0.0;
    double duration = 5.0;
    double offset = 0.0;
    double rate = 1.0;
    PropertyMap properties;
    std::vector<EffectInstance> effects;
    ClipTimeBase timeBase = ClipTimeBase::seconds;
    double contentBpm = 120;
    // Position keys aligned on all three axes travel one spatial path; aligned
    // rotation keys interpolate as orientations, free of gimbal lock.
    bool spatialPath = false;
    bool quaternionRotation = false;
    // Lua clips with sliders keep their own baked frames (runtime cache, also
    // saved with the project).
    std::shared_ptr<const LuaClipBake> luaBake;
    // How it comes in where it overlaps the clip before it.
    ClipBlend blend;
    ClipFade fadeIn, fadeOut;
    // Lyrics' and subtitles' only.
    LineChange lines = LineChange::cut;
    // A clip of particles' only.
    ParticleChoice particles;

    // Canonical fields above use beats for musical clips, seconds otherwise.
    // Resolved content remains seconds so visual curves and their tangents are
    // never rewritten when the project tempo changes. Under a tempo map a
    // musical clip's content follows the beats exactly, through steps and
    // ramps alike.
    ClipTiming timing(const Tempo& tempo) const {
        if (timeBase == ClipTimeBase::seconds) { return {start, end(), offset, rate}; }
        const auto first = tempo.seconds(start);
        const auto last = tempo.seconds(end());
        ClipTiming resolved(first, last, offset * (60 / contentBpm), rate * (tempo.averageBpm(start, end()) / contentBpm));
        if (!tempo.constant()) { resolved.warp = ClipTiming::BeatWarp {tempo, 0, 1, start, rate * 60 / contentBpm}; }
        return resolved;
    }
    double curveBpm(const Tempo& tempo) const { return timeBase == ClipTimeBase::beats ? contentBpm : tempo.initialBpm(); }
    // The same authored placement: start, duration, offset and rate.
    bool sameTiming(const Clip& other) const { return start == other.start && duration == other.duration && offset == other.offset && rate == other.rate; }
    // Arithmetic can leave a start a few ULPs before `boundary`; step it past
    // without moving the content.
    void nudgeStartPast(double boundary, const Tempo& tempo) {
        for (int step = 0; step < 4 && timing(tempo).start < boundary; ++step) { start = std::nextafter(start, std::numeric_limits<double>::infinity()); }
    }
    bool setTiming(ClipTiming value, const Tempo& tempo) {
        if (!tempo.valid() || !value.valid()) { return false; }
        auto next = *this;
        const auto before = timing(tempo);
        if (timeBase == ClipTimeBase::beats) {
            // Unchanged fields keep their exact canonical values. A pure move
            // keeps its length and content speed in beats, like its bars.
            const bool moved = value.start != before.start;
            if (moved) { next.start = tempo.beats(value.start); }
            if (value.duration() != before.duration()) {
                next.duration = tempo.constant() ? value.duration() * (tempo.initialBpm() / 60) : tempo.beats(value.end()) - next.start;
            }
            if (value.offset != before.offset) { next.offset = value.offset * (contentBpm / 60); }
            if (value.rate != before.rate) {
                next.rate = value.rate * (contentBpm / tempo.averageBpm(next.start, next.end()));
            }
        } else {
            next.start = value.start;
            next.duration = value.duration();
            next.offset = value.offset;
            next.rate = value.rate;
        }
        if (!next.valid() || !next.timing(tempo).valid()) { return false; }
        start = next.start;
        duration = next.duration;
        offset = next.offset;
        rate = next.rate;
        return true;
    }
    bool anchorToBeats(const Tempo& tempo) {
        if (!tempo.valid() || !valid()) { return false; }
        if (timeBase == ClipTimeBase::beats) { return true; }
        const auto before = timing(tempo);
        if (!before.valid()) { return false; }
        auto next = *this;
        next.timeBase = ClipTimeBase::beats;
        next.start = tempo.beats(before.start);
        next.duration = tempo.beats(before.end()) - next.start;
        // Content keeps its seconds: author it at the placement's own tempo.
        next.contentBpm = tempo.averageBpm(next.start, next.end());
        next.offset = before.offset * (next.contentBpm / 60);
        next.fadeIn.length = tempo.beats(before.start + fadeIn.length) - next.start;
        next.fadeOut.length = tempo.beats(before.end()) - tempo.beats(std::max(0.0, before.end() - fadeOut.length));
        // Reciprocal conversion can expand a touching interval by one ULP.
        // Move only inward, and check the actual start + duration endpoint:
        // accepting an overlap tolerance would also permit real overlaps.
        next.nudgeStartPast(before.start, tempo);
        for (int step = 0; step < 4 && tempo.seconds(next.end()) > before.end(); ++step) {
            const auto inwardEnd = std::nextafter(next.end(), 0.0);
            next.duration = inwardEnd - next.start;
        }
        if (!next.valid() || !next.timing(tempo).valid()) { return false; }
        const auto resolved = next.timing(tempo);
        if (resolved.start < before.start || resolved.end() > before.end()) { return false; }
        *this = std::move(next);
        return true;
    }
    double end() const { return start + duration; }
    bool contains(double projectTime, const Tempo& tempo) const { const auto t = timing(tempo); return projectTime >= t.start && projectTime < t.end(); }
    double localTime(double projectTime, const Tempo& tempo) const { return timing(tempo).localTime(projectTime); }
    bool valid() const {
        for (const auto& [name, curve] : properties) {
            if (!curve.valid()) {
                return false;
            }
        }
        return (timeBase == ClipTimeBase::seconds || timeBase == ClipTimeBase::beats)
            && std::isfinite(contentBpm) && contentBpm >= 1 && contentBpm <= 1000
            && !(asset != 0 && composition != 0)
            && id != 0 && std::isfinite(start) && start >= 0.0 && std::isfinite(duration)
            && duration > 0.0 && std::isfinite(end()) && end() > start && std::isfinite(offset)
            && std::isfinite(fadeIn.length) && fadeIn.length >= 0 && std::isfinite(fadeOut.length) && fadeOut.length >= 0
            && std::isfinite(rate) && rate > 0.0;
    }

    // Model mutations run on the editor thread. The renderer receives prepared
    // snapshots, never these growing containers.
    bool trim(double newStart, double newEnd, const Tempo& tempo) {
        if (!tempo.valid()) { return false; }
        if (timeBase == ClipTimeBase::beats) { newStart = tempo.beats(newStart); newEnd = tempo.beats(newEnd); }
        if (!std::isfinite(newStart) || !std::isfinite(newEnd) || newStart < 0.0 || newEnd <= newStart) {
            return false;
        }
        const auto newOffset = offset + (newStart - start) * rate;
        if (!std::isfinite(newOffset)) {
            return false;
        }
        offset = newOffset;
        start = newStart;
        duration = newEnd - newStart;
        return true;
    }

    bool stretch(double newDuration, const Tempo& tempo) {
        if (!tempo.valid()) { return false; }
        if (timeBase == ClipTimeBase::beats) { newDuration = tempo.beats(tempo.seconds(start) + newDuration) - start; }
        if (!std::isfinite(newDuration) || newDuration <= 0.0) {
            return false;
        }
        const auto newRate = rate * duration / newDuration;
        if (!std::isfinite(newRate) || newRate <= 0.0 || !std::isfinite(start + newDuration)) {
            return false;
        }
        rate = newRate;
        duration = newDuration;
        return true;
    }

    // Both halves end exactly where the original boundaries were: neither can
    // round past the split point or the original end into a neighbour.
    std::optional<std::pair<Clip, Clip>> split(double projectTime, Id rightId, const Tempo& tempo) const {
        if (!tempo.valid()) { return std::nullopt; }
        if (timeBase == ClipTimeBase::beats) { projectTime = tempo.beats(projectTime); }
        if (!valid() || rightId == 0 || rightId == id || !std::isfinite(projectTime)
            || projectTime <= start || projectTime >= end()) {
            return std::nullopt;
        }
        auto left = *this;
        auto right = *this;
        left.duration = spanUntil(start, projectTime);
        right.id = rightId;
        right.offset = offset + (projectTime - start) * rate;
        right.start = projectTime;
        right.duration = spanUntil(projectTime, end());
        // Each half keeps the end it has.
        left.fadeOut = {};
        right.fadeIn = {};
        if (!(left.duration > 0) || !(right.duration > 0)) { return std::nullopt; }
        return std::make_pair(std::move(left), std::move(right));
    }
};

enum class TrackKind { visual, audio };

struct Track {
    Id id = 0;
    std::string name;
    std::vector<Clip> clips;
    std::vector<EffectInstance> effects;
    bool muted = false;
    bool solo = false;
    bool locked = false;
    Id group = 0;
    TrackKind kind = TrackKind::visual;
    // Timeline row height in pixels (0: the default). View state: saved with
    // the project, changed without undo and kept across undo/redo.
    int height = 0;
    static constexpr int minimumHeight = 22, maximumHeight = 240;
    // A requested row height kept within range; 0 stays the default.
    static int rowHeight(int height) { return height <= 0 ? 0 : std::clamp(height, minimumHeight, maximumHeight); }
    // Label colour index for the timeline (0: automatic, by clip kind).
    int label = 0;

    // Whether a clip fits without touching another. Ordinary placement is
    // non-destructive: rejection leaves existing clips intact.
    bool canPlace(const Clip& candidate, Id replacing, const Tempo& tempo) const {
        if (!candidate.valid() || !tempo.valid()) {
            return false;
        }
        const auto proposed = candidate.timing(tempo);
        if (!proposed.valid()) { return false; }
        for (const auto& clip : clips) {
            const auto existing = clip.timing(tempo);
            if (clip.id != replacing && (clip.id == candidate.id
                || (proposed.start < existing.end() && existing.start < proposed.end()))) {
                return false;
            }
        }
        return true;
    }

    // Whether every clip that overlaps another only blends with it: it starts
    // after the one before it and ends no sooner, and no three play at once.
    bool onlyBlends(const Tempo& tempo) const {
        std::vector<ClipTiming> timings;
        timings.reserve(clips.size());
        for (const auto& clip : clips) {
            timings.push_back(clip.timing(tempo));
            if (!clip.valid() || !timings.back().valid()) { return false; }
        }
        std::sort(timings.begin(), timings.end(), [](const auto& a, const auto& b) { return a.start < b.start; });
        for (std::size_t index = 1; index < timings.size(); ++index) {
            const auto& before = timings[index - 1];
            const auto& after = timings[index];
            if (after.start < before.end() && !(before.start < after.start && before.end() <= after.end())) { return false; }
            if (index > 1 && after.start < timings[index - 2].end()) { return false; }
        }
        return true;
    }

    // The clips that overlap, each with the one it blends into, when the
    // track only blends: in the order they play.
    struct Overlap {
        Id from, to;
        double start, end;
    };
    std::vector<Overlap> overlaps(const Tempo& tempo) const {
        std::vector<std::pair<ClipTiming, Id>> timings;
        timings.reserve(clips.size());
        for (const auto& clip : clips) { timings.emplace_back(clip.timing(tempo), clip.id); }
        std::sort(timings.begin(), timings.end(), [](const auto& a, const auto& b) { return a.first.start < b.first.start; });
        std::vector<Overlap> found;
        for (std::size_t index = 1; index < timings.size(); ++index) {
            const auto& [before, from] = timings[index - 1];
            const auto& [after, to] = timings[index];
            if (before.end() - after.start > shortestBlend) { found.push_back({from, to, after.start, before.end()}); }
        }
        return found;
    }
    // Where each clip comes in out of nothing or goes to nothing, in seconds:
    // where it doesn't blend instead, and no longer than there is room for.
    struct Fade {
        Id clip = 0;
        bool in = false;
        double start = 0, end = 0;
        ClipBlend how;
    };
    std::vector<Fade> fades(const Tempo& tempo) const {
        std::vector<Fade> found;
        if (std::none_of(clips.begin(), clips.end(), [](const Clip& clip) { return clip.fadeIn.length > 0 || clip.fadeOut.length > 0; })) { return found; }
        const auto blends = overlaps(tempo);
        for (const auto& clip : clips) {
            if (!(clip.fadeIn.length > 0 || clip.fadeOut.length > 0)) { continue; }
            const auto timing = clip.timing(tempo);
            auto from = timing.start, to = timing.end();
            auto comes = clip.fadeIn.length, goes = clip.fadeOut.length;
            if (clip.timeBase == ClipTimeBase::beats) {
                comes = tempo.seconds(clip.start + comes) - timing.start;
                goes = timing.end() - tempo.seconds(std::max(0.0, clip.end() - goes));
            }
            for (const auto& blend : blends) {
                if (blend.to == clip.id) { from = blend.end; comes = 0; }
                if (blend.from == clip.id) { to = blend.start; goes = 0; }
            }
            const auto room = std::max(0.0, to - from);
            const auto fits = comes + goes > room ? room / (comes + goes) : 1.0;
            if (comes * fits > shortestBlend) { found.push_back({clip.id, true, from, from + comes * fits, clip.fadeIn.how}); }
            if (goes * fits > shortestBlend) { found.push_back({clip.id, false, to - goes * fits, to, clip.fadeOut.how}); }
        }
        return found;
    }
    // Less than this is arithmetic, not a blend.
    static constexpr double shortestBlend = 1.0e-3;

    // Whether a clip not on the track fits where it would at most blend with
    // the clips either side: any of them, or only those listed in `with`.
    bool canBlend(const Clip& candidate, const Tempo& tempo, const std::vector<Id>* with = nullptr) const {
        if (canPlace(candidate, 0, tempo)) { return true; }
        const auto refused = [&](const Clip& clip) {
            if (clip.id == candidate.id) { return true; }
            if (with == nullptr || std::find(with->begin(), with->end(), clip.id) != with->end()) { return false; }
            const auto proposed = candidate.timing(tempo), existing = clip.timing(tempo);
            return proposed.start < existing.end() && existing.start < proposed.end();
        };
        if (!candidate.valid() || !tempo.valid() || std::any_of(clips.begin(), clips.end(), refused)) { return false; }
        Track blended;
        blended.clips = clips;
        blended.clips.push_back(candidate);
        return blended.onlyBlends(tempo);
    }

    // Whether one of its clips can be as `changed` is, blending with the others.
    bool canChange(const Clip& changed, const Tempo& tempo) const {
        auto edited = *this;
        std::erase_if(edited.clips, [&changed](const Clip& clip) { return clip.id == changed.id; });
        return edited.canBlend(changed, tempo);
    }

    bool insert(Clip clip, const Tempo& tempo) {
        if (!canPlace(clip, 0, tempo)) { return false; }
        place(std::move(clip), tempo);
        return true;
    }
    // As insert, but it may overlap the clips either side of it, to blend.
    bool insertBlending(Clip clip, const Tempo& tempo, const std::vector<Id>* with = nullptr) {
        if (!canBlend(clip, tempo, with)) { return false; }
        place(std::move(clip), tempo);
        return true;
    }
    void place(Clip clip, const Tempo& tempo) {
        const auto position = std::lower_bound(clips.begin(), clips.end(), clip.timing(tempo).start,
            [&tempo](const Clip& existing, double time) { return existing.timing(tempo).start < time; });
        clips.insert(position, std::move(clip));
    }

    // Puts the clips in start order at `tempo`. Returns where the last ends,
    // or nothing when a clip is invalid or two overlap other than to blend.
    std::optional<double> sortClips(const Tempo& tempo) {
        std::sort(clips.begin(), clips.end(), [&tempo](const auto& left, const auto& right) { return left.timing(tempo).start < right.timing(tempo).start; });
        double end = 0;
        for (const auto& clip : clips) {
            const auto timing = clip.timing(tempo);
            if (!clip.valid() || !timing.valid()) { return std::nullopt; }
            end = std::max(end, timing.end());
        }
        return onlyBlends(tempo) ? std::optional(end) : std::nullopt;
    }

    // The clip at a time; where two blend, the first.
    const Clip* at(double projectTime, const Tempo& tempo) const {
        // Tempo can change the ordering of mixed beat/seconds clips.
        for (const auto& clip : clips) {
            if (clip.contains(projectTime, tempo)) { return &clip; }
        }
        return nullptr;
    }
};

// Editor-thread operation: trim one clip and ripple only clips after its
// original end. All displacement is resolved project seconds, so musical and
// time-anchored clips retain their own authoring domains and source clocks.
inline bool rippleTrim(Track& track, Id clipId, bool leadingEdge, double deltaSeconds, const Tempo& tempo) {
    if (track.locked || clipId == 0 || !std::isfinite(deltaSeconds) || !tempo.valid()) {
        return false;
    }
    auto candidate = track;
    std::vector<Id> identities;
    identities.reserve(candidate.clips.size());
    for (const auto& clip : candidate.clips) { identities.push_back(clip.id); }
    std::sort(identities.begin(), identities.end());
    if (std::adjacent_find(identities.begin(), identities.end()) != identities.end() || !candidate.sortClips(tempo).has_value()) {
        return false;
    }
    const auto found = std::find_if(candidate.clips.begin(), candidate.clips.end(), [clipId](const auto& clip) { return clip.id == clipId; });
    if (found == candidate.clips.end()) {
        return false;
    }
    const auto selected = static_cast<std::size_t>(found - candidate.clips.begin());
    // Clips that blend go on blending, for as long.
    const auto blends = candidate.overlaps(tempo);
    const auto blending = [&blends](Id to) { return std::any_of(blends.begin(), blends.end(), [to](const auto& blend) { return blend.to == to; }); };
    const auto original = found->timing(tempo);
    auto edited = original;
    if (leadingEdge) {
        edited.setDuration(original.duration() - deltaSeconds);
        edited.offset = original.offset + deltaSeconds * original.rate;
    } else {
        edited.setDuration(original.duration() + deltaSeconds);
    }
    if (!edited.valid() || !candidate.clips[selected].setTiming(edited, tempo)) {
        return false;
    }
    const auto displacement = leadingEdge ? -deltaSeconds : deltaSeconds;
    for (std::size_t index = selected + 1; index < candidate.clips.size(); ++index) {
        auto timing = candidate.clips[index].timing(tempo);
        timing.moveTo(timing.start + displacement);
        if (!timing.valid() || !candidate.clips[index].setTiming(timing, tempo)) {
            return false;
        }
    }
    for (std::size_t index = 1; index < candidate.clips.size(); ++index) {
        auto& clip = candidate.clips[index];
        const auto previous = candidate.clips[index - 1].timing(tempo);
        auto timing = clip.timing(tempo);
        if (timing.start >= previous.end() || blending(clip.id)) {
            continue;
        }
        if (previous.end() - timing.start > timeTolerance(timing.start, previous.end(), displacement)) {
            return false;
        }
        timing.moveTo(previous.end());
        if (!clip.setTiming(timing, tempo)) {
            return false;
        }
        clip.nudgeStartPast(previous.end(), tempo);
        if (!clip.valid() || clip.timing(tempo).start < previous.end()) {
            return false;
        }
    }
    if (!candidate.onlyBlends(tempo)) { return false; }
    track = std::move(candidate);
    return true;
}

// Editor-thread operation: apply a shared project-time displacement atomically.
// Track displacement is in model rows; callers with collapsed groups translate
// their visible-row gesture before invoking this operation.
inline bool moveClips(SharedList<Track>& tracks, const std::vector<Id>& ids, double seconds, int trackDelta, const Tempo& tempo) {
    if (ids.empty() || !std::isfinite(seconds) || !tempo.valid()) { return false; }
    auto unique = ids;
    std::sort(unique.begin(), unique.end());
    if (unique.front() == 0 || std::adjacent_find(unique.begin(), unique.end()) != unique.end()) { return false; }
    struct Placement { std::size_t row; Clip clip; };
    std::vector<Placement> moving;
    moving.reserve(ids.size());
    for (std::size_t row = 0; row < tracks.size(); ++row) {
        for (const auto& clip : tracks[row].clips) {
            if (!std::binary_search(unique.begin(), unique.end(), clip.id)) { continue; }
            const auto destination = static_cast<std::int64_t>(row) + trackDelta;
            if (tracks[row].locked || destination < 0 || destination >= static_cast<std::int64_t>(tracks.size())) { return false; }
            const auto target = static_cast<std::size_t>(destination);
            if (tracks[target].locked || tracks[target].kind != tracks[row].kind) { return false; }
            auto candidate = clip;
            auto timing = candidate.timing(tempo);
            timing.moveTo(timing.start + seconds);
            if (!candidate.setTiming(timing, tempo)) { return false; }
            moving.push_back({target, std::move(candidate)});
        }
    }
    if (moving.size() != ids.size()) { return false; }
    const auto moved = [&](const Clip& clip) { return std::binary_search(unique.begin(), unique.end(), clip.id); };
    auto updated = tracks;
    for (std::size_t row = 0; row < updated.size(); ++row) {
        if (std::any_of(updated[row].clips.begin(), updated[row].clips.end(), moved)) { std::erase_if(updated.change(row).clips, moved); }
    }
    for (auto& placement : moving) {
        if (!updated.change(placement.row).insertBlending(std::move(placement.clip), tempo)) { return false; }
    }
    tracks = std::move(updated);
    return true;
}

}
