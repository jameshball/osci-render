#include "TimelineView.h"
#include "BlendCurve.h"

// Clips that overlap to turn one into the other, and the joins where they could:
// drawn, chosen, resized and made.
namespace curve = motion::ui::curve;

juce::Rectangle<int> MotionTimelineView::blendBounds(const motion::Track::Overlap& overlap, int row) const {
    const auto left = timeX(overlap.start);
    return {left, trackY(row), std::max(2, timeX(overlap.end) - left), trackHeight(row)};
}

std::optional<MotionTimelineView::BlendSpot> MotionTimelineView::blendAt(juce::Point<int> position) const {
    auto blend = overlapAt(position);
    if (!blend.has_value()) { return std::nullopt; }
    if (blendEdgeAt(*blend, position) != 0) { return blend; }
    return curve::isOn(curve::through(curve::drawnIn(blend->bounds)), position) ? blend : std::nullopt;
}

bool MotionTimelineView::underCurve(const BlendSpot& blend, juce::Point<int> position) {
    const auto area = curve::drawnIn(blend.bounds);
    return static_cast<float>(position.y) >= area.getBottom() - curve::filledAt(area, true, static_cast<float>(position.x));
}

std::optional<MotionTimelineView::BlendSpot> MotionTimelineView::overlapAt(juce::Point<int> position) const {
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

int MotionTimelineView::blendEdgeAt(const BlendSpot& blend, juce::Point<int> position) {
    // A narrow one keeps a middle to click.
    const auto reach = std::min(8, blend.bounds.getWidth() / 3);
    // Beside the other half of either end is a clip.
    const auto low = position.y >= blend.bounds.getCentreY();
    if (low && position.x < blend.bounds.getX() + reach) { return -1; }
    return !low && position.x >= blend.bounds.getRight() - reach ? 1 : 0;
}

// Its ends are the clips' own: its start is where the second begins, its end
// where the first stops. Anywhere else along its curve chooses it.
void MotionTimelineView::blendDown(const BlendSpot& blend, const juce::MouseEvent& event) {
    const auto edge = blendEdgeAt(blend, event.getPosition());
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

juce::PopupMenu MotionTimelineView::blendKindMenu(const motion::Track& track, motion::BlendKind kind, const char* remove) {
    juce::PopupMenu menu;
    if (track.kind == motion::TrackKind::visual) {
        for (std::size_t index = 0; index < motion::blendKindLabels.size(); ++index) { menu.addItem(static_cast<int>(index) + 1, motion::blendKindLabels[index], !track.locked, index == static_cast<std::size_t>(kind)); }
        menu.addSeparator();
    }
    menu.addItem(motion::style::menuItem(remove, 9, "Delete").setEnabled(!track.locked));
    return menu;
}

void MotionTimelineView::showBlendMenu(motion::Id clip) {
    const auto& project = processor.document.project();
    const auto* found = motion::findClip(project, clip);
    const auto* track = motion::findClipTrack(project, clip);
    if (found == nullptr || track == nullptr) { return; }
    auto menu = blendKindMenu(*track, found->blend.kind, "Remove blend");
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

MotionTimelineView::BlendEnds MotionTimelineView::blendEnds(motion::Id clip, int row, const std::vector<motion::Track::Overlap>& overlaps, const std::vector<motion::Track::Fade>& fades) const {
    BlendEnds ends;
    for (const auto& overlap : overlaps) {
        if (overlap.to == clip) { ends.in = curve::drawnIn(blendBounds(overlap, row)); }
        if (overlap.from == clip) { ends.out = curve::drawnIn(blendBounds(overlap, row)); }
    }
    for (const auto& fade : fades) {
        if (fade.clip != clip) { continue; }
        (fade.in ? ends.in : ends.out) = curve::drawnIn(fadeBounds(fade, row));
        (fade.in ? ends.comes : ends.goes) = true;
    }
    return ends;
}

// All that is seen of a clip: up the curve it comes in by, and down the one it
// goes out by, which is the next clip's own unless it goes to nothing.
juce::Path MotionTimelineView::seenBody(juce::Rectangle<float> bounds, const BlendEnds& ends) {
    const auto top = bounds.getY(), foot = bounds.getBottom(), left = bounds.getX(), right = bounds.getRight();
    const auto from = ends.in.has_value() ? ends.in->getRight() : left;
    const auto radius = std::clamp(std::min(motion::style::radiusControl, bounds.getWidth() / 2), 0.0f, motion::style::radiusControl);
    juce::Path body;
    if (ends.in.has_value()) {
        auto rise = curve::through(*ends.in);
        while (!ends.out.has_value() && rise.size() > 2 && rise.back().x > right - radius) { rise.pop_back(); }
        body = curve::path(rise);
    } else {
        body.startNewSubPath(left + radius, foot);
        body.quadraticTo(left, foot, left, foot - radius);
        body.lineTo(left, top + radius);
        body.quadraticTo(left, top, left + radius, top);
    }
    if (ends.goes) {
        for (const auto& point : curve::through(*ends.out, false)) { body.lineTo(point); }
    } else if (ends.out.has_value()) {
        const auto rise = curve::through(*ends.out);
        for (auto point = rise.rbegin(); point != rise.rend(); ++point) { body.lineTo(*point); }
    } else {
        // One that ends with its blend is rounded into its curve.
        if (right - from >= radius || !ends.in.has_value()) { body.lineTo(right - radius, top); }
        body.quadraticTo(right, top, right, top + radius);
        body.lineTo(right, foot - radius);
        body.quadraticTo(right, foot, right - radius, foot);
    }
    body.closeSubPath();
    return body;
}

// Lit from its outer end to `past` its inner one.
static void paintLight(juce::Graphics& g, juce::Rectangle<float> end, float past, juce::Rectangle<float> bounds, juce::Colour base, float opacity) {
    const auto light = base.withMultipliedBrightness(1.6f);
    const auto outer = past > 0 ? end.getX() : end.getRight(), inner = (past > 0 ? end.getRight() : end.getX()) + past;
    juce::ColourGradient gradient(light.withAlpha(.75f * opacity), outer, 0, light.withAlpha(0.0f), inner, 0, false);
    gradient.addColour(.55, light.withAlpha(.5f * opacity));
    g.setGradientFill(gradient);
    g.fillRect(bounds.withLeft(std::max(bounds.getX(), std::min(outer, inner))).withRight(std::min(bounds.getRight(), std::max(outer, inner))));
}

// A clip darkens as it turns into another, and is lit where it comes in, or
// goes to nothing, in its own colour.
void MotionTimelineView::paintBlendShade(juce::Graphics& g, juce::Rectangle<float> bounds, const BlendEnds& ends, juce::Colour base, float opacity) const {
    if (ends.out.has_value() && !ends.goes) {
        const auto shade = juce::Colour(0xff0c1113);
        g.setGradientFill(juce::ColourGradient(shade.withAlpha(0.0f), ends.out->getX(), 0, shade.withAlpha(.62f * opacity), ends.out->getRight(), 0, false));
        g.fillRect(*ends.out);
    }
    if (ends.in.has_value()) {
        paintLight(g, *ends.in, 18, bounds, base, opacity);
    }
    if (ends.goes) { paintLight(g, *ends.out, -18, bounds, base, opacity); }
}

void MotionTimelineView::paintBlendedOutline(juce::Graphics& g, const motion::Clip& clip, const motion::Track& track, int row, const BlendEnds& ends, float opacity) const {
    const auto active = selectedClips.contains(clip.id);
    g.setColour(active ? motion::style::accent().withAlpha(opacity) : clipColour(clip, track).brighter(.6f).withAlpha(.9f * opacity));
    const auto inset = active ? .75f : .5f;
    auto within = ends;
    if (within.in.has_value()) { within.in = within.in->reduced(0, inset); }
    if (within.out.has_value()) { within.out = within.out->reduced(0, inset); }
    g.strokePath(seenBody(curve::drawnIn(clipBounds(clip, row)).reduced(inset), within), juce::PathStrokeType(active ? 1.5f : 1.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

// The curve between two clips, and how they blend.
void MotionTimelineView::paintBlend(juce::Graphics& g, const BlendSpot& blend, const std::vector<motion::Track::Overlap>& overlaps, const std::vector<motion::Track::Fade>& fades, float opacity) const {
    const auto bounds = curve::drawnIn(blend.bounds);
    const auto& project = processor.document.project();
    const auto* into = motion::findClip(project, blend.overlap.to);
    if (into == nullptr || bounds.getWidth() < 1) { return; }
    const auto chosen = chosenBlend == blend.overlap.to;
    const auto hovered = hoveredBlend == blend.overlap.to && !chosen;
    curve::paint(g, bounds, true, chosen, hovered, opacity);
    const auto audio = project.tracks[static_cast<std::size_t>(blend.row)].kind == motion::TrackKind::audio;
    curve::paintKind(g, bounds, true, motion::blendKindLabels[static_cast<std::size_t>(audio ? motion::BlendKind::fade : into->blend.kind)], opacity);
    // A clip that blends all the while it plays has its name under the curve.
    const auto ends = blendEnds(into->id, blend.row, overlaps, fades);
    const auto body = curve::drawnIn(clipBounds(*into, blend.row));
    if ((ends.out.has_value() ? ends.out->getX() : body.getRight()) - bounds.getRight() >= 14) { return; }
    g.setFont(motion::style::caption());
    const juce::String name(into->name);
    const auto foot = clipKeyTimes(*into).empty() ? 2.0f : 9.0f;
    const auto nameWidth = juce::TextLayout::getStringWidth(g.getCurrentFont(), name);
    if (nameWidth + 6 < bounds.getWidth() && curve::filledAt(bounds, true, bounds.getRight() - 6 - nameWidth) >= foot + 10) {
        const auto area = bounds.withTrimmedRight(6).withTrimmedBottom(foot).removeFromBottom(12);
        // Off its beam share, which shows while it's chosen or pointed at.
        if (selectedClips.contains(into->id) || hoveredClip == into->id) {
            const auto base = clipColour(*into, project.tracks[static_cast<std::size_t>(blend.row)]);
            g.setColour(base.interpolatedWith(base.withMultipliedBrightness(1.6f), .4f).withAlpha(opacity));
            g.fillRoundedRectangle(area.withLeft(area.getRight() - nameWidth).expanded(3, 0), 3);
        }
        g.setColour(juce::Colours::white.withAlpha(.95f * std::max(opacity, .6f)));
        g.drawText(name, area, juce::Justification::centredRight, false);
    }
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
    g.strokePath(curve::path(curve::through(bounds.reduced(4.0f, 4.5f), true, 12)), juce::PathStrokeType(1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

void MotionTimelineView::blendJoin(const Join& join) {
    const auto pair = join;
    hoverJoin(std::nullopt);
    const auto* second = motion::findClip(processor.document.project(), pair.to);
    if (second == nullptr) { return; }
    std::vector<motion::Id> made;
    const auto start = second->timing(processor.document.project().tempo()).start;
    if (report(processor.document.blendClips({pair.from, pair.to}, curve::usualSeconds(processor.document.project(), start), made)) && !made.empty()) { selectBlend(made.front()); }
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
    const auto seconds = curve::usualSeconds(project, first != nullptr ? first->timing(project.tempo()).start : 0.0);
    if (report(processor.document.blendClips(clips, seconds, made)) && made.size() == 1) { selectBlend(made.front()); }
}
