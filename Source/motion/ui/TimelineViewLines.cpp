#include "TimelineView.h"
#include "MenuIcons.h"
#include "../import/SourceDecoding.h"

// The lines of lyrics and subtitles: shown inside their clip, and in a lane
// of their own under its track, where each is dragged, trimmed and deleted.

namespace {
// Where the clip shows `line`, in the project's time; nothing outside it.
std::optional<juce::Range<double>> shownFor(const motion::ClipTiming& timing, const motion::TimedLine& line) {
    if (timing.rate == 0) { return std::nullopt; }
    const auto a = timing.projectTime(line.start), b = timing.projectTime(line.end);
    const auto start = std::max(timing.start, std::min(a, b)), end = std::min(timing.end(), std::max(a, b));
    if (!(end > start)) { return std::nullopt; }
    return juce::Range<double>(start, end);
}

// Words from the left of `area`, fading out where they don't fit.
void drawFading(juce::Graphics& g, const juce::String& text, juce::Rectangle<float> area, juce::Colour behind) {
    if (area.getWidth() < 4) { return; }
    juce::Graphics::ScopedSaveState state(g);
    g.reduceClipRegion(area.toNearestInt());
    g.drawText(text, area.withWidth(std::max(area.getWidth(), 2000.0f)), juce::Justification::centredLeft, false);
    if (juce::TextLayout::getStringWidth(g.getCurrentFont(), text) <= area.getWidth()) { return; }
    const auto fade = area.withLeft(std::max(area.getX(), area.getRight() - 14));
    g.setGradientFill(juce::ColourGradient(behind.withAlpha(0.0f), fade.getX(), 0, behind, fade.getRight(), 0, false));
    g.fillRect(fade);
}

juce::String inOneRow(const juce::String& text) { return text.replaceCharacter('\n', ' '); }
}

std::shared_ptr<const motion::TimedText> MotionTimelineView::linesOf(const motion::Project& project, const motion::Clip& clip) {
    const auto asset = clip.composition == 0 ? motion::findAsset(project.assets, clip.asset) : nullptr;
    return asset != nullptr ? asset->lyrics : nullptr;
}

juce::Rectangle<float> MotionTimelineView::lineBounds(const motion::ClipTiming& timing, const motion::TimedLine& line, juce::Range<float> rows) const {
    const auto shown = shownFor(timing, line);
    if (!shown.has_value()) { return {}; }
    const auto left = static_cast<float>(timeX(shown->getStart())), right = static_cast<float>(timeX(shown->getEnd()));
    // Lines that touch keep a hair between them.
    return {left + .5f, rows.getStart(), std::max(1.5f, right - left - 1), rows.getLength()};
}

bool MotionTimelineView::paintClipLines(juce::Graphics& g, const motion::Clip& clip, const motion::Track& track, juce::Rectangle<float> bounds, juce::Colour colour, float opacity, bool words) const {
    const auto& project = processor.document.project();
    const auto lines = linesOf(project, clip);
    if (lines == nullptr) { return false; }
    const auto timing = clip.timing(project.tempo());
    const auto repainted = g.getClipBounds().toFloat();
    // Its words where they can be read and aren't in a lane below; the
    // clip's name otherwise.
    const auto each = bounds.getWidth() / static_cast<float>(std::max<std::size_t>(1, lines->lines.size()));
    const auto worded = words && each >= 40 && !expandedTracks.contains(track.id);
    juce::Graphics::ScopedSaveState state(g);
    juce::Path shape;
    shape.addRoundedRectangle(bounds, motion::style::radiusControl);
    g.reduceClipRegion(shape);
    g.setColour(juce::Colours::black.withAlpha(.42f * opacity));
    g.fillRect(bounds);
    g.setFont(motion::style::body());
    for (const auto& line : lines->lines) {
        const auto block = lineBounds(timing, line, {bounds.getY(), bounds.getBottom()});
        if (block.isEmpty() || block.getRight() < repainted.getX() || block.getX() > repainted.getRight()) { continue; }
        g.setColour(colour.withAlpha(opacity));
        g.fillRect(block);
    }
    return worded;
}

