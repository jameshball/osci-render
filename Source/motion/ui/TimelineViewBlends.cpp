#include "TimelineView.h"
#include "../render/ClipBlends.h"

// Clips that overlap to turn one into the other, and the joins where they could:
// drawn, chosen, resized and made.

juce::Rectangle<int> MotionTimelineView::blendBounds(const motion::Track::Overlap& overlap, int row) const {
    const auto left = timeX(overlap.start);
    return {left, trackY(row), std::max(2, timeX(overlap.end) - left), trackHeight(row)};
}

std::optional<MotionTimelineView::BlendSpot> MotionTimelineView::blendAt(juce::Point<int> position) const {
    if (position.x < namesWidth || position.y < rulerHeight) { return std::nullopt; }
    const auto row = trackAtY(position.y);
    const auto& project = processor.document.project();
    if (row < 0 || row >= static_cast<int>(project.tracks.size())) { return std::nullopt; }
    for (const auto& overlap : project.tracks[static_cast<std::size_t>(row)].overlaps(project.tempo())) {
        const auto bounds = blendBounds(overlap, row);
        if (bounds.contains(position)) { return BlendSpot {overlap, row, bounds}; }
    }
    return std::nullopt;
}

std::optional<MotionTimelineView::BlendSpot> MotionTimelineView::blendInto(motion::Id clip) const {
    if (clip == 0) { return std::nullopt; }
    const auto& project = processor.document.project();
    for (int row = 0; row < static_cast<int>(project.tracks.size()); ++row) {
        const auto& track = project.tracks[static_cast<std::size_t>(row)];
        if (track.clips.size() < 2 || !motion::holdsClip(track, clip)) { continue; }
        for (const auto& overlap : track.overlaps(project.tempo())) {
            if (overlap.to == clip) { return BlendSpot {overlap, row, blendBounds(overlap, row)}; }
        }
    }
    return std::nullopt;
}

std::optional<motion::Track::Overlap> MotionTimelineView::selectedBlend() const {
    const auto found = blendInto(chosenBlend);
    return found.has_value() ? std::optional(found->overlap) : std::nullopt;
}

juce::String MotionTimelineView::blendName(const motion::Track::Overlap& overlap) const {
    const auto& project = processor.document.project();
    const auto* from = motion::findClip(project, overlap.from);
    const auto* to = motion::findClip(project, overlap.to);
    return from != nullptr && to != nullptr ? juce::String(from->name) + " into " + juce::String(to->name) : juce::String();
}

int MotionTimelineView::blendEdgeAt(const BlendSpot& blend, int x) {
    // A narrow one keeps a middle to click.
    const auto reach = std::min(8, blend.bounds.getWidth() / 3);
    return x < blend.bounds.getX() + reach ? -1 : x >= blend.bounds.getRight() - reach ? 1 : 0;
}

// Its edges are the clips' own: its start is where the second begins, its end
// where the first stops. Anywhere else chooses it.
void MotionTimelineView::blendDown(const BlendSpot& blend, const juce::MouseEvent& event) {
    const auto edge = blendEdgeAt(blend, event.x);
    const auto locked = processor.document.project().tracks[static_cast<std::size_t>(blend.row)].locked;
    const auto chosen = blend.overlap.to;
    selectBlend(chosen);
    if (edge == 0 || locked) { return; }
    const auto* clip = motion::findClip(processor.document.project(), edge < 0 ? blend.overlap.to : blend.overlap.from);
    if (clip == nullptr) { return; }
    ClipDrag drag;
    drag.original = *clip;
    drag.originalRow = blend.row;
    drag.downX = event.x;
    drag.mode = edge < 0 ? Mode::left : Mode::right;
    edit.begin();
    gesture = std::move(drag);
}

void MotionTimelineView::selectBlend(motion::Id clip) {
    selectClip(0);
    chosenBlend = clip;
    if (onBlendSelected) { onBlendSelected(); }
    repaint();
}

