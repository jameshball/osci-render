#include "TimelineView.h"
#include "../render/ClipBlends.h"

// Clips that overlap to turn one into the other, and the joins where they could:
// drawn, chosen, resized and made.

juce::Rectangle<int> MotionTimelineView::blendBounds(const motion::Track::Overlap& overlap, int row) const {
    const auto left = timeX(overlap.start);
    return {left, trackY(row), std::max(2, timeX(overlap.end) - left), trackHeight(row)};
}

// How far through a blend is over `area`, rising from its foot, where the
// second clip begins, to its top, where the first has gone.
static std::vector<juce::Point<float>> easeCurve(juce::Rectangle<float> area, int steps) {
    std::vector<juce::Point<float>> points;
    points.reserve(static_cast<std::size_t>(steps) + 1);
    for (int step = 0; step <= steps; ++step) {
        const auto along = static_cast<float>(step) / static_cast<float>(steps);
        points.emplace_back(area.getX() + area.getWidth() * along, area.getBottom() - area.getHeight() * static_cast<float>(motion::easeBlend(along)));
    }
    return points;
}

static juce::Path pathThrough(const std::vector<juce::Point<float>>& points) {
    juce::Path path;
    path.startNewSubPath(points.front());
    for (const auto& point : points) { path.lineTo(point); }
    return path;
}

// What a clip or a blend fills of its row.
static juce::Rectangle<float> drawnIn(juce::Rectangle<int> bounds) { return bounds.toFloat().reduced(1, 3); }
static constexpr int curveSteps = 24;

std::optional<MotionTimelineView::BlendSpot> MotionTimelineView::blendAt(juce::Point<int> position) const {
    auto blend = overlapAt(position);
    if (!blend.has_value()) { return std::nullopt; }
    if (blendEdgeAt(*blend, position) != 0) { return blend; }
    const auto curve = easeCurve(drawnIn(blend->bounds), curveSteps);
    for (std::size_t index = 1; index < curve.size(); ++index) {
        juce::Point<float> nearest;
        if (juce::Line<float>(curve[index - 1], curve[index]).getDistanceFromPoint(position.toFloat(), nearest) <= 5.0f) { return blend; }
    }
    return std::nullopt;
}