void MotionTimelineView::paintClipWords(juce::Graphics& g, const motion::Clip& clip, juce::Rectangle<float> bounds, juce::Colour colour, float opacity, bool plated, float end) const {
    const auto& project = processor.document.project();
    const auto lines = linesOf(project, clip);
    if (lines == nullptr) { return; }
    const auto timing = clip.timing(project.tempo());
    const auto repainted = g.getClipBounds().toFloat();
    const auto fill = colour.withAlpha(opacity);
    const auto height = std::min(bounds.getHeight() - 6, 20.0f);
    g.setFont(motion::style::body());
    for (const auto& line : lines->lines) {
        const auto block = lineBounds(timing, line, {bounds.getY(), bounds.getBottom()});
        if (block.isEmpty() || block.getRight() < repainted.getX() || block.getX() > repainted.getRight()) { continue; }
        // Words of a line starting off to the left stay in view.
        const auto right = std::min(block.getRight(), end);
        const auto area = block.withRight(right).withLeft(std::min(std::max(block.getX(), static_cast<float>(namesWidth)) + 7, right)).withTrimmedRight(3).withHeight(height);
        const auto text = inOneRow(line.text);
        // Over a beam share they sit on the line's own colour, as a name does.
        if (plated && area.getWidth() >= 4) {
            const auto width = std::min(juce::TextLayout::getStringWidth(g.getCurrentFont(), text) + 6, area.getWidth() + 3);
            g.setColour(fill);
            g.fillRoundedRectangle(area.withX(area.getX() - 3).withWidth(width).withSizeKeepingCentre(width, g.getCurrentFont().getHeight() + 2), 3);
        }
        g.setColour(juce::Colours::white.withAlpha(.9f * std::max(opacity, .6f)));
        drawFading(g, text, area, fill);
    }
}

void MotionTimelineView::paintLinesLane(juce::Graphics& g, const Row& row, int y, int height) const {
    const auto& project = processor.document.project();
    const auto repainted = g.getClipBounds().toFloat();
    const juce::Range<float> rowSpan(static_cast<float>(y) + 3, static_cast<float>(y + height - bandGap) - 3);
    g.setFont(motion::style::caption());
    for (const auto owner : row.owners) {
        const auto* clip = motion::findClip(project, owner);
        const auto* track = clip != nullptr ? motion::findClipTrack(project, owner) : nullptr;
        const auto lines = clip != nullptr ? linesOf(project, *clip) : nullptr;
        if (track == nullptr || lines == nullptr) { continue; }
        const auto timing = clip->timing(project.tempo());
        const auto base = clipColour(*clip, *track);
        g.setColour(base.withAlpha(.1f));
        g.fillRect(juce::Rectangle<int>::leftTopRightBottom(timeX(timing.start), y + 2, timeX(timing.end()), y + height - 2));
        for (std::size_t index = 0; index < lines->lines.size(); ++index) {
            const auto& line = lines->lines[index];
            const auto block = lineBounds(timing, line, rowSpan);
            if (block.isEmpty() || block.getRight() < repainted.getX() - 2 || block.getX() > repainted.getRight() + 2) { continue; }
            const LineRef ref {owner, index};
            const auto fill = hoveredLine == ref ? base.brighter(.2f) : base.brighter(.05f);
            g.setColour(fill);
            g.fillRoundedRectangle(block, std::min(3.0f, block.getWidth() / 2));
            if (block.getWidth() > 14) {
                const auto left = std::min(std::max(block.getX(), static_cast<float>(namesWidth)) + 6, block.getRight());
                g.setColour(juce::Colours::white.withAlpha(.92f));
                drawFading(g, inOneRow(line.text), block.withLeft(left).withTrimmedRight(3), fill);
            }
            if (selectedLine == ref) {
                g.setColour(motion::style::accent());
                g.drawRoundedRectangle(block.reduced(std::min(.75f, block.getWidth() / 2)), 3.0f, 1.5f);
            }
        }
    }
}

// What a line being dragged will start or end at, below where it does.
void MotionTimelineView::paintLineLabel(juce::Graphics& g) const {
    const auto* drag = active<LineDrag>();
    if (drag == nullptr || !edit.changed()) { return; }
    const auto place = linePlace(drag->line);
    if (!place.has_value()) { return; }
    const auto ending = drag->part == motion::LinePart::end;
    const auto time = place->timing.projectTime(ending ? place->line.end : place->line.start);
    const auto moved = time - drag->from;
    const auto text = juce::String(ending ? "Ends " : "Starts ") + juce::String(processor.document.project().timeGrid().positionLabel(time));
    const auto by = juce::String(moved < 0 ? "-" : "+") + juce::String(std::abs(moved), 3);
    const auto font = motion::style::caption();
    const auto textWidth = juce::TextLayout::getStringWidth(font, text), byWidth = juce::TextLayout::getStringWidth(font, by);
    const auto width = textWidth + byWidth + 22;
    const auto left = std::clamp(static_cast<float>(timeX(time)) + 6, static_cast<float>(namesWidth) + 4, std::max(static_cast<float>(namesWidth) + 4, static_cast<float>(getWidth()) - width - 4));
    const juce::Rectangle<float> pill(left, static_cast<float>(place->y + laneHeight + 3), width, 20);
    g.setColour(osci::Colours::veryDark().withAlpha(.94f));
    g.fillRoundedRectangle(pill, motion::style::radiusControl);
    g.setColour(osci::Colours::text().withAlpha(.18f));
    g.drawRoundedRectangle(pill.reduced(.5f), motion::style::radiusControl, 1.0f);
    g.setFont(motion::style::caption());
    g.setColour(osci::Colours::text());
    g.drawText(text, pill.withTrimmedLeft(8), juce::Justification::centredLeft, false);
    g.setColour(osci::Colours::textMuted());
    g.drawText(by, pill.withTrimmedRight(8), juce::Justification::centredRight, false);
}