void MotionTimelineView::showBlendMenu(motion::Id clip) {
    const auto& project = processor.document.project();
    const auto* found = motion::findClip(project, clip);
    const auto* track = motion::findClipTrack(project, clip);
    if (found == nullptr || track == nullptr) { return; }
    juce::PopupMenu menu;
    if (track->kind == motion::TrackKind::visual) {
        for (std::size_t index = 0; index < motion::blendKindLabels.size(); ++index) { menu.addItem(static_cast<int>(index) + 1, motion::blendKindLabels[index], !track->locked, index == static_cast<std::size_t>(found->blend.kind)); }
        menu.addSeparator();
    }
    menu.addItem(motion::style::menuItem("Remove blend", 9, "Delete").setEnabled(!track->locked));
    motion::ui::showDocumentMenu(menu, *this, processor.document, juce::PopupMenu::Options().withTargetComponent(this).withMousePosition(), [this, clip, blend = found->blend](int result) mutable {
        if (result == 9) {
            selectClip(0);
            report(processor.document.removeBlend(clip));
            return;
        }
        blend.kind = static_cast<motion::BlendKind>(result - 1);
        report(processor.document.setClipBlend(clip, blend));
    });
}

// How far through a blend is, falling over `area` from the first to the second.
static juce::Path easeCurve(juce::Rectangle<float> area, int steps) {
    juce::Path curve;
    for (int step = 0; step <= steps; ++step) {
        const auto along = static_cast<float>(step) / static_cast<float>(steps);
        const juce::Point<float> at(area.getX() + area.getWidth() * along, area.getY() + area.getHeight() * static_cast<float>(motion::easeBlend(along)));
        if (step == 0) { curve.startNewSubPath(at); } else { curve.lineTo(at); }
    }
    return curve;
}

// Over both clips, lighter: how far through it is, falling from the first to
// the second, and how they blend.
void MotionTimelineView::paintBlend(juce::Graphics& g, const BlendSpot& blend, juce::Colour base, float opacity) const {
    const auto bounds = blend.bounds.toFloat().reduced(1, 3);
    const auto& project = processor.document.project();
    const auto* into = motion::findClip(project, blend.overlap.to);
    const auto& track = project.tracks[static_cast<std::size_t>(blend.row)];
    if (into == nullptr || bounds.getWidth() < 1) { return; }
    const auto chosen = chosenBlend == blend.overlap.to;
    const auto hovered = hoveredBlend == blend.overlap.to && !chosen;
    // The clip's own colour, lit up: lighter alone would wash it grey.
    const auto lit = base.withMultipliedBrightness(hovered ? 1.45f : 1.32f);
    g.setColour(lit.withAlpha(opacity));
    g.fillRoundedRectangle(bounds, motion::style::radiusControl);
    const auto audio = track.kind == motion::TrackKind::audio;
    const juce::String name = motion::blendKindLabels[static_cast<std::size_t>(audio ? motion::BlendKind::fade : into->blend.kind)];
    const auto named = bounds.getWidth() > juce::TextLayout::getStringWidth(motion::style::caption(), name) + 14.0f && bounds.getHeight() >= 22.0f;
    if (bounds.getWidth() >= 6) {
        const auto top = bounds.getY() + (named ? 15.0f : 4.0f), foot = bounds.getBottom() - 4.0f;
        const auto left = bounds.getX() + 2, right = bounds.getRight() - 2;
        const auto curve = easeCurve(juce::Rectangle<float>::leftTopRightBottom(left, top, right, foot), 24);
        auto under = curve;
        under.lineTo(right, bounds.getBottom() - 2);
        under.lineTo(left, bounds.getBottom() - 2);
        under.closeSubPath();
        g.setColour(juce::Colours::white.withAlpha(.10f * opacity));
        g.fillPath(under);
        g.setColour(juce::Colours::white.withAlpha(.6f * opacity));
        g.strokePath(curve, juce::PathStrokeType(1.2f));
    }
    if (named) {
        g.setFont(motion::style::caption());
        g.setColour(juce::Colours::white.withAlpha(.88f * std::max(opacity, .6f)));
        g.drawText(name, bounds.withTrimmedLeft(7).withHeight(16), juce::Justification::centredLeft, false);
    }
    g.setColour(chosen ? motion::style::accent().withAlpha(opacity) : lit.brighter(.55f).withAlpha(opacity * (hovered ? 1.0f : .8f)));
    g.drawRoundedRectangle(bounds.reduced(chosen ? .75f : .5f), motion::style::radiusControl, chosen ? 1.5f : 1.0f);
}