bool MotionTimelineView::underCurve(const BlendSpot& blend, juce::Point<int> position) {
    const auto area = drawnIn(blend.bounds);
    const auto along = area.getWidth() > 0 ? (static_cast<float>(position.x) - area.getX()) / area.getWidth() : 1.0f;
    return static_cast<float>(position.y) >= area.getBottom() - area.getHeight() * static_cast<float>(motion::easeBlend(along));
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

MotionTimelineView::BlendEnds MotionTimelineView::blendEnds(motion::Id clip, int row, const std::vector<motion::Track::Overlap>& overlaps) const {
    BlendEnds ends;
    for (const auto& overlap : overlaps) {
        if (overlap.to == clip) { ends.in = drawnIn(blendBounds(overlap, row)); }
        if (overlap.from == clip) { ends.out = drawnIn(blendBounds(overlap, row)); }
    }
    return ends;
}

// All that is seen of a clip: up the curve it comes in by, and down the one it
// goes out by.
juce::Path MotionTimelineView::seenBody(juce::Rectangle<float> bounds, const BlendEnds& ends) {
    const auto top = bounds.getY(), foot = bounds.getBottom(), left = bounds.getX(), right = bounds.getRight();
    const auto from = ends.in.has_value() ? ends.in->getRight() : left;
    const auto radius = std::clamp(std::min(motion::style::radiusControl, bounds.getWidth() / 2), 0.0f, motion::style::radiusControl);
    juce::Path body;
    if (ends.in.has_value()) {
        auto curve = easeCurve(*ends.in, curveSteps);
        while (!ends.out.has_value() && curve.size() > 2 && curve.back().x > right - radius) { curve.pop_back(); }
        body = pathThrough(curve);
    } else {
        body.startNewSubPath(left + radius, foot);
        body.quadraticTo(left, foot, left, foot - radius);
        body.lineTo(left, top + radius);
        body.quadraticTo(left, top, left + radius, top);
    }
    if (ends.out.has_value()) {
        const auto curve = easeCurve(*ends.out, curveSteps);
        for (auto point = curve.rbegin(); point != curve.rend(); ++point) { body.lineTo(*point); }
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

// A clip darkens as it goes, and is lit where it comes in, in its own colour.
void MotionTimelineView::paintBlendShade(juce::Graphics& g, juce::Rectangle<float> bounds, const BlendEnds& ends, juce::Colour base, float opacity) const {
    if (ends.out.has_value()) {
        const auto shade = juce::Colour(0xff0c1113);
        g.setGradientFill(juce::ColourGradient(shade.withAlpha(0.0f), ends.out->getX(), 0, shade.withAlpha(.62f * opacity), ends.out->getRight(), 0, false));
        g.fillRect(*ends.out);
    }
    if (ends.in.has_value()) {
        const auto light = base.withMultipliedBrightness(1.6f);
        const auto area = ends.in->withRight(std::min(bounds.getRight(), ends.in->getRight() + 18));
        juce::ColourGradient gradient(light.withAlpha(.75f * opacity), ends.in->getX(), 0, light.withAlpha(0.0f), ends.in->getRight() + 18, 0, false);
        gradient.addColour(.55, light.withAlpha(.5f * opacity));
        g.setGradientFill(gradient);
        g.fillRect(area);
    }
}

void MotionTimelineView::paintBlendedOutline(juce::Graphics& g, const motion::Clip& clip, const motion::Track& track, int row, const BlendEnds& ends, float opacity) const {
    const auto active = selectedClips.contains(clip.id);
    g.setColour(active ? motion::style::accent().withAlpha(opacity) : clipColour(clip, track).brighter(.6f).withAlpha(.9f * opacity));
    const auto inset = active ? .75f : .5f;
    auto within = ends;
    if (within.in.has_value()) { within.in = within.in->reduced(0, inset); }
    if (within.out.has_value()) { within.out = within.out->reduced(0, inset); }
    g.strokePath(seenBody(drawnIn(clipBounds(clip, row)).reduced(inset), within), juce::PathStrokeType(active ? 1.5f : 1.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

// The curve between two clips, and how they blend.
void MotionTimelineView::paintBlend(juce::Graphics& g, const BlendSpot& blend, const std::vector<motion::Track::Overlap>& overlaps, float opacity) const {
    const auto bounds = drawnIn(blend.bounds);
    const auto& project = processor.document.project();
    const auto* into = motion::findClip(project, blend.overlap.to);
    if (into == nullptr || bounds.getWidth() < 1) { return; }
    const auto chosen = chosenBlend == blend.overlap.to;
    const auto hovered = hoveredBlend == blend.overlap.to && !chosen;
    const auto curve = easeCurve(bounds.reduced(0, 1), curveSteps);
    const auto colour = chosen ? motion::style::accent() : juce::Colours::white;
    if (chosen || hovered) {
        // Either end is a handle.
        g.setColour(colour.withAlpha(opacity));
        for (const auto& end : {curve.front(), curve.back()}) { g.fillEllipse(juce::Rectangle<float>(6, 6).withCentre(end)); }
    } else if (bounds.getWidth() < 5) {
        g.setColour(colour.withAlpha(.7f * opacity));
    } else {
        // It leaves the clips' edges gently.
        juce::ColourGradient gradient(colour.withAlpha(0.0f), bounds.getX(), 0, colour.withAlpha(0.0f), bounds.getRight(), 0, false);
        gradient.addColour(.3, colour.withAlpha(.8f * opacity));
        gradient.addColour(.75, colour.withAlpha(.8f * opacity));
        g.setGradientFill(gradient);
    }
    g.strokePath(pathThrough(curve), juce::PathStrokeType(chosen || hovered ? 2.0f : 1.25f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    // How much of the row the second clip fills, `x` along it.
    const auto filled = [&](float x) { return bounds.getHeight() * static_cast<float>(motion::easeBlend((x - bounds.getX()) / bounds.getWidth())); };
    g.setFont(motion::style::caption());
    const auto audio = project.tracks[static_cast<std::size_t>(blend.row)].kind == motion::TrackKind::audio;
    const juce::String kind = motion::blendKindLabels[static_cast<std::size_t>(audio ? motion::BlendKind::fade : into->blend.kind)];
    const auto kindWidth = juce::TextLayout::getStringWidth(g.getCurrentFont(), kind);
    // Above the curve, where it is clear of it.
    if (filled(bounds.getX() + 6 + kindWidth) <= bounds.getHeight() - 13) {
        g.setColour(juce::Colours::white.withAlpha(.8f * std::max(opacity, .6f)));
        g.drawText(kind, bounds.withTrimmedLeft(6).withHeight(14), juce::Justification::centredLeft, false);
    }
    // A clip that blends all the while it plays has its name under the curve.
    const auto ends = blendEnds(into->id, blend.row, overlaps);
    const auto body = drawnIn(clipBounds(*into, blend.row));
    if ((ends.out.has_value() ? ends.out->getX() : body.getRight()) - bounds.getRight() >= 14) { return; }
    const juce::String name(into->name);
    const auto foot = clipKeyTimes(*into).empty() ? 2.0f : 9.0f;
    const auto nameWidth = juce::TextLayout::getStringWidth(g.getCurrentFont(), name);
    if (nameWidth + 6 < bounds.getWidth() && filled(bounds.getRight() - 6 - nameWidth) >= foot + 10) {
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
    g.strokePath(pathThrough(easeCurve(bounds.reduced(4.0f, 4.5f), 12)), juce::PathStrokeType(1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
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
