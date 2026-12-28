#include "TimelineView.h"
#include "BlendCurve.h"

// Clips that come out of nothing at their start, or go to nothing at their
// end: the dots in a clip's top corners that make one, and its curve once it
// has one, drawn, chosen and made longer.
namespace curve = motion::ui::curve;

// Too narrow for a dot at either end and room between them.
static constexpr int narrowestWithDots = 40;

// A live sound is never played, so there's nothing of it to fade.
static bool fades(const motion::Project& project, const motion::Track& track, const motion::Clip& clip) { return track.kind != motion::TrackKind::audio || !motion::drawsLive(project, clip.id); }

// Whether that end of a clip is free, and the other leaves some of it over.
bool MotionTimelineView::hasRoom(const BlendEnds& ends, juce::Rectangle<int> bounds, bool in) {
    if (in) { return !ends.in.has_value() && (!ends.out.has_value() || ends.out->getX() > static_cast<float>(bounds.getX()) + 4); }
    return !ends.out.has_value() && (!ends.in.has_value() || ends.in->getRight() < static_cast<float>(bounds.getRight()) - 4);
}

juce::Rectangle<int> MotionTimelineView::fadeBounds(const motion::Track::Fade& fade, int row) const {
    const auto left = timeX(fade.start);
    return {left, trackY(row), std::max(2, timeX(fade.end) - left), trackHeight(row)};
}

std::optional<MotionTimelineView::FadeSpot> MotionTimelineView::fadeOf(FadeRef ref) const {
    const auto& project = processor.document.project();
    for (int row = 0; ref.clip != 0 && row < static_cast<int>(project.tracks.size()); ++row) {
        const auto& track = project.tracks[static_cast<std::size_t>(row)];
        if (!motion::holdsClip(track, ref.clip)) { continue; }
        for (const auto& fade : track.fades(project.tempo())) {
            if (fade.clip == ref.clip && fade.in == ref.in) { return FadeSpot {fade, row, fadeBounds(fade, row), false}; }
        }
    }
    return std::nullopt;
}

std::optional<motion::Track::Fade> MotionTimelineView::selectedFade() const {
    const auto found = fadeOf(chosenFade);
    return found.has_value() ? std::optional(found->fade) : std::nullopt;
}

std::optional<MotionTimelineView::FadeSpot> MotionTimelineView::fadeAt(juce::Point<int> position) const {
    if (tool != Tool::move || position.x < namesWidth || position.y < rulerHeight) { return std::nullopt; }
    const auto row = trackAtY(position.y);
    const auto& project = processor.document.project();
    if (row < 0 || row >= static_cast<int>(project.tracks.size())) { return std::nullopt; }
    const auto& track = project.tracks[static_cast<std::size_t>(row)];
    // How far down from its top a corner's dot, or a curve's higher end, is held.
    const auto held = position.y < trackY(row) + 3 + std::min(9, trackHeight(row) / 3);
    const auto fades = track.fades(project.tempo());
    for (const auto& fade : fades) {
        const auto bounds = fadeBounds(fade, row);
        if (held && std::abs(position.x - (fade.in ? bounds.getRight() : bounds.getX())) <= 7) { return FadeSpot {fade, row, bounds, true}; }
        if (bounds.contains(position) && curve::isOn(curve::through(curve::drawnIn(bounds), fade.in), position)) { return FadeSpot {fade, row, bounds, false}; }
    }
    if (!held || track.locked) { return std::nullopt; }
    for (const auto& clip : track.clips) {
        const auto bounds = clipBounds(clip, row);
        if (bounds.getWidth() < narrowestWithDots || !bounds.contains(position) || !::fades(project, track, clip)) { continue; }
        const auto in = position.x < bounds.getX() + 8;
        if (!in && position.x < bounds.getRight() - 8) { continue; }
        const auto ends = blendEnds(clip.id, row, track.overlaps(project.tempo()), fades);
        if (!hasRoom(ends, bounds, in)) { continue; }
        const auto timing = clip.timing(project.tempo());
        const auto at = in ? timing.start : timing.end();
        return FadeSpot {{clip.id, in, at, at, (in ? clip.fadeIn : clip.fadeOut).how}, row, bounds.withX(in ? bounds.getX() : bounds.getRight()).withWidth(0), true};
    }
    return std::nullopt;
}