std::optional<MotionTimelineView::LinePlace> MotionTimelineView::linePlace(const LineRef& ref) const {
    const auto& project = processor.document.project();
    const auto* clip = motion::findClip(project, ref.clip);
    const auto lines = clip != nullptr ? linesOf(project, *clip) : nullptr;
    if (lines == nullptr || ref.index >= lines->lines.size()) { return std::nullopt; }
    for (std::size_t row = 0; row < rows.size(); ++row) {
        if (rows[row].lane == linesLane && std::find(rows[row].owners.begin(), rows[row].owners.end(), ref.clip) != rows[row].owners.end()) {
            return LinePlace {clip->timing(project.tempo()), lines->lines[ref.index], rowY(static_cast<int>(row))};
        }
    }
    return std::nullopt;
}

std::optional<MotionTimelineView::LineHit> MotionTimelineView::lineAt(juce::Point<int> point) const {
    if (point.x < namesWidth || point.y < rulerHeight) { return std::nullopt; }
    const auto* lane = laneAtY(point.y);
    if (lane == nullptr || lane->lane != linesLane) { return std::nullopt; }
    const auto& project = processor.document.project();
    const auto x = static_cast<float>(point.x);
    std::optional<LineHit> found;
    for (const auto owner : lane->owners) {
        const auto* clip = motion::findClip(project, owner);
        const auto lines = clip != nullptr ? linesOf(project, *clip) : nullptr;
        if (lines == nullptr) { continue; }
        const auto timing = clip->timing(project.tempo());
        for (std::size_t index = 0; index < lines->lines.size(); ++index) {
            const auto block = lineBounds(timing, lines->lines[index], {0, 1});
            if (block.isEmpty() || x < block.getX() - 2 || x > block.getRight() + 2) { continue; }
            const LineRef ref {owner, index};
            // The one drawn on top, unless another there is selected.
            if (found.has_value() && selectedLine == found->line) { continue; }
            auto part = motion::LinePart::whole;
            if (block.getWidth() >= 18) {
                const auto first = x < block.getX() + 5, last = x > block.getRight() - 5;
                if (first || last) { part = first == (timing.rate > 0) ? motion::LinePart::start : motion::LinePart::end; }
            }
            found = LineHit {ref, part};
        }
    }
    return found;
}

void MotionTimelineView::hoverLine(const std::optional<LineRef>& line) {
    if (hoveredLine == line) { return; }
    hoveredLine = line;
    repaint();
}

void MotionTimelineView::lineDown(const juce::MouseEvent& event, const std::optional<LineHit>& hit) {
    clearCameraSelection();
    if (!hit.has_value()) {
        selectedKeys.clear();
        repaint();
        return;
    }
    // Its clip too, so Properties shows how the words look.
    if (selected != hit->line.clip || selectedClips.size() != 1) { selectClip(hit->line.clip); }
    selectedKeys.clear();
    selectedLine = hit->line;
    if (event.mods.isPopupMenu()) {
        showLineMenu();
        return;
    }
    const auto place = linePlace(hit->line);
    const auto* track = motion::findClipTrack(processor.document.project(), hit->line.clip);
    if (event.mods.isLeftButtonDown() && place.has_value() && track != nullptr && !track->locked) {
        edit.begin();
        gesture = LineDrag {hit->line, hit->part, timeAt(event.x), place->timing.projectTime(hit->part == motion::LinePart::end ? place->line.end : place->line.start)};
    }
    repaint();
}

juce::Result MotionTimelineView::arrangeLine(motion::Project& project, LineRef& ref, const std::function<motion::ArrangedLines(const motion::TimedText&, const motion::ClipTiming&)>& change) {
    const auto* clip = motion::findClip(project, ref.clip);
    const auto asset = clip != nullptr ? motion::findAsset(project.assets, clip->asset) : nullptr;
    if (asset == nullptr || asset->lyrics == nullptr || ref.index >= asset->lyrics->lines.size()) { return juce::Result::fail("That line isn't there any more."); }
    const auto arranged = change(*asset->lyrics, clip->timing(project.tempo()));
    auto updated = std::make_shared<motion::Asset>(*asset);
    const auto result = motion::arrangeLyrics(*updated, arranged);
    if (result.failed()) { return result; }
    for (auto& item : project.assets) {
        if (item->id == updated->id) { item = updated; }
    }
    ref.index = arranged.index;
    return juce::Result::ok();
}