std::optional<MotionTimelineView::Join> MotionTimelineView::joinAt(juce::Point<int> position) const {
    if (tool != Tool::move || position.x < namesWidth || position.y < rulerHeight || dragging()) { return std::nullopt; }
    const auto row = trackAtY(position.y);
    const auto& project = processor.document.project();
    if (row < 0 || row >= static_cast<int>(project.tracks.size())) { return std::nullopt; }
    const auto& track = project.tracks[static_cast<std::size_t>(row)];
    if (track.locked) { return std::nullopt; }
    for (std::size_t index = 1; index < track.clips.size(); ++index) {
        const auto before = track.clips[index - 1].timing(project.tempo()), after = track.clips[index].timing(project.tempo());
        const auto x = timeX(after.start);
        if (std::abs(position.x - x) > 14 || std::abs(after.start - before.end()) > motion::Track::shortestBlend) { continue; }
        // Clips too short to see one on, or already blending, have none.
        if (std::min(before.duration(), after.duration()) * pixelsPerSecond < 24) { continue; }
        return Join {track.clips[index - 1].id, track.clips[index].id, row};
    }
    return std::nullopt;
}

juce::Rectangle<int> MotionTimelineView::joinButton(const Join& join) const {
    // Over the clips' top edges, off the ends a trim grabs. Where they meet
    // now: the view can scroll or zoom under a pointer at rest.
    const auto* after = motion::findClip(processor.document.project(), join.to);
    if (after == nullptr) { return {}; }
    return {timeX(after->timing(processor.document.project().tempo()).start) - 9, std::max(rulerHeight + 1, trackY(join.row) - 5), 18, 16};
}

void MotionTimelineView::hoverJoin(std::optional<Join> join) {
    if (join == restingJoin) { return; }
    if (joinShown && restingJoin.has_value()) { repaint(joinButton(*restingJoin).expanded(2)); }
    joinShown = false;
    restingJoin = join;
    if (join.has_value()) { joinRest.startTimer(joinRestMilliseconds); } else { joinRest.stopTimer(); }
}

void MotionTimelineView::paintJoin(juce::Graphics& g) const {
    if (!joinShown || !restingJoin.has_value()) { return; }
    const auto bounds = joinButton(*restingJoin).toFloat();
    g.setColour(osci::Colours::veryDark().withAlpha(.6f));
    g.fillRoundedRectangle(bounds.expanded(1), motion::style::radiusControl + 1);
    g.setColour(osci::Colours::text());
    g.fillRoundedRectangle(bounds, motion::style::radiusControl);
    g.setColour(osci::Colours::veryDark());
    g.strokePath(easeCurve(bounds.reduced(4.0f, 4.5f), 12), juce::PathStrokeType(1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

// About two beats, or a second in a project that isn't in time.
static double blendSeconds(const motion::Project& project, double at) {
    if (project.timeDisplay != motion::TimeDisplay::beats) { return 1.0; }
    const auto tempo = project.tempo();
    const auto beat = tempo.beats(at);
    return tempo.seconds(beat + 1) - tempo.seconds(std::max(0.0, beat - 1));
}

void MotionTimelineView::blendJoin(const Join& join) {
    const auto pair = join;
    hoverJoin(std::nullopt);
    const auto* second = motion::findClip(processor.document.project(), pair.to);
    if (second == nullptr) { return; }
    std::vector<motion::Id> made;
    const auto start = second->timing(processor.document.project().tempo()).start;
    if (report(processor.document.blendClips({pair.from, pair.to}, blendSeconds(processor.document.project(), start), made)) && !made.empty()) { selectBlend(made.front()); }
}

bool MotionTimelineView::canBlendSelection() const {
    const auto& project = processor.document.project();
    const auto tempo = project.tempo();
    for (const auto& track : project.tracks) {
        for (std::size_t index = 1; index < track.clips.size(); ++index) {
            const auto& before = track.clips[index - 1];
            const auto& after = track.clips[index];
            if (selectedClips.contains(before.id) && selectedClips.contains(after.id) && std::abs(after.timing(tempo).start - before.timing(tempo).end()) <= motion::Track::shortestBlend) { return true; }
        }
    }
    return false;
}

void MotionTimelineView::blendSelection() {
    cancelClipGesture();
    const std::vector<motion::Id> clips(selectedClips.begin(), selectedClips.end());
    std::vector<motion::Id> made;
    const auto* first = clips.empty() ? nullptr : motion::findClip(processor.document.project(), clips.front());
    const auto& project = processor.document.project();
    const auto seconds = blendSeconds(project, first != nullptr ? first->timing(project.tempo()).start : 0.0);
    if (report(processor.document.blendClips(clips, seconds, made)) && made.size() == 1) { selectBlend(made.front()); }
}