bool MotionTimelineView::hoverFade(const juce::MouseEvent& event) {
    const auto spot = fadeAt(event.getPosition());
    // A corner's dot shows with its clip under the pointer.
    const auto made = spot.has_value() && spot->fade.end > spot->fade.start;
    const auto over = made ? FadeRef {spot->fade.clip, spot->fade.in} : FadeRef {};
    if (over != hoveredFade) {
        for (const auto& ref : {hoveredFade, over}) {
            const auto changed = fadeOf(ref);
            if (changed.has_value()) { repaint(changed->bounds.expanded(4, 0)); }
        }
        hoveredFade = over;
    }
    if (!spot.has_value()) { return false; }
    const auto& project = processor.document.project();
    const auto* clip = motion::findClip(project, spot->fade.clip);
    if (clip == nullptr) { return false; }
    setHover(made ? 0 : clip->id, 0, event.x);
    const auto locked = project.tracks[static_cast<std::size_t>(spot->row)].locked;
    setMouseCursor(spot->handle && !locked ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::PointingHandCursor);
    if (made) {
        setTooltip(juce::String(clip->name) + (spot->fade.in ? " comes in over " : " goes out over ") + project.timeGrid().durationLabel(spot->fade.start, spot->fade.end) + "\nClick to change how. Drag its top end to change how long");
    } else {
        setTooltip(spot->fade.in ? "Drag right to bring it in out of nothing" : "Drag left to take it out to nothing");
    }
    return true;
}

void MotionTimelineView::fadeDown(const FadeSpot& spot, const juce::MouseEvent& event) {
    const FadeRef ref {spot.fade.clip, spot.fade.in};
    if (spot.fade.end > spot.fade.start) { selectFade(ref); } else { selectClip(ref.clip); }
    if (!spot.handle || processor.document.project().tracks[static_cast<std::size_t>(spot.row)].locked) { return; }
    edit.begin();
    gesture = FadeDrag {ref, spot.fade.start, spot.fade.end, spot.fade.how, event.x};
}

void MotionTimelineView::fadeDragged(const juce::MouseEvent& event) {
    if (edit.stale()) { gesture = {}; edit.reset(); repaint(); return; }
    const auto drag = std::get<FadeDrag>(gesture);
    const auto& before = edit.start();
    const auto from = drag.ref.in ? drag.end : drag.start;
    auto to = from;
    if (event.x != drag.downX) { to = snapEdge(from + (event.x - drag.downX) / pixelsPerSecond, event.mods, before, {drag.ref.clip}); } else { snapGuide.reset(); }
    auto updated = before;
    const auto seconds = drag.ref.in ? to - drag.start : drag.end - to;
    if (motion::Document::fadeClip(updated, drag.ref.clip, drag.ref.in, seconds, drag.how).failed()) { return; }
    edit.show(std::move(updated), to != from);
    // Chosen once there is something to choose.
    if (selectedFade().has_value() != (fadeOf(drag.ref).has_value())) { selectFade(drag.ref); }
    repaint();
}

void MotionTimelineView::selectFade(FadeRef ref) {
    selectClip(0);
    chosenFade = ref;
    if (onBlendSelected) { onBlendSelected(); }
    repaint();
}

bool MotionTimelineView::removeSelectedFade() {
    const auto fade = selectedFade();
    if (!fade.has_value()) { return false; }
    selectClip(fade->clip);
    report(processor.document.setClipFade(fade->clip, fade->in, 0, fade->how));
    return true;
}

bool MotionTimelineView::canFadeSelection(bool in) const {
    const auto& project = processor.document.project();
    return std::any_of(project.tracks.begin(), project.tracks.end(), [&](const auto& track) {
        if (track.locked || std::none_of(track.clips.begin(), track.clips.end(), [this](const auto& clip) { return selectedClips.contains(clip.id); })) { return false; }
        const auto overlaps = track.overlaps(project.tempo());
        const auto fades = track.fades(project.tempo());
        return std::any_of(track.clips.begin(), track.clips.end(), [&](const auto& clip) {
            const auto ends = blendEnds(clip.id, 0, overlaps, fades);
            return selectedClips.contains(clip.id) && ::fades(project, track, clip) && !(in ? ends.in : ends.out).has_value();
        });
    });
}