void MotionTimelineView::dragLine(int x, juce::ModifierKeys modifiers) {
    auto* drag = active<LineDrag>();
    if (drag == nullptr) { return; }
    if (edit.stale()) { gesture = {}; edit.reset(); return; }
    const auto moved = timeAt(x) - drag->grabbed;
    const auto target = moved == 0 ? drag->from : snapEdge(drag->from + moved, modifiers, edit.start(), {});
    auto updated = edit.start();
    auto line = drag->line;
    bool differs = false;
    const auto result = arrangeLine(updated, line, [&](const motion::TimedText& text, const motion::ClipTiming& timing) {
        // No further than its clip shows. (A list, for its values: given two
        // numbers, minmax answers with references to them, gone by now.)
        const auto ends = std::minmax({timing.localTime(timing.start), timing.localTime(timing.end())});
        auto arranged = motion::shiftLine(text, line.index, drag->part, timing.localTime(target) - timing.localTime(drag->from), ends.first, ends.second);
        differs = arranged.text != text;
        return arranged;
    });
    if (result.failed()) { return; }
    selectedLine = differs ? line : drag->line;
    hoveredLine = selectedLine;
    edit.show(differs ? std::move(updated) : motion::Project(edit.start()), differs);
    repaint();
}

bool MotionTimelineView::nudgeSelectedLine(int frames) {
    if (gesture.index() != 0 || !selectedLine.has_value()) { return true; }
    const auto& project = processor.document.project();
    const auto* track = motion::findClipTrack(project, selectedLine->clip);
    if (track == nullptr || track->locked) { return true; }
    const auto delta = frames / (project.frameRate > 0 ? project.frameRate : 30.0);
    auto line = *selectedLine;
    const auto nudged = processor.document.tryEditCoalesced("Nudge line", "timeline.nudge.line", [&](motion::Project& updated) {
        bool differs = false;
        const auto result = arrangeLine(updated, line, [&](const motion::TimedText& text, const motion::ClipTiming& timing) {
            const auto ends = std::minmax({timing.localTime(timing.start), timing.localTime(timing.end())});
            auto arranged = motion::shiftLine(text, line.index, motion::LinePart::whole, delta * timing.rate, ends.first, ends.second);
            differs = arranged.text != text;
            return arranged;
        });
        return result.wasOk() && differs;
    });
    if (nudged) { selectedLine = line; }
    repaint();
    return true;
}

void MotionTimelineView::deleteSelectedLine() {
    if (!selectedLine.has_value()) { return; }
    const auto* track = motion::findClipTrack(processor.document.project(), selectedLine->clip);
    if (track == nullptr || track->locked) { return; }
    auto line = *selectedLine;
    auto result = juce::Result::ok();
    const auto deleted = processor.document.tryEdit("Delete line", [&](motion::Project& updated) {
        result = arrangeLine(updated, line, [&line](const motion::TimedText& text, const motion::ClipTiming&) { return motion::withoutLine(text, line.index); });
        return result.wasOk();
    });
    if (deleted) {
        // The one after it is chosen, so Delete again takes that, not the clip.
        const auto* clip = motion::findClip(processor.document.project(), line.clip);
        const auto left = clip != nullptr ? linesOf(processor.document.project(), *clip) : nullptr;
        if (left != nullptr && !left->lines.empty()) {
            selectedLine = LineRef {line.clip, std::min(line.index, left->lines.size() - 1)};
        } else {
            selectedLine.reset();
        }
    }
    report(result);
    repaint();
}

void MotionTimelineView::showLineMenu() {
    juce::PopupMenu menu;
    menu.addItem(1, "Edit words...");
    const auto* track = selectedLine.has_value() ? motion::findClipTrack(processor.document.project(), selectedLine->clip) : nullptr;
    menu.addItem(2, "Delete line", track != nullptr && !track->locked);
    motion::ui::showDocumentMenu(menu, *this, processor.document, juce::PopupMenu::Options().withTargetComponent(this).withMousePosition(), [this](int result) {
        if (result == 1 && selectedLine.has_value() && onOpenLine) { onOpenLine(selectedLine->clip, selectedLine->index); }
        if (result == 2) { deleteSelectedLine(); }
    });
}