void MotionTimelineView::fadeSelection(bool in) {
    cancelClipGesture();
    auto candidate = processor.document.project();
    std::vector<motion::Id> made;
    juce::Result failed = juce::Result::ok();
    for (const auto id : selectedClips) {
        const auto* clip = motion::findClip(candidate, id);
        if (clip == nullptr || (in ? clip->fadeIn : clip->fadeOut).length > 0) { continue; }
        const auto timing = clip->timing(candidate.tempo());
        // Leaving room for the other end's.
        const auto seconds = std::min(curve::usualSeconds(candidate, in ? timing.start : timing.end()), timing.duration()) / 2;
        const auto result = motion::Document::fadeClip(candidate, id, in, seconds, motion::ClipFade {}.how);
        if (result.failed()) { failed = result; continue; }
        const auto* faded = motion::findClip(candidate, id);
        if ((in ? faded->fadeIn : faded->fadeOut).length > 0) { made.push_back(id); } else { failed = juce::Result::fail("There's no room: its other end takes all of it."); }
    }
    if (made.empty()) { report(failed); return; }
    processor.document.edit(in ? "Fade in" : "Fade out", [&candidate](motion::Project& project) { project = candidate; });
    if (made.size() == 1) { selectFade({made.front(), in}); }
}

void MotionTimelineView::showFadeMenu(FadeRef ref) {
    const auto spot = fadeOf(ref);
    if (!spot.has_value()) { return; }
    auto menu = blendKindMenu(processor.document.project().tracks[static_cast<std::size_t>(spot->row)], spot->fade.how.kind, ref.in ? "Remove fade in" : "Remove fade out");
    motion::ui::showDocumentMenu(menu, *this, processor.document, juce::PopupMenu::Options().withTargetComponent(this).withMousePosition(), [this, ref, fade = spot->fade](int result) mutable {
        if (result == 9) { removeSelectedFade(); return; }
        fade.how.kind = static_cast<motion::BlendKind>(result - 1);
        report(processor.document.setClipFade(ref.clip, ref.in, fade.end - fade.start, fade.how));
    });
}

// A clip's whole length is still outlined where not all of it is there yet, or
// any more.
void MotionTimelineView::paintFadeGhost(juce::Graphics& g, juce::Rectangle<float> bounds, const BlendEnds& ends, juce::Colour base, float opacity) const {
    juce::Graphics::ScopedSaveState state(g);
    juce::RectangleList<int> area;
    if (ends.comes) { area.add(ends.in->getSmallestIntegerContainer()); }
    if (ends.goes) { area.add(ends.out->getSmallestIntegerContainer()); }
    g.reduceClipRegion(area);
    g.setColour(base.withAlpha(.2f * opacity));
    g.fillRoundedRectangle(bounds, motion::style::radiusControl);
    g.setColour(base.brighter(.6f).withAlpha(.16f * opacity));
    g.drawRoundedRectangle(bounds.reduced(.5f), motion::style::radiusControl, 1.0f);
}

void MotionTimelineView::paintFade(juce::Graphics& g, const motion::Track::Fade& fade, int row, float opacity) const {
    const auto bounds = curve::drawnIn(fadeBounds(fade, row));
    if (bounds.getWidth() < 1) { return; }
    const FadeRef ref {fade.clip, fade.in};
    curve::paint(g, bounds, fade.in, chosenFade == ref, hoveredFade == ref, opacity);
    const auto audio = processor.document.project().tracks[static_cast<std::size_t>(row)].kind == motion::TrackKind::audio;
    curve::paintKind(g, bounds, fade.in, motion::blendKindLabels[static_cast<std::size_t>(audio ? motion::BlendKind::fade : fade.how.kind)], opacity);
}

// The clip under the pointer has a dot in each top corner it could come in, or
// go out, by.
void MotionTimelineView::paintFadeDots(juce::Graphics& g, const motion::Clip& clip, const motion::Track& track, int row, const BlendEnds& ends) const {
    if (tool != Tool::move || track.locked || clip.id != hoveredClip || dragging() || clipBounds(clip, row).getWidth() < narrowestWithDots || !::fades(processor.document.project(), track, clip)) { return; }
    const auto bounds = curve::drawnIn(clipBounds(clip, row)).reduced(1.5f);
    g.setColour(juce::Colours::white);
    if (hasRoom(ends, clipBounds(clip, row), true)) { curve::paintHandle(g, bounds.getTopLeft()); }
    if (hasRoom(ends, clipBounds(clip, row), false)) { curve::paintHandle(g, bounds.getTopRight()); }
}
