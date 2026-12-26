#include <limits>
#include "CurveEditor.h"
#include "GrabCursor.h"
#include "TimeRuler.h"
#include "MenuIcons.h"

MotionCurveEditor::MotionCurveEditor(MotionProcessor& processor) : processor(processor) {
    setName("Animation curve editor");
    setWantsKeyboardFocus(true);
    frameButton.setClickingTogglesState(false);
    frameButton.quiet = true;
    frameButton.setTooltip("Frame every curve (F). Shift+F frames only the edited curve.");
    frameButton.onClick = [this] {
        userView = false;
        frame();
    };
    addChildComponent(frameButton);
}

void MotionCurveEditor::setHiddenCurves(std::set<std::string> curves) {
    if (curves == hiddenCurves) { return; }
    hiddenCurves = std::move(curves);
    // The key times the curves are sampled at change with the curves shown.
    pathView.reset();
    // Keys of a curve hidden are no longer selected: Delete, drags and the
    // Key panel act only on what shows.
    const auto before = companions.size();
    std::erase_if(companions, [this](const KeyRef& key) { return hiddenCurves.contains(key.property); });
    if (companions.size() != before) { selectionChanged(); }
    repaint();
}

void MotionCurveEditor::setContextCurves(std::map<std::string, juce::Colour> curves) {
    if (curves == contextCurves) { return; }
    contextCurves = std::move(curves);
    repaint();
}

void MotionCurveEditor::followPlayhead(double time, bool playing, bool backwards) {
    const auto inside = time >= viewStart && time <= viewEnd;
    if (follow.update(playing, inside) && !drag.has_value()) {
        const auto span = viewEnd - viewStart;
        userView = true;
        const auto behind = backwards ? 0.98 : 0.02;
        setView(time - span * behind, time + span * (1.0 - behind));
        repaint();
    }
}

void MotionCurveEditor::restoreView(const ViewState& state) {
    setSelection(state.target, state.property);
    if (std::isfinite(state.start) && std::isfinite(state.end) && state.end > state.start
        && std::isfinite(state.low) && std::isfinite(state.high) && state.high > state.low) {
        viewStart = state.start;
        viewEnd = state.end;
        low = state.low;
        high = state.high;
        userView = state.user;
    }
    selectedTime = state.selected;
    companions.clear();
    refresh();
}

void MotionCurveEditor::setSelection(motion::Id id, std::string property) {
    if (targetId == id && propertyName == property) {
        refresh();
        return;
    }
    cancelDrag();
    const auto clip = motion::findPropertyTarget(processor.document.project(), targetId);
    const auto sibling = targetId == id && clip.has_value() && isSibling(*clip, property);
    targetId = id;
    if (sibling) {
        // Another axis of the same group becomes primary; the selection and view carry over.
        if (selectedTime.has_value()) {
            companions.push_back({ propertyName, *selectedTime });
        }
        propertyName = std::move(property);
        selectedTime.reset();
        const auto found = std::find_if(companions.begin(), companions.end(), [this](const KeyRef& key) { return key.property == propertyName; });
        if (found != companions.end()) {
            selectedTime = found->time;
            companions.erase(found);
        }
        refresh();
        return;
    }
    selectedTime.reset();
    companions.clear();
    propertyName = std::move(property);
    userView = false;
    fit();
    selectionChanged();
    repaint();
}

void MotionCurveEditor::refresh() {
    const auto clip = motion::findPropertyTarget(processor.document.project(), targetId);
    const auto* curve = findCurve(clip, propertyName);
    if (curve == nullptr || (drag.has_value() && !dragMatches(*clip))) {
        cancelDrag();
        selectedTime.reset();
        companions.clear();
    }
    if (!drag.has_value()) {
        if (curve != nullptr && selectedTime.has_value() && curve->findKey(*selectedTime) == nullptr) {
            selectedTime.reset();
        }
        std::erase_if(companions, [&clip](const KeyRef& key) {
            const auto* owner = findCurve(clip, key.property);
            return owner == nullptr || owner->findKey(key.time) == nullptr;
        });
        if (!userView) {
            fit();
        }
    }
    selectionChanged();
    repaint();
}

template <typename Evaluate>
juce::Path MotionCurveEditor::curvePath(double from, double to, float perPixel, const std::vector<double>& keys, Evaluate&& evaluate) const {
    const auto steps = std::max(2, juce::roundToInt(std::abs(timeX(to) - timeX(from)) * perPixel));
    std::vector<double> times;
    times.reserve(static_cast<std::size_t>(steps) + 1 + 2 * keys.size());
    for (int i = 0; i <= steps; ++i) { times.push_back(std::lerp(from, to, static_cast<double>(i) / steps)); }
    const auto before = (to - from) * 1.0e-7;
    for (const auto time : keys) {
        if (time > from && time < to) {
            times.push_back(time - before);
            times.push_back(time);
        }
    }
    std::sort(times.begin(), times.end());
    juce::Path path;
    path.startNewSubPath(timeX(times.front()), valueY(evaluate(times.front())));
    for (std::size_t i = 1; i < times.size(); ++i) { path.lineTo(timeX(times[i]), valueY(evaluate(times[i]))); }
    return path;
}

template <typename Evaluate>
juce::Path MotionCurveEditor::cachedPath(const std::string& name, double from, double to, float perPixel, const std::vector<double>& keys, Evaluate&& evaluate) {
    if (!pathView.has_value()) { return curvePath(from, to, perPixel, keys, evaluate); }
    const auto key = std::make_tuple(name, from, to, perPixel);
    auto found = paths.find(key);
    if (found == paths.end()) { found = paths.emplace(key, curvePath(from, to, perPixel, keys, evaluate)).first; }
    return found->second;
}

void MotionCurveEditor::paintGrid(juce::Graphics& g, double step, std::optional<double> minorStep) {
    const auto area = plot(), ground = field();
    const auto grid = processor.document.project().timeGrid();
    // Whole-pixel hairlines stay crisp; minor lines sit at half strength.
    const auto vertical = [&](double time, juce::Colour colour) {
        g.setColour(colour);
        g.fillRect(std::round(timeX(time)), ground.getY(), 1.0f, ground.getHeight());
    };
    if (minorStep.has_value()) { grid.forEachTick(viewStart, viewEnd, *minorStep, [&](double time) { vertical(time, motion::style::gridMinor()); }); }
    grid.forEachTick(viewStart, viewEnd, step, [&](double time) { vertical(time, motion::style::gridMajor()); });
    const auto valueTick = valueStep(high - low, std::max(3, juce::roundToInt(area.getHeight() / 30)));
    const auto decimals = std::clamp(static_cast<int>(-std::floor(std::log10(valueTick))), 0, 6);
    g.setFont(motion::style::caption());
    // In the property's unit (0 dB, 90°, 50%), where the gutter has room.
    const auto spec = motion::specFor(processor.document.project(), targetId, propertyName);
    const auto unit = spec.has_value() ? juce::String(juce::CharPointer_UTF8(spec->unit.data()), spec->unit.size()) : juce::String();
    // An integer index (capped) so extreme values can never stall the loop.
    const auto first = std::ceil(low / (valueTick / 2));
    for (int index = 0; index < 400 && (first + index) * valueTick / 2 <= high + valueTick * 1e-6; ++index) {
        const auto value = (first + index) * valueTick / 2;
        const auto y = std::round(valueY(value));
        const auto major = static_cast<long long>(first + index) % 2 == 0;
        const auto zero = std::abs(value) < valueTick * 1e-6;
        g.setColour(zero ? motion::style::gridZero() : major ? motion::style::gridMajor() : motion::style::gridMinor());
        g.fillRect(ground.getX(), y, ground.getWidth(), 1.0f);
        if (!major || y < area.getY() - 1 || y > area.getBottom() + 1) { continue; }
        g.setColour(osci::Colours::text().withAlpha(zero ? .75f : .5f));
        const auto number = juce::String(zero ? 0.0 : value, decimals);
        const auto withUnit = number + unit;
        const auto fits = juce::TextLayout::getStringWidth(g.getCurrentFont(), withUnit) <= gutter - 11;
        g.drawText(fits ? withUnit : number, 0, juce::roundToInt(y) - 8, gutter - 9, 16, juce::Justification::centredRight);
    }
}

// The Graph's ruler: labels centred over major ticks, short marks on the
// snap grid between them, scrubbed by dragging.
void MotionCurveEditor::paintRuler(juce::Graphics& g, double step, std::optional<double> minorStep) {
    const auto grid = processor.document.project().timeGrid();
    juce::Graphics::ScopedSaveState state(g);
    g.reduceClipRegion(juce::Rectangle<int>(gutter, 0, getWidth() - gutter, bandHeight));
    if (minorStep.has_value()) {
        g.setColour(juce::Colours::white.withAlpha(.16f));
        motion::ui::paintRulerTicks(g, grid, viewStart, viewEnd, *minorStep, bandHeight, 4.0f, [this](double time) { return timeX(time); });
    }
    g.setColour(juce::Colours::white.withAlpha(.3f));
    motion::ui::paintRulerTicks(g, grid, viewStart, viewEnd, step, bandHeight, 8.0f, [this](double time) { return timeX(time); });
    motion::ui::paintRulerLabels(g, grid, viewStart, viewEnd, step, {gutter, 0, getWidth() - gutter, bandHeight - 4}, [this](double time) { return std::round(timeX(time)); });
}

// A readout beside a key, above it, or below when there is no room or it
// would cover `clearOf` (a dot to take hold of): the muted label (a time,
// "Influence") before "|", then the value.
juce::Rectangle<float> MotionCurveEditor::readoutBounds(juce::Point<float> anchor, const juce::String& text, std::optional<juce::Point<float>> clearOf) const {
    const auto label = text.upToFirstOccurrenceOf("|", false, false), value = text.fromFirstOccurrenceOf("|", false, false);
    const auto labelWidth = juce::GlyphArrangement::getStringWidthInt(motion::style::caption(), label);
    const auto valueWidth = juce::GlyphArrangement::getStringWidthInt(motion::style::caption(), value);
    juce::Rectangle<float> chip(static_cast<float>(labelWidth + valueWidth + 26), 20.0f);
    chip.setCentre(anchor.x, anchor.y - 21.0f);
    chip.setX(std::clamp(chip.getX(), plot().getX(), std::max(plot().getX(), plot().getRight() - chip.getWidth())));
    if (chip.getY() < plot().getY() || (clearOf.has_value() && chip.expanded(8.0f).contains(*clearOf))) { chip.setY(anchor.y + 11.0f); }
    return chip;
}

void MotionCurveEditor::paintReadout(juce::Graphics& g, juce::Point<float> anchor, const juce::String& text, std::optional<juce::Point<float>> clearOf) {
    const auto label = text.upToFirstOccurrenceOf("|", false, false), value = text.fromFirstOccurrenceOf("|", false, false);
    const auto labelWidth = juce::GlyphArrangement::getStringWidthInt(motion::style::caption(), label);
    const auto chip = readoutBounds(anchor, text, clearOf);
    motion::style::fillFloatingPanel(g, chip, osci::Colours::surfaceRaised());
    g.setFont(motion::style::caption());
    auto row = chip.reduced(9.0f, 0.0f);
    g.setColour(osci::Colours::textMuted());
    g.drawText(label, row.removeFromLeft(static_cast<float>(labelWidth)), juce::Justification::centredLeft, false);
    g.setColour(osci::Colours::text());
    g.drawText(value, row, juce::Justification::centredRight, false);
}

void MotionCurveEditor::paint(juce::Graphics& g) {
    // A panel like the lists either side.
    g.fillAll(osci::Colours::surface());
    const auto clip = motion::findPropertyTarget(processor.document.project(), targetId);
    const auto* storedCurve = findCurve(clip, propertyName);
    if (storedCurve == nullptr) {
        // No ruler without a curve: just what to do next.
        const auto centre = getLocalBounds().getCentre();
        motion::icons::draw(g, motion::icons::Icon::bezier, juce::Rectangle<float>(32.0f, 32.0f).withCentre(centre.toFloat().translated(0.0f, -30.0f)), osci::Colours::textMuted().withAlpha(.5f), 28.0f);
        g.setColour(osci::Colours::text().withAlpha(.85f));
        g.setFont(motion::style::title());
        g.drawText("No curve to edit", juce::Rectangle<int>(getWidth(), 20).withCentre(centre), juce::Justification::centred);
        g.setColour(osci::Colours::textMuted());
        g.setFont(motion::style::body());
        g.drawText("Select a clip, then pick a property in the list or key one in Properties.", juce::Rectangle<int>(getWidth(), 20).withCentre(centre.translated(0, 20)), juce::Justification::centred);
        return;
    }
    g.setColour(osci::Colours::surfaceRaised());
    g.fillRect(0, 0, getWidth(), bandHeight);
    // Sampled paths are kept between paints unless a drag previews its own.
    const auto& document = processor.document;
    const auto view = PathView {document.generation(), document.revision(), targetId, propertyName, viewStart, viewEnd, low, high, getWidth(), getHeight()};
    if (drag.has_value() || pathView != view) {
        paths.clear();
        pathView = drag.has_value() ? std::nullopt : std::optional<PathView>(view);
    }
    const auto& curve = *displayed(*clip, propertyName);
    // Routed modulators and links count as modulation too: the Result
    // curve shows what the property actually does.
    const auto drivers = resultDrivers(curve);
    const auto modulated = drivers != nullptr;
    const auto area = plot();
    const auto grid = processor.document.project().timeGrid();
    const auto step = grid.tickStep(area.getWidth() / (viewEnd - viewStart));
    const auto minorStep = grid.snapStep(area.getWidth() / (viewEnd - viewStart), step);
    // The clip's playing span is the stage, lit; time it never plays is shaded.
    const auto clipStart = clip->start, clipEnd = clip->end();
    const auto ground = field();
    const auto stageLeft = std::clamp(timeX(clipStart), ground.getX(), ground.getRight());
    const auto stageRight = std::clamp(timeX(clipEnd), ground.getX(), ground.getRight());
    g.setColour(juce::Colours::white.withAlpha(.025f));
    g.fillRect(ground.withLeft(stageLeft).withRight(stageRight));
    paintGrid(g, step, minorStep);
    {
        const auto left = stageLeft, right = stageRight;
        g.setColour(juce::Colours::black.withAlpha(.26f));
        g.fillRect(ground.withRight(left));
        g.fillRect(ground.withLeft(right));
        g.setColour(juce::Colours::white.withAlpha(.1f));
        for (const auto edge : {timeX(clipStart), timeX(clipEnd)}) {
            if (edge >= ground.getX() && edge <= ground.getRight()) { g.fillRect(std::round(edge), ground.getY(), 1.0f, ground.getHeight()); }
        }
    }
    paintRuler(g, step, minorStep);
    // The group's other axes, once for the whole paint.
    const auto siblingCurves = siblings(*clip);
    // Every key time of the group, where sampling must land exactly.
    std::vector<double> keyTimes;
    for (const auto& name : groupNames(*clip)) {
        for (const auto& key : displayed(*clip, name)->keyframes()) { keyTimes.push_back(clip->projectTime(key.time)); }
    }
    // Faded where the clip never plays, full strength where it does.
    const auto strokeAcrossStage = [&](const std::string& name, const auto& evaluate, juce::Colour colour, float width, float outside, float perPixel) {
        const juce::PathStrokeType stroke(width, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
        g.setColour(colour.withMultipliedAlpha(outside));
        if (viewStart < clipStart) { g.strokePath(cachedPath(name, viewStart, std::min(clipStart, viewEnd), perPixel, keyTimes, evaluate), stroke); }
        if (viewEnd > clipEnd) { g.strokePath(cachedPath(name, std::max(clipEnd, viewStart), viewEnd, perPixel, keyTimes, evaluate), stroke); }
        const auto from = std::max(viewStart, clipStart), to = std::min(viewEnd, clipEnd);
        g.setColour(colour);
        if (to > from) { g.strokePath(cachedPath(name, from, to, perPixel, keyTimes, evaluate), stroke); }
    };
    const auto baseOf = [&clip](const motion::Curve& source) { return [&clip, &source](double time) { return source.evaluateBase(clip->localTime(time)); }; };
    g.saveState();
    g.reduceClipRegion(area.toNearestInt().expanded(6).withTop(bandHeight));
    const auto colour = primaryColour(*clip);
    auto withDrivers = curve;
    withDrivers.drivers = drivers;
    const auto range = valueRange(*clip, propertyName);
    const auto result = [&](double time) {
        const auto value = withDrivers.evaluate(clip->localTime(time));
        return range.has_value() ? std::clamp(value, range->first, range->second) : value;
    };
    {
        // A soft fill under what plays, inside the stage, gives the curve
        // weight. It goes first so it never tints the other curves.
        const auto from = std::max(viewStart, clipStart), to = std::min(viewEnd, clipEnd);
        if (to > from) {
            auto fill = modulated ? cachedPath("result", from, to, 1.0f, keyTimes, result) : cachedPath(propertyName, from, to, 1.0f, keyTimes, baseOf(curve));
            // The fade follows the curve, from its highest point on screen to a
            // little under its lowest, so a curve above the view leaves only a
            // hint at the top edge rather than tinting the whole plot.
            const auto extent = fill.getBounds();
            const auto top = std::clamp(extent.getY(), area.getY(), area.getBottom());
            const auto bottom = std::min(area.getBottom(), std::clamp(extent.getBottom(), area.getY(), area.getBottom()) + 90.0f);
            fill.lineTo(timeX(to), area.getBottom());
            fill.lineTo(timeX(from), area.getBottom());
            fill.closeSubPath();
            const auto tint = modulated ? motion::style::result() : colour;
            g.setGradientFill(juce::ColourGradient(tint.withAlpha(.15f), 0.0f, top, tint.withAlpha(0.0f), 0.0f, std::max(top + 1.0f, bottom), false));
            g.fillPath(fill);
        }
    }
    // Channels shown from the list, faint and not editable.
    for (const auto& [name, colour] : contextCurves) {
        const auto* other = clip->curve(name);
        const auto sibling = std::any_of(siblingCurves.begin(), siblingCurves.end(), [&name](const auto& entry) { return entry.first == name; });
        if (other == nullptr || name == propertyName || sibling) { continue; }
        strokeAcrossStage(name, baseOf(*other), colour.withAlpha(.32f), 1.0f, .45f, 0.5f);
    }
    // Sibling axes are editable too, in their axis colour under the edited curve.
    for (const auto& [name, colour] : siblingCurves) {
        strokeAcrossStage(name, baseOf(*displayed(*clip, name)), colour.withAlpha(.6f), 1.5f, .4f, 1.0f);
    }
    const auto emphasis = hover.curve && !drag.has_value() ? .6f : 0.0f;
    const auto linked = storedCurve->link.has_value();
    if (linked) {
        // A link replaces the keys: they are drawn dashed, as ignored.
        juce::Path dashed;
        const float dashes[] {5.0f, 4.0f};
        juce::PathStrokeType(1.5f).createDashedStroke(dashed, cachedPath(propertyName, viewStart, viewEnd, 1.0f, keyTimes, baseOf(curve)), dashes, 2);
        g.setColour(colour.withAlpha(.4f));
        g.fillPath(dashed);
        strokeAcrossStage("result", result, motion::style::result(), 2.0f, .4f, 2.0f);
    } else if (modulated) {
        // The keys are what you edit; the Result is what plays.
        strokeAcrossStage(propertyName, baseOf(curve), colour.withAlpha(.55f), 1.5f + emphasis, .5f, 2.0f);
        strokeAcrossStage("result", result, motion::style::result(), 2.0f, .4f, 2.0f);
    } else {
        strokeAcrossStage(propertyName, baseOf(curve), colour, 2.0f + emphasis, .35f, 2.0f);
    }
    for (const auto& [name, siblingColour] : siblingCurves) {
        const auto* other = displayed(*clip, name);
        for (const auto& key : other->keyframes()) {
            motion::style::drawKey(g, keyPoint(*clip, key), 4.0f, key, siblingColour, isSelected(name, key.time), hover.key == KeyRef {name, key.time}, osci::Colours::veryDark());
        }
    }
    if (selectedTime.has_value()) {
        const auto* selected = curve.findKey(*selectedTime);
        if (selected != nullptr) {
            const auto keyPosition = keyPoint(*clip, *selected);
            for (const auto mode : {DragMode::incoming, DragMode::outgoing}) {
                const auto handle = tangentPoint(*clip, curve, *selected, mode);
                if (!handle.has_value()) { continue; }
                // Arms and rings in the curve's colour; a ring fills white under the pointer.
                const auto active = hover.handle == mode || (drag.has_value() && drag->mode == mode);
                g.setColour(colour.withAlpha(.6f));
                g.drawLine(keyPosition.x, keyPosition.y, handle->x, handle->y, 1.25f);
                const auto ring = juce::Rectangle<float>(8.0f, 8.0f).withCentre(*handle);
                g.setColour(active ? juce::Colours::white : osci::Colours::veryDark());
                g.fillEllipse(ring);
                g.setColour(colour);
                g.drawEllipse(ring.reduced(.75f), 1.5f);
            }
            const auto shape = shapePoint(*clip, curve, *selected);
            if (shape.has_value()) {
                const auto active = hover.handle == DragMode::shape || (drag.has_value() && drag->mode == DragMode::shape);
                g.setColour(motion::style::tangent().withAlpha(.8f));
                const float dashes[] {3.0f, 3.0f};
                g.drawDashedLine(juce::Line<float>(shape->from, shape->dot), dashes, 2, 1.0f);
                g.setColour(osci::Colours::veryDark());
                g.fillEllipse(juce::Rectangle<float>(11.0f, 11.0f).withCentre(shape->dot));
                g.setColour(active ? juce::Colours::white : motion::style::tangent());
                g.fillEllipse(juce::Rectangle<float>(8.0f, 8.0f).withCentre(shape->dot));
            }
        }
    }
    for (const auto& key : curve.keyframes()) {
        motion::style::drawKey(g, keyPoint(*clip, key), 5.0f, key, colour, isSelected(propertyName, key.time), hover.key == KeyRef {propertyName, key.time}, osci::Colours::veryDark());
    }
    if (snapGuide.has_value()) {
        const auto guide = std::round(timeX(*snapGuide)) + .5f;
        g.setColour(motion::style::accent().withAlpha(.75f));
        const float dashes[] {4.0f, 3.0f};
        g.drawDashedLine(juce::Line<float>(guide, area.getY(), guide, area.getBottom()), dashes, 2, 1.0f);
    }
    const auto box = selectionBox(*clip);
    if (box.has_value()) {
        g.setColour(motion::style::accent().withAlpha(.03f));
        g.fillRoundedRectangle(box->area, motion::style::radiusControl);
        g.setColour(motion::style::accent().withAlpha(.5f));
        g.drawRoundedRectangle(box->area.reduced(.5f), motion::style::radiusControl, 1.0f);
        for (const auto right : {false, true}) {
            if (!hasGrips(*box)) { break; }
            const auto grip = scaleHandle(*box, right);
            const auto active = hover.grip == right || (drag.has_value() && drag->mode == (right ? DragMode::scaleRight : DragMode::scaleLeft));
            // Slim accent pills on the box's edges, white while grabbed or hovered.
            g.setColour(osci::Colours::veryDark());
            g.fillRoundedRectangle(grip.expanded(1.0f), 2.5f);
            g.setColour(active ? juce::Colours::white : motion::style::accent().brighter(.15f));
            g.fillRoundedRectangle(grip, 1.5f);
        }
    }
    if (marquee.has_value()) {
        g.setColour(motion::style::accent().withAlpha(.07f));
        g.fillRoundedRectangle(*marquee, motion::style::radiusSmall);
        g.setColour(motion::style::accent().withAlpha(.5f));
        g.drawRoundedRectangle(marquee->reduced(.5f), motion::style::radiusSmall, 1.0f);
    }
    g.restoreState();
    const auto x = playheadX(playheadStrip.time());
    if (x.has_value()) {
        g.setColour(motion::style::playhead());
        g.fillRect(juce::Rectangle<float>(*x - .5f, 0.0f, 1.0f, static_cast<float>(getHeight())));
        juce::Path head;
        head.addTriangle(*x - 5.0f, 0.0f, *x + 5.0f, 0.0f, *x, 8.0f);
        g.fillPath(head);
    }
    if (modulated) {
        // A legend for the two lines on a quiet chip in the corner; a link
        // says its keys are ignored (Routing names its source).
        const std::array<std::pair<juce::String, juce::Colour>, 2> entries {{{linked ? "Keys, ignored while linked" : "Keys", colour.withAlpha(linked ? .4f : .55f)}, {"Result", motion::style::result()}}};
        auto width = 10;
        for (const auto& entry : entries) { width += 12 + juce::GlyphArrangement::getStringWidthInt(motion::style::caption(), entry.first) + 12; }
        auto legend = juce::Rectangle<int>(area.toNearestInt().getX() + 8, area.toNearestInt().getY() + 6, width, 20);
        g.setColour(osci::Colours::veryDark().withAlpha(.92f));
        g.fillRoundedRectangle(legend.toFloat(), 10.0f);
        g.setColour(motion::style::hairline());
        g.drawRoundedRectangle(legend.toFloat().reduced(.5f), 10.0f, 1.0f);
        legend.removeFromLeft(10);
        g.setFont(motion::style::caption());
        for (const auto& [label, tint] : entries) {
            g.setColour(tint);
            g.fillEllipse(juce::Rectangle<float>(6.0f, 6.0f).withCentre({legend.getX() + 3.0f, legend.getCentreY() + .5f}));
            g.setColour(osci::Colours::text().withAlpha(.8f));
            g.drawText(label, legend.withTrimmedLeft(12), juce::Justification::centredLeft, false);
            legend.removeFromLeft(12 + juce::GlyphArrangement::getStringWidthInt(motion::style::caption(), label) + 12);
        }
    }
    // What the pointer is on, or what is being dragged: its time and value.
    {
        const auto describe = [&](const std::string& name, double time) -> std::optional<std::pair<juce::Point<float>, juce::String>> {
            const auto* owner = displayed(*clip, name);
            const auto* key = owner != nullptr ? owner->findKey(time) : nullptr;
            if (key == nullptr) { return std::nullopt; }
            return std::make_pair(keyPoint(*clip, *key), juce::String(grid.positionLabel(clip->projectTime(key->time))) + "|" + valueText(key->value));
        };
        std::optional<std::pair<juce::Point<float>, juce::String>> readout;
        if (drag.has_value() && selectedTime.has_value() && drag->mode == DragMode::key) {
            readout = describe(propertyName, *selectedTime);
        } else if (drag.has_value() && selectedTime.has_value() && (drag->mode == DragMode::incoming || drag->mode == DragMode::outgoing)) {
            const auto* key = curve.findKey(*selectedTime);
            if (key != nullptr) {
                const auto influence = drag->mode == DragMode::incoming ? key->incomingInfluence : key->outgoingInfluence;
                readout = std::make_pair(keyPoint(*clip, *key), "Influence|" + juce::String(juce::roundToInt(influence * 100)) + "%");
            }
        } else if (drag.has_value() && selectedTime.has_value() && drag->mode == DragMode::shape) {
            const auto* key = curve.findKey(*selectedTime);
            const auto shape = key != nullptr ? shapePoint(*clip, curve, *key) : std::nullopt;
            if (shape.has_value()) {
                const auto percent = [](double amount) { return juce::String(juce::roundToInt(amount * 100)) + "%"; };
                readout = std::make_pair(shape->dot, key->interpolation == motion::Interpolation::hop ? "Height|" + percent(key->height) : "Wobble " + percent(key->wobble) + "|" + juce::String(key->settle, 2) + "s");
            }
        } else if (!drag.has_value() && hover.key.has_value()) {
            readout = describe(hover.key->property, hover.key->time);
        } else if (!drag.has_value() && hover.curve) {
            readout = ghostKey();
            // Where it was drawn, for the next move to clear (the snapping
            // that placed it can change with the modifiers before then).
            paintedGhost = ghostBounds();
            if (readout.has_value()) {
                g.setColour(osci::Colours::veryDark());
                g.fillEllipse(juce::Rectangle<float>(9.0f, 9.0f).withCentre(readout->first));
                g.setColour(colour);
                g.drawEllipse(juce::Rectangle<float>(7.0f, 7.0f).withCentre(readout->first), 1.5f);
            }
        }
        if (readout.has_value() && area.expanded(4).contains(readout->first)) {
            const auto* selected = selectedTime.has_value() && !drag.has_value() ? curve.findKey(*selectedTime) : nullptr;
            const auto shape = selected != nullptr ? shapePoint(*clip, curve, *selected) : std::nullopt;
            paintReadout(g, readout->first, readout->second, shape.has_value() ? std::optional(shape->dot) : std::nullopt);
        }
    }
}

juce::String MotionCurveEditor::valueText(double value) const {
    const auto tick = valueStep(high - low, std::max(3, juce::roundToInt(plot().getHeight() / 30)));
    return juce::String(value, std::clamp(static_cast<int>(-std::floor(std::log10(tick))) + 1, 0, 6));
}

std::optional<std::pair<juce::Point<float>, juce::String>> MotionCurveEditor::ghostKey() const {
    if (drag.has_value() || !hover.curve) { return std::nullopt; }
    const auto clip = motion::findPropertyTarget(processor.document.project(), targetId);
    const auto* curve = findCurve(clip, propertyName);
    if (curve == nullptr) { return std::nullopt; }
    // Snapped as a double-click there would be, with the curve's value.
    const auto time = snappedTime(*clip, projectTime(pointer.x), juce::ModifierKeys::currentModifiers);
    const auto value = curve->evaluateBase(clip->localTime(time));
    return std::make_pair(juce::Point<float>(timeX(time), valueY(value)), juce::String(processor.document.project().timeGrid().positionLabel(time)) + "|" + valueText(value));
}

std::optional<juce::Rectangle<int>> MotionCurveEditor::ghostBounds() const {
    const auto ghost = ghostKey();
    if (!ghost.has_value()) { return std::nullopt; }
    return juce::Rectangle<float>(9.0f, 9.0f).withCentre(ghost->first).getUnion(readoutBounds(ghost->first, ghost->second)).getSmallestIntegerContainer().expanded(3);
}

void MotionCurveEditor::resized() {
    frameButton.setBounds(juce::Rectangle<int>(0, 0, gutter, bandHeight).withSizeKeepingCentre(26, 20));
    selectionChanged();
}

void MotionCurveEditor::selectionChanged() {
    frameButton.setVisible(findCurve(motion::findPropertyTarget(processor.document.project(), targetId), propertyName) != nullptr);
    if (onSelectionChanged) { onSelectionChanged(); }
}

MotionCurveEditor::KeySelection MotionCurveEditor::keySelection() const {
    KeySelection result;
    const auto clip = motion::findPropertyTarget(processor.document.project(), targetId);
    if (!clip.has_value()) { return result; }
    result.editable = !clip->locked;
    for (const auto& ref : selection()) {
        const auto* curve = displayed(*clip, ref.property);
        const auto* key = curve != nullptr ? curve->findKey(ref.time) : nullptr;
        if (key == nullptr) { continue; }
        ++result.count;
        result.present[static_cast<std::size_t>(key->interpolation)] = true;
        result.hops = result.hops || motion::keyedit::hops(ref.property);
        // The primary comes last. One with nothing to spring from, or nothing
        // to hop to, has no settings to show.
        if (!shapePoint(*clip, *curve, *key).has_value()) { continue; }
        if (key->interpolation == motion::Interpolation::spring) { result.spring = *key; }
        if (key->interpolation == motion::Interpolation::hop) { result.hop = *key; }
    }
    return result;
}

MotionCurveEditor::Hover MotionCurveEditor::hoverAt(juce::Point<float> point) const {
    Hover next;
    const auto clip = motion::findPropertyTarget(processor.document.project(), targetId);
    const auto* curve = findCurve(clip, propertyName);
    if (curve == nullptr || point.y < bandHeight) { return next; }
    const auto* selected = selectedTime.has_value() ? curve->findKey(*selectedTime) : nullptr;
    if (selected != nullptr) {
        for (const auto mode : {DragMode::incoming, DragMode::outgoing}) {
            const auto handle = tangentPoint(*clip, *curve, *selected, mode);
            if (handle.has_value() && handle->getDistanceFrom(point) <= 8.0f && keyPoint(*clip, *selected).getDistanceFrom(point) > 7.0f) {
                next.handle = mode;
                return next;
            }
        }
        const auto shape = shapePoint(*clip, *curve, *selected);
        if (shape.has_value() && shape->dot.getDistanceFrom(point) <= 8.0f && keyPoint(*clip, *selected).getDistanceFrom(point) > 7.0f) {
            next.handle = DragMode::shape;
            return next;
        }
    }
    const auto box = selectionBox(*clip);
    for (const auto right : {false, true}) {
        if (box.has_value() && hasGrips(*box) && scaleHandle(*box, right).expanded(3.0f, 2.0f).contains(point)) {
            next.grip = right;
            return next;
        }
    }
    next.key = hitKey(*clip, point);
    if (!next.key.has_value() && plot().contains(point)) {
        const auto value = curve->evaluateBase(clip->localTime(projectTime(point.x)));
        next.curve = std::abs(valueY(value) - point.y) < 6.0f;
    }
    return next;
}

void MotionCurveEditor::setHover(Hover next) {
    if (next == hover) { return; }
    hover = std::move(next);
    setMouseCursor(hover.grip.has_value() ? juce::MouseCursor::LeftRightResizeCursor
        : hover.handle.has_value() || hover.key.has_value() ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
    repaint();
}

void MotionCurveEditor::mouseMove(const juce::MouseEvent& event) {
    const auto before = paintedGhost;
    pointer = event.position;
    const auto next = hoverAt(event.position);
    if (next != hover) {
        setHover(next);
        return;
    }
    // The ghost key follows the pointer along a hovered curve: only it and
    // its readout repaint, where they were and where they are.
    for (const auto& area : {before, ghostBounds()}) {
        if (area.has_value()) { repaint(*area); }
    }
}

void MotionCurveEditor::mouseExit(const juce::MouseEvent&) {
    setHover({});
}

void MotionCurveEditor::mouseDown(const juce::MouseEvent& event) {
    grabKeyboardFocus();
    cancelDrag();
    snapGuide.reset();
    // The middle button grabs the view anywhere, as on the timeline and in the Scene.
    if (event.mods.isMiddleButtonDown()) {
        pan = Pan {event.position, viewStart, viewEnd, low, high};
        setMouseCursor(motion::grabbingCursor());
        return;
    }
    const auto clip = motion::findPropertyTarget(processor.document.project(), targetId);
    const auto* curve = findCurve(clip, propertyName);
    if (curve == nullptr) {
        return;
    }
    const auto left = !event.mods.isPopupMenu() && event.mods.isLeftButtonDown();
    // The ruler scrubs the playhead, as in the Timeline.
    if (left && event.position.y < bandHeight && event.position.x >= gutter) {
        scrubbing = true;
        scrubTo(event.position.x, event.mods);
        return;
    }
    if (left && selectedTime.has_value()) {
        const auto* selected = curve->findKey(*selectedTime);
        if (selected != nullptr) {
            for (const auto mode : { DragMode::incoming, DragMode::outgoing }) {
                const auto handle = tangentPoint(*clip, *curve, *selected, mode);
                if (handle.has_value() && plot().expanded(5).contains(*handle)
                    && keyPoint(*clip, *selected).getDistanceFrom(event.position) > 7.0f
                    && handle->getDistanceFrom(event.position) <= 8.0f) {
                    // A locked target's curve shows but doesn't drag.
                    if (!beginDrag(*clip, mode, event.position)) { return; }
                    drag->original = *selected;
                    drag->handle = *handle;
                    repaint();
                    return;
                }
            }
            const auto shape = shapePoint(*clip, *curve, *selected);
            if (shape.has_value() && plot().expanded(5).contains(shape->dot) && keyPoint(*clip, *selected).getDistanceFrom(event.position) > 7.0f
                && shape->dot.getDistanceFrom(event.position) <= 8.0f) {
                if (!beginDrag(*clip, DragMode::shape, event.position)) { return; }
                drag->original = *selected;
                drag->handle = shape->dot;
                repaint();
                return;
            }
        }
    }
    if (left && !event.mods.isShiftDown()) {
        // The selection box's edge handles scale key times about the opposite edge.
        const auto box = selectionBox(*clip);
        for (const auto right : { false, true }) {
            if (!box.has_value() || !hasGrips(*box)) {
                break;
            }
            const auto handle = scaleHandle(*box, right);
            if (plot().expanded(5).contains(handle.getCentre()) && handle.expanded(3.0f, 2.0f).contains(event.position)) {
                if (!beginDrag(*clip, right ? DragMode::scaleRight : DragMode::scaleLeft, event.position)) { return; }
                drag->pivot = right ? box->first : box->last;
                drag->edge = right ? box->last : box->first;
                repaint();
                return;
            }
        }
    }
    const auto hit = hitKey(*clip, event.position);
    if (hit.has_value() && event.mods.isShiftDown() && event.mods.isLeftButtonDown()) {
        // Shift toggles a key in the selection without dragging.
        toggleKey(*hit);
        selectionChanged();
        repaint();
        return;
    }
    const auto previousPrimary = primaryKey();
    // Shift on empty space keeps what is selected, for a box to add to.
    marqueeBase.clear();
    if (!hit.has_value() && event.mods.isShiftDown()) {
        marqueeBase = companions;
        if (previousPrimary.has_value()) { marqueeBase.push_back(*previousPrimary); }
    }
    if (hit.has_value() && isSelected(hit->property, hit->time)) {
        // Grabbing a selected key keeps the group and makes it primary.
        std::erase(companions, *hit);
        if (previousPrimary.has_value() && *previousPrimary != *hit) {
            companions.push_back(*previousPrimary);
        }
    } else {
        companions.clear();
    }
    selectedTime.reset();
    if (hit.has_value()) {
        makePrimary(*hit);
    }
    if (!hit.has_value() && left && plot().contains(event.position)) {
        marqueeStart = event.position;
        marquee = juce::Rectangle<float>(event.position, event.position);
    }
    if (!hit.has_value() && event.mods.isLeftButtonDown() && onPropertyChosen) {
        // Clicking empty space near another axis's curve makes it primary.
        const auto time = viewStart + (event.position.x - plot().getX()) / plot().getWidth() * (viewEnd - viewStart);
        const auto own = std::abs(valueY(curve->evaluateBase(clip->localTime(time))) - event.position.y);
        for (const auto& [name, colour] : siblings(*clip)) {
            const auto distance = std::abs(valueY(clip->curve(name)->evaluateBase(clip->localTime(time))) - event.position.y);
            if (distance < 6.0f && distance < own) {
                marquee.reset();
                onPropertyChosen(name);
                return;
            }
        }
    }
    if (event.mods.isPopupMenu()) {
        if (!selection().empty()) {
            showKeyMenu();
        } else if (plot().contains(event.position)) {
            showSpaceMenu(event.position);
        }
    } else if (selectedTime.has_value() && event.mods.isLeftButtonDown()) {
        // The primary may have switched curves: resolve it again.
        const auto current = motion::findPropertyTarget(processor.document.project(), targetId);
        const auto* primary = findCurve(current, propertyName);
        const auto* key = primary != nullptr ? primary->findKey(*selectedTime) : nullptr;
        if (key != nullptr) {
            if (beginDrag(*current, DragMode::key, event.position)) { drag->original = *key; }
        }
    }
    setHover(hoverAt(event.position));
    selectionChanged();
    repaint();
}

void MotionCurveEditor::mouseDoubleClick(const juce::MouseEvent& event) {
    cancelDrag();
    if (event.mods.isPopupMenu() || !plot().contains(event.position)) {
        return;
    }
    const auto clip = motion::findPropertyTarget(processor.document.project(), targetId);
    const auto* curve = findCurve(clip, propertyName);
    if (curve == nullptr) {
        return;
    }
    const auto existing = hitKey(*clip, event.position);
    if (existing.has_value()) {
        std::erase(companions, *existing);
        selectedTime.reset();
        makePrimary(*existing);
        repaint();
        return;
    }
    addKeyAt(event.position, event.mods);
}

void MotionCurveEditor::addKeyAt(juce::Point<float> position, juce::ModifierKeys modifiers) {
    const auto clip = motion::findPropertyTarget(processor.document.project(), targetId);
    const auto* curve = findCurve(clip, propertyName);
    if (curve == nullptr || clip->locked) { return; }
    motion::Keyframe key;
    key.time = clip->localTime(snappedTime(*clip, projectTime(position.x), modifiers));
    key.value = constrainedValue(*clip, valueAt(position.y), propertyName);
    // On (or near) the curve the key lands on it, so the shape doesn't change.
    const auto onCurve = curve->evaluateBase(key.time);
    if (std::isfinite(onCurve) && std::abs(valueY(onCurve) - position.y) < 8.0f) { key.value = onCurve; }
    if (!std::isfinite(key.time) || !std::isfinite(key.value)) { return; }
    const auto id = targetId;
    const auto property = propertyName;
    processor.document.tryEdit("Add key", [id, property, key](motion::Project& project) {
        auto* target = mutableCurve(project, id, property);
        if (target == nullptr) { return false; }
        target->setKeyValue(key.time, key.value);
        return true;
    });
    selectedTime = key.time;
    refresh();
}

void MotionCurveEditor::scrubTo(float x, juce::ModifierKeys modifiers) {
    auto time = std::clamp(projectTime(x), 0.0, processor.document.project().duration);
    // Free scrubbing that snaps only to the keys on screen (Alt: never).
    const auto target = motion::findPropertyTarget(processor.document.project(), targetId);
    if (!modifiers.isAltDown() && target.has_value()) {
        auto nearest = 8.0f;
        for (const auto& name : groupNames(*target)) {
            for (const auto& key : target->curve(name)->keyframes()) {
                const auto keyTime = target->projectTime(key.time);
                const auto distance = std::abs(timeX(keyTime) - x);
                if (distance < nearest) {
                    nearest = distance;
                    time = keyTime;
                }
            }
        }
    }
    processor.seek(time);
    repaint();
}

void MotionCurveEditor::mouseDrag(const juce::MouseEvent& event) {
    if (pan.has_value()) {
        const auto area = plot();
        const auto seconds = -(event.position.x - pan->down.x) / std::max(1.0f, area.getWidth()) * (pan->viewEnd - pan->viewStart);
        const auto shift = (event.position.y - pan->down.y) / std::max(1.0f, area.getHeight()) * (pan->high - pan->low);
        userView = true;
        follow.userMoved();
        setView(pan->viewStart + seconds, pan->viewEnd + seconds);
        low = pan->low + shift;
        high = pan->high + shift;
        normalizeValueRange();
        repaint();
        return;
    }
    if (scrubbing) { scrubTo(event.position.x, event.mods); return; }
    if (marquee.has_value()) {
        // The box selects across every curve of the group (added to what was
        // selected, with Shift); the first key on the primary curve becomes
        // primary.
        marquee = juce::Rectangle<float>(marqueeStart, event.position);
        const auto clip = motion::findPropertyTarget(processor.document.project(), targetId);
        selectedTime.reset();
        companions.clear();
        const auto select = [this](const KeyRef& key) {
            if (key.property == propertyName && !selectedTime.has_value()) {
                selectedTime = key.time;
            } else if (std::find(companions.begin(), companions.end(), key) == companions.end() && !(key.property == propertyName && selectedTime == key.time)) {
                companions.push_back(key);
            }
        };
        for (const auto& key : marqueeBase) { select(key); }
        if (clip.has_value()) {
            for (const auto& name : groupNames(*clip)) {
                for (const auto& key : clip->curve(name)->keyframes()) {
                    if (marquee->contains(keyPoint(*clip, key))) { select({name, key.time}); }
                }
            }
        }
        selectionChanged();
        repaint();
        return;
    }
    if (!drag.has_value()) {
        return;
    }
    const auto clip = motion::findPropertyTarget(processor.document.project(), targetId);
    if (!clip.has_value() || !dragMatches(*clip)) {
        cancelDrag();
        refresh();
        return;
    }
    const auto minimum = clip->offset, maximum = clip->localTime(clip->end());
    std::optional<motion::KeyEditResult> result;
    if (drag->mode == DragMode::scaleLeft || drag->mode == DragMode::scaleRight) {
        const auto edgeTime = clip->projectTime(drag->edge);
        const auto target = snapKeyTime(*clip, edgeTime + (event.position.x - drag->down.x) / plot().getWidth() * (viewEnd - viewStart), event.mods, {});
        result = motion::keyedit::scaleKeyTimes(drag->originals, dragSelection(), drag->pivot, drag->edge, clip->localTime(target), minimum, maximum);
    } else if (drag->mode == DragMode::shape) {
        result = motion::KeyEditResult { drag->originals, dragSelection() };
        result->curves[propertyName].setKey(shapedBy(*clip, drag->originals.at(propertyName), drag->original, drag->handle + event.position - drag->down));
    } else if (drag->mode != DragMode::key) {
        auto key = drag->original;
        const auto point = drag->handle + event.position - drag->down;
        auto localDelta = clip->localTime(projectTime(point.x)) - key.time;
        const auto minimumDelta = std::max(1.0e-12, clip->duration * clip->rate * 1.0e-9);
        localDelta = drag->mode == DragMode::incoming ? std::min(-minimumDelta, localDelta) : std::max(minimumDelta, localDelta);
        const auto slope = (valueAt(point.y) - key.value) / localDelta;
        if (!std::isfinite(slope)) {
            return;
        }
        // Horizontal handle distance is the Bezier time influence.
        const auto span = segmentSpan(drag->originals.at(propertyName), key, drag->mode);
        const auto influence = span != 0 ? std::clamp(std::abs(localDelta / span), 0.02, 1.0) : motion::Keyframe::defaultInfluence;
        if (drag->mode == DragMode::incoming) {
            key.incomingSlope = slope;
            key.incomingInfluence = event.mods.isAltDown() ? key.incomingInfluence : influence;
        } else {
            key.outgoingSlope = slope;
            key.outgoingInfluence = event.mods.isAltDown() ? key.outgoingInfluence : influence;
        }
        result = motion::KeyEditResult { drag->originals, dragSelection() };
        result->curves[propertyName].setKey(key);
    } else {
        // The whole selection moves by the grabbed key's time and value delta.
        // A drag cannot silently replace an unselected key: double-click adds
        // and explicit deletion remain the ways to change the number of keys.
        const auto& original = drag->original;
        const auto originalProjectTime = clip->projectTime(original.time);
        const auto delta = (event.position.x - drag->down.x) / plot().getWidth() * (viewEnd - viewStart);
        const auto time = clip->localTime(snapKeyTime(*clip, originalProjectTime + delta, event.mods, propertyName));
        const auto value = constrainedValue(*clip, original.value + (drag->down.y - event.position.y) / plot().getHeight() * (high - low), propertyName);
        if (!std::isfinite(time) || !std::isfinite(value)) { return; }
        const auto timeDelta = time - original.time;
        const auto from = original.time;
        // Build the candidate aside so a rejected move leaves the last good preview intact.
        result = motion::keyedit::transformKeys(drag->originals, dragSelection(), [from, time, timeDelta](double keyTime) {
            return keyTime == from ? time : keyTime + timeDelta;
        }, value - original.value, minimum, maximum, [this, &clip](const std::string& property, double keyValue) {
            return constrainedValue(*clip, keyValue, property);
        });
    }
    if (!result.has_value()) {
        return;
    }
    drag->previews = std::move(result->curves);
    adoptSelection(std::move(result->selection), drag->primary.has_value());
    // The Key panel follows the drag.
    selectionChanged();
    repaint();
    if (onPreview) {
        onPreview(&drag->previews);
    }
}

void MotionCurveEditor::mouseUp(const juce::MouseEvent&) {
    if (pan.has_value()) {
        pan.reset();
        setMouseCursor(juce::MouseCursor::NormalCursor);
        return;
    }
    if (scrubbing) { scrubbing = false; return; }
    snapGuide.reset();
    if (marquee.has_value()) {
        marquee.reset();
        selectionChanged();
        repaint();
        return;
    }
    if (!drag.has_value()) {
        return;
    }
    const auto clip = motion::findPropertyTarget(processor.document.project(), targetId);
    const auto valid = clip.has_value() && dragMatches(*clip);
    auto changed = changedCurves(drag->originals, std::move(drag->previews));
    const auto mode = drag->mode;
    drag.reset();
    if (valid && !changed.empty()) {
        const auto plural = selection().size() > 1;
        const auto* label = mode == DragMode::key ? (plural ? "Move keys" : "Move key")
            : mode == DragMode::scaleLeft || mode == DragMode::scaleRight ? "Scale keys" : mode == DragMode::shape ? "Shape key" : "Move key handle";
        // One undo step for every curve the drag changed.
        writeCurves(label, {}, std::move(changed));
    }
    if (onPreview) {
        onPreview(nullptr);
    }
    refresh();
}

motion::PropertyMap MotionCurveEditor::changedCurves(const motion::PropertyMap& originals, motion::PropertyMap results) {
    motion::PropertyMap changed;
    for (auto& [name, curve] : results) {
        if (!sameCurve(curve, originals.at(name))) { changed.emplace(name, std::move(curve)); }
    }
    return changed;
}

void MotionCurveEditor::writeCurves(const juce::String& label, const juce::String& controlPrefix, motion::PropertyMap changed) {
    const auto id = targetId;
    juce::String control;
    if (controlPrefix.isNotEmpty()) {
        // Steps join while they are to this target's same curves.
        control = controlPrefix + juce::String(id);
        for (const auto& [name, curve] : changed) { control << ":" << juce::String(name); }
    }
    auto write = [id, changed = std::move(changed)](motion::Project& project) {
        for (const auto& [name, curve] : changed) {
            auto* target = mutableCurve(project, id, name);
            if (target != nullptr) { *target = curve; }
        }
    };
    if (control.isEmpty()) {
        processor.document.edit(label, std::move(write));
    } else {
        processor.document.editCoalesced(label, control, std::move(write));
    }
}

bool MotionCurveEditor::keyPressed(const juce::KeyPress& key) {
    // Select all, copying and the rest are the editor's commands.
    const auto bare = !key.getModifiers().isCommandDown() && !key.getModifiers().isCtrlDown() && !key.getModifiers().isAltDown();
    if (!drag.has_value() && bare && osci::shortcutKey(key) == 'F') {
        const auto primaryOnly = key.getModifiers().isShiftDown();
        // Framing the group is the automatic view, so later edits keep it framed.
        userView = primaryOnly;
        frame(primaryOnly);
        return true;
    }
    if (key.getModifiers().isCommandDown() && osci::shortcutKey(key) == 'Z' && drag.has_value()) {
        restoreDragSelection();
        cancelDrag();
        refresh();
        return true;
    }
    if (key == juce::KeyPress::escapeKey && drag.has_value()) {
        restoreDragSelection();
        cancelDrag();
        refresh();
        return true;
    }
    if (key == juce::KeyPress::escapeKey && hasSelectedKeys()) {
        selectedTime.reset();
        companions.clear();
        selectionChanged();
        repaint();
        return true;
    }
    if (!drag.has_value() && key.getModifiers().isAltDown() && !key.getModifiers().isCommandDown()) {
        const auto big = key.getModifiers().isShiftDown();
        const auto tick = valueStep(high - low, std::max(3, juce::roundToInt(plot().getHeight() / 30))) / (big ? 1.0 : 10.0);
        if (key.getKeyCode() == juce::KeyPress::leftKey) { return nudgeSelected(big ? -10 : -1, 0); }
        if (key.getKeyCode() == juce::KeyPress::rightKey) { return nudgeSelected(big ? 10 : 1, 0); }
        if (key.getKeyCode() == juce::KeyPress::upKey) { return nudgeSelected(0, tick); }
        if (key.getKeyCode() == juce::KeyPress::downKey) { return nudgeSelected(0, -tick); }
    }
    if (key == juce::KeyPress::deleteKey || key == juce::KeyPress::backspaceKey) {
        if (drag.has_value()) {
            restoreDragSelection();
            cancelDrag();
        }
        return deleteSelected();
    }
    return false;
}

void MotionCurveEditor::mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) {
    if (drag.has_value()) {
        return;
    }
    if (smoothWheel.take(event, wheel)) { return; }
    userView = true;
    follow.userMoved();
    using Gesture = motion::ui::WheelGesture;
    const Gesture gesture(event.mods, wheel);
    if (gesture.kind == Gesture::Kind::zoomTime) {
        zoomTime(event.position.x, gesture.factor);
    } else if (gesture.kind == Gesture::Kind::scaleOther) {
        const auto anchor = valueAt(event.position.y);
        const auto ratio = (anchor - low) / (high - low);
        const auto span = std::clamp((high - low) / gesture.factor, 0.0001, 1.0e9);
        low = anchor - span * ratio;
        high = low + span;
        normalizeValueRange();
    } else {
        const auto seconds = -gesture.dx * Gesture::pixelsPerUnit / plot().getWidth() * (viewEnd - viewStart);
        if (gesture.dx != 0) { setView(viewStart + seconds, viewEnd + seconds); }
        if (gesture.dy != 0) {
            const auto shift = gesture.dy * Gesture::pixelsPerUnit / plot().getHeight() * (high - low);
            low += shift; high += shift;
            normalizeValueRange();
        }
    }
    repaint();
}

void MotionCurveEditor::mouseMagnify(const juce::MouseEvent& event, float scale) {
    if (drag.has_value() || !(scale > 0)) { return; }
    userView = true;
    follow.userMoved();
    zoomTime(event.position.x, scale);
    repaint();
}

void MotionCurveEditor::zoomTime(float x, double factor) {
    const auto anchor = projectTime(x);
    const auto ratio = (anchor - viewStart) / (viewEnd - viewStart);
    const auto duration = processor.document.project().duration;
    const auto maximumSpan = duration >= viewLimit / 2 ? viewLimit * 2 : std::max(1.0, duration * 4.0);
    const auto span = std::clamp((viewEnd - viewStart) / factor, 1.0 / std::max(1.0, processor.document.project().frameRate), maximumSpan);
    const auto start = anchor - span * ratio;
    setView(start, start + span);
}

bool MotionCurveEditor::beginDrag(const motion::PropertyTarget& clip, DragMode mode, juce::Point<float> down) {
    // A locked track's keys can be selected but not moved.
    if (clip.locked) { return false; }
    drag = Drag {};
    drag->originals = groupCurves(clip);
    drag->previews = drag->originals;
    drag->down = down;
    drag->start = clip.start;
    drag->duration = clip.duration;
    drag->offset = clip.offset;
    drag->rate = clip.rate;
    drag->mode = mode;
    drag->primary = selectedTime;
    drag->companions = companions;
    return true;
}

void MotionCurveEditor::cancelDrag() {
    snapGuide.reset();
    if (drag.has_value()) {
        drag.reset();
        if (onPreview) {
            onPreview(nullptr);
        }
    }
}

std::vector<MotionCurveEditor::KeyRef> MotionCurveEditor::dragSelection() const {
    auto keys = drag->companions;
    if (drag->primary.has_value()) {
        keys.push_back({ propertyName, *drag->primary });
    }
    return keys;
}

void MotionCurveEditor::restoreDragSelection() {
    selectedTime = drag->primary;
    companions = drag->companions;
}

void MotionCurveEditor::adoptSelection(std::vector<KeyRef> keys, bool hasPrimary) {
    selectedTime.reset();
    if (hasPrimary && !keys.empty()) {
        selectedTime = keys.back().time;
        keys.pop_back();
    }
    companions = std::move(keys);
}

std::vector<MotionCurveEditor::KeyRef> MotionCurveEditor::selection() const {
    auto keys = companions;
    if (selectedTime.has_value()) {
        keys.push_back({ propertyName, *selectedTime });
    }
    return keys;
}

bool MotionCurveEditor::isSelected(const std::string& property, double time) const {
    return (selectedTime.has_value() && property == propertyName && *selectedTime == time)
        || std::any_of(companions.begin(), companions.end(), [&](const KeyRef& key) { return key.property == property && key.time == time; });
}

void MotionCurveEditor::makePrimary(const KeyRef& key) {
    selectedTime = key.time;
    if (key.property != propertyName) {
        propertyName = key.property;
        if (onPropertyChosen) {
            onPropertyChosen(propertyName);
        }
    }
}

void MotionCurveEditor::toggleKey(const KeyRef& key) {
    if (std::find(companions.begin(), companions.end(), key) != companions.end()) {
        std::erase(companions, key);
        return;
    }
    if (primaryKey() == key) {
        // Deselecting the primary promotes the most recent companion.
        selectedTime.reset();
        if (!companions.empty()) {
            const auto next = companions.back();
            companions.pop_back();
            makePrimary(next);
        }
        return;
    }
    if (selectedTime.has_value() && key.property != propertyName) {
        // A key on another axis joins the selection; the primary stays.
        companions.push_back(key);
        return;
    }
    if (selectedTime.has_value()) {
        companions.push_back({ propertyName, *selectedTime });
    }
    selectedTime.reset();
    makePrimary(key);
}

std::vector<std::pair<std::string, juce::Colour>> MotionCurveEditor::siblings(const motion::PropertyTarget& target) const {
    std::vector<std::pair<std::string, juce::Colour>> result;
    const auto specs = motion::propertySpecs(target);
    const auto* current = motion::findPropertySpec(specs, propertyName);
    if (current == nullptr || target.kind == motion::TargetKind::effect) { return result; }
    for (const auto& spec : specs) {
        if (spec.group != current->group || spec.id == current->id || target.curve(std::string(spec.id)) == nullptr || hiddenCurves.contains(std::string(spec.id))) { continue; }
        result.emplace_back(std::string(spec.id), motion::style::axisColour(spec.axis, motion::style::axisZ()));
    }
    return result;
}

juce::Colour MotionCurveEditor::primaryColour(const motion::PropertyTarget& target) const {
    const auto* spec = target.kind == motion::TargetKind::effect ? nullptr : motion::findPropertySpec(motion::propertySpecs(target), propertyName);
    return motion::style::axisColour(spec != nullptr ? spec->axis : std::string_view());
}

std::shared_ptr<const motion::CurveDrivers> MotionCurveEditor::resultDrivers(const motion::Curve& curve) {
    const auto& document = processor.document;
    const auto key = std::make_tuple(document.generation(), document.revision(), processor.soundtrackLoudnessRevision(), targetId, propertyName);
    if (key != driversKey) {
        driversKey = key;
        auto copy = curve;
        copy.drivers.reset();
        // The soundtrack's loudness as playback last prepared it, so a
        // loudness modulator's Result follows the music.
        motion::PreparedDrivers prepared([loudness = processor.soundtrackLoudness()](const motion::Modulation& shape) { return motion::musicEnvelope(loudness, shape); });
        // The Scope's routes live on the main timeline, as playback reads them.
        if (targetId == document.mainProject().beam.id) {
            prepared.driveBeam(copy, document.mainProject(), propertyName);
        } else {
            const auto spec = motion::specFor(document.project(), targetId, propertyName);
            prepared.drive(copy, document.project(), motion::ClipTiming {}, targetId, propertyName, spec.has_value() ? &*spec : nullptr);
        }
        cachedDrivers = copy.drivers;
    }
    return cachedDrivers;
}

double MotionCurveEditor::valueStep(double span, int wanted) {
    const auto raw = span / std::max(1, wanted);
    if (!(raw > 0) || !std::isfinite(raw)) { return 1; }
    const auto magnitude = std::pow(10.0, std::floor(std::log10(raw)));
    for (const auto factor : {1.0, 2.0, 5.0, 10.0}) {
        if (raw <= factor * magnitude) { return factor * magnitude; }
    }
    return 10 * magnitude;
}

bool MotionCurveEditor::isSibling(const motion::PropertyTarget& target, const std::string& property) const {
    const auto group = siblings(target);
    return std::any_of(group.begin(), group.end(), [&property](const auto& entry) { return entry.first == property; });
}

std::vector<std::string> MotionCurveEditor::groupNames(const motion::PropertyTarget& target) const {
    std::vector<std::string> names;
    if (target.curve(propertyName) == nullptr) { return names; }
    names.push_back(propertyName);
    for (const auto& [name, colour] : siblings(target)) {
        names.push_back(name);
    }
    return names;
}

motion::PropertyMap MotionCurveEditor::groupCurves(const motion::PropertyTarget& target) const {
    motion::PropertyMap curves;
    for (const auto& name : groupNames(target)) {
        curves.emplace(name, *target.curve(name));
    }
    return curves;
}

const motion::Curve* MotionCurveEditor::displayed(const motion::PropertyTarget& target, const std::string& property) const {
    if (drag.has_value()) {
        const auto found = drag->previews.find(property);
        if (found != drag->previews.end()) {
            return &found->second;
        }
    }
    return target.curve(property);
}

bool MotionCurveEditor::targetLocked() const {
    const auto target = motion::findPropertyTarget(processor.document.project(), targetId);
    return target.has_value() && target->locked;
}

bool MotionCurveEditor::dragMatches(const motion::PropertyTarget& clip) const {
    if (clip.start != drag->start || clip.duration != drag->duration || clip.offset != drag->offset || clip.rate != drag->rate) {
        return false;
    }
    return std::all_of(drag->originals.begin(), drag->originals.end(), [&clip](const auto& entry) {
        const auto* current = clip.curve(entry.first);
        return current != nullptr && sameCurve(*current, entry.second);
    });
}

std::optional<MotionCurveEditor::SelectionBox> MotionCurveEditor::selectionBox(const motion::PropertyTarget& clip) const {
    const auto keys = selection();
    if (keys.size() < 2) {
        return std::nullopt;
    }
    auto first = std::numeric_limits<double>::infinity(), last = -first;
    auto top = std::numeric_limits<float>::infinity(), bottom = -top;
    for (const auto& ref : keys) {
        const auto* curve = displayed(clip, ref.property);
        const auto* key = curve != nullptr ? curve->findKey(ref.time) : nullptr;
        if (key == nullptr) {
            continue;
        }
        first = std::min(first, key->time);
        last = std::max(last, key->time);
        const auto y = keyPoint(clip, *key).y;
        top = std::min(top, y);
        bottom = std::max(bottom, y);
    }
    if (!(last > first)) {
        return std::nullopt;
    }
    const auto left = timeX(clip.projectTime(first)), right = timeX(clip.projectTime(last));
    return SelectionBox { juce::Rectangle<float>::leftTopRightBottom(left, top, right, bottom).expanded(12.0f, 8.0f), first, last };
}

juce::Rectangle<float> MotionCurveEditor::scaleHandle(const SelectionBox& box, bool right) {
    const auto x = right ? box.area.getRight() : box.area.getX();
    return { x - 1.5f, box.area.getCentreY() - 8.0f, 3.0f, 16.0f };
}

void MotionCurveEditor::setView(double start, double end) {
    if (std::isnan(start) || std::isnan(end)) { return; }
    start = std::clamp(start, -viewLimit, viewLimit);
    end = std::clamp(end, -viewLimit, viewLimit);
    const auto minimumSpan = std::max(1.0e-9, std::abs(start) * std::numeric_limits<double>::epsilon() * 4);
    if (end - start < minimumSpan) {
        end = std::min(viewLimit, start + minimumSpan);
        start = std::max(-viewLimit, end - minimumSpan);
    }
    viewStart = start;
    viewEnd = end;
}

void MotionCurveEditor::normalizeValueRange() {
    if (!std::isfinite(low) || !std::isfinite(high) || !std::isfinite(high - low) || high <= low) {
        low = -1.0;
        high = 1.0;
    }
}

std::optional<float> MotionCurveEditor::playheadX(double time) const {
    const auto x = timeX(time);
    if (x < plot().getX() || x > plot().getRight()) { return std::nullopt; }
    return x;
}

float MotionCurveEditor::timeX(double time) const {
    auto normalized = (time - viewStart) / (viewEnd - viewStart);
    if (!std::isfinite(normalized)) { normalized = time < viewStart ? -10.0 : 11.0; }
    return plot().getX() + static_cast<float>(std::clamp(normalized, -10.0, 11.0)) * plot().getWidth();
}

float MotionCurveEditor::valueY(double value) const {
    const auto normalized = (value - low) / (high - low);
    const auto bounded = std::isfinite(normalized) ? std::clamp(normalized, -10.0, 11.0) : 0.0;
    return plot().getBottom() - static_cast<float>(bounded) * plot().getHeight();
}

double MotionCurveEditor::projectTime(float x) const {
    const auto fraction = static_cast<double>((x - plot().getX()) / plot().getWidth());
    if (!std::isfinite(fraction)) { return viewStart; }
    return std::clamp(std::lerp(viewStart, viewEnd, fraction), -viewLimit, viewLimit);
}

double MotionCurveEditor::segmentSpan(const motion::Curve& curve, const motion::Keyframe& key, DragMode mode) {
    const auto& keys = curve.keyframes();
    const auto found = std::lower_bound(keys.begin(), keys.end(), key.time, [](const auto& item, double time) { return item.time < time; });
    if (found == keys.end()) { return 0; }
    if (mode == DragMode::incoming) { return found == keys.begin() ? 0 : (found - 1)->time - key.time; }
    return found + 1 == keys.end() ? 0 : (found + 1)->time - key.time;
}

std::optional<juce::Point<float>> MotionCurveEditor::tangentPoint(const motion::PropertyTarget& clip, const motion::Curve& curve, const motion::Keyframe& key, DragMode mode) const {
    const auto& keys = curve.keyframes();
    const auto found = std::lower_bound(keys.begin(), keys.end(), key.time, [](const auto& item, double time) { return item.time < time; });
    if (found == keys.end()) {
        return std::nullopt;
    }
    // Before a spring the value waits, whatever its key's shape.
    if (mode == DragMode::incoming && (found == keys.begin() || (found - 1)->interpolation != motion::Interpolation::cubic || key.interpolation == motion::Interpolation::spring)) {
        return std::nullopt;
    }
    if (mode == DragMode::outgoing && (key.interpolation != motion::Interpolation::cubic || found + 1 == keys.end() || (found + 1)->interpolation == motion::Interpolation::spring)) {
        return std::nullopt;
    }
    const auto span = segmentSpan(curve, key, mode);
    const auto slope = mode == DragMode::incoming ? key.incomingSlope : key.outgoingSlope;
    const auto delta = span * (mode == DragMode::incoming ? key.incomingInfluence : key.outgoingInfluence);
    const auto xScale = (plot().getWidth() / (viewEnd - viewStart)) / clip.rate;
    const auto yScale = plot().getHeight() / (high - low);
    if (!std::isfinite(delta * xScale) || !std::isfinite(slope * delta * yScale)) { return std::nullopt; }
    const auto centre = keyPoint(clip, key);
    return juce::Point<float>(centre.x + static_cast<float>(delta * xScale), centre.y - static_cast<float>(slope * delta * yScale));
}

std::optional<MotionCurveEditor::ShapePoint> MotionCurveEditor::shapePoint(const motion::PropertyTarget& clip, const motion::Curve& curve, const motion::Keyframe& key) const {
    const auto& keys = curve.keyframes();
    const auto found = std::lower_bound(keys.begin(), keys.end(), key.time, [](const auto& item, double time) { return item.time < time; });
    if (found == keys.end()) { return std::nullopt; }
    const auto at = [&](double time, double value) { return juce::Point<float>(timeX(clip.projectTime(time)), valueY(value)); };
    ShapePoint shape;
    if (key.interpolation == motion::Interpolation::spring) {
        if (found == keys.begin() || (found - 1)->value == key.value) { return std::nullopt; }
        const auto peak = key.time + key.springPeak();
        // On the curve where it gets there, what's left of an earlier wobble included.
        const auto reached = key.wobble >= motion::Keyframe::leastPeak && (found + 1 == keys.end() || peak < (found + 1)->time);
        shape = {at(peak, reached ? curve.evaluateBase(peak) : key.value + (key.value - (found - 1)->value) * key.wobble), at(key.time, key.value)};
    } else if (key.interpolation == motion::Interpolation::hop) {
        if (found + 1 == keys.end() || (found + 1)->interpolation == motion::Interpolation::spring) { return std::nullopt; }
        const auto span = (found + 1)->time - key.time, middle = (key.value + (found + 1)->value) / 2;
        shape = {at(key.time + span / 2, middle + key.hopRise(span, .5)), at(key.time + span / 2, middle)};
    } else {
        return std::nullopt;
    }
    return shape.dot.isFinite() && shape.from.isFinite() ? std::optional(shape) : std::nullopt;
}

motion::Keyframe MotionCurveEditor::shapedBy(const motion::PropertyTarget& clip, const motion::Curve& curve, motion::Keyframe key, juce::Point<float> point) const {
    const auto& keys = curve.keyframes();
    const auto found = std::lower_bound(keys.begin(), keys.end(), key.time, [](const auto& item, double time) { return item.time < time; });
    const auto before = shapePoint(clip, curve, key);
    if (!before.has_value()) { return key; }
    auto shaped = key;
    // From where the dot was, so taking hold of it changes nothing.
    const auto moved = valueAt(point.y) - valueAt(before->dot.y);
    if (key.interpolation == motion::Interpolation::hop) {
        auto one = key;
        one.height = 1;
        shaped.height = std::clamp(key.height + moved / one.hopRise((found + 1)->time - key.time, .5), -motion::Keyframe::mostHeight, motion::Keyframe::mostHeight);
    } else {
        shaped.wobble = std::clamp(key.wobble + moved / (key.value - (found - 1)->value), 0.0, motion::Keyframe::mostWobble);
        // The time to the peak follows from both, so it is put back under the pointer.
        auto one = shaped;
        one.settle = 1;
        shaped.settle = std::clamp((clip.localTime(projectTime(point.x)) - key.time) / one.springPeak(), motion::Keyframe::shortestSettle, motion::Keyframe::longestSettle);
    }
    return shaped.valid() ? shaped : key;
}

std::optional<std::pair<double, double>> MotionCurveEditor::valueRange(const motion::PropertyTarget& target, const std::string& property) const {
    const auto spec = motion::specFor(processor.document.project(), target.id, property);
    return spec.has_value() ? std::optional(std::pair {spec->minimum, spec->maximum}) : std::nullopt;
}

double MotionCurveEditor::constrainedValue(const motion::PropertyTarget& target, double value, const std::string& property) const {
    const auto range = valueRange(target, property);
    return range.has_value() ? std::clamp(value, range->first, range->second) : value;
}

double MotionCurveEditor::snappedTime(const motion::PropertyTarget& clip, double time, juce::ModifierKeys modifiers) const {
    if (!modifiers.isAltDown()) {
        time = processor.document.project().timeGrid().snap(time);
    }
    return std::clamp(time, clip.start, clip.end());
}

std::optional<double> MotionCurveEditor::magnet(const motion::PropertyTarget& clip, double time, const std::string& ownCurve) const {
    const auto& project = processor.document.project();
    if (!project.gridSnap || !drag.has_value()) {
        return std::nullopt;
    }
    const auto reach = 8.0 / plot().getWidth() * (viewEnd - viewStart);
    std::optional<double> best;
    auto bestDistance = reach;
    const auto consider = [&](double candidate) {
        const auto distance = std::abs(candidate - time);
        if (distance < bestDistance) {
            bestDistance = distance;
            best = candidate;
        }
    };
    consider(processor.position.load());
    for (const auto& marker : project.markers) {
        consider(marker.time);
    }
    const auto moving = dragSelection();
    for (const auto& [name, curve] : drag->originals) {
        if (name == ownCurve) { continue; }
        for (const auto& key : curve.keyframes()) {
            const auto selected = std::any_of(moving.begin(), moving.end(), [&](const KeyRef& item) { return item.property == name && item.time == key.time; });
            if (!selected) {
                consider(clip.projectTime(key.time));
            }
        }
    }
    return best;
}

double MotionCurveEditor::snapKeyTime(const motion::PropertyTarget& clip, double time, juce::ModifierKeys modifiers, const std::string& ownCurve) {
    snapGuide.reset();
    if (!modifiers.isAltDown()) {
        const auto target = magnet(clip, time, ownCurve);
        if (target.has_value() && *target >= clip.start && *target <= clip.end()) {
            snapGuide = target;
            return *target;
        }
        time = processor.document.project().timeGrid().snap(time);
    }
    return std::clamp(time, clip.start, clip.end());
}

std::optional<MotionCurveEditor::KeyRef> MotionCurveEditor::hitKey(const motion::PropertyTarget& clip, juce::Point<float> point) const {
    std::optional<KeyRef> hit;
    auto distance = 9.0f;
    for (const auto& name : groupNames(clip)) {
        const auto primary = name == propertyName;
        for (const auto& key : clip.curve(name)->keyframes()) {
            const auto position = keyPoint(clip, key);
            const auto candidate = position.getDistanceFrom(point);
            if (plot().expanded(5).contains(position) && (primary ? candidate <= distance : candidate < distance)) {
                distance = candidate;
                hit = KeyRef { name, key.time };
            }
        }
    }
    return hit;
}

void MotionCurveEditor::frame(bool primaryOnly) {
    viewGlide.reset();
    glideFrom = {viewStart, viewEnd, low, high};
    fit(primaryOnly);
    glideTo = {viewStart, viewEnd, low, high};
    if (glideFrom == glideTo || osci::reduceMotion()) {
        repaint();
        return;
    }
    glideStart = motion::style::animationClock();
    glideLast = glideFrom;
    std::tie(viewStart, viewEnd, low, high) = std::tuple(glideFrom[0], glideFrom[1], glideFrom[2], glideFrom[3]);
    viewGlide.emplace(this, [this] {
        // Moved some other way meanwhile: that wins.
        if (std::array<double, 4> {viewStart, viewEnd, low, high} != glideLast) {
            viewGlide.reset();
            return;
        }
        static const auto curve = juce::Easings::createCubicBezier(.25f, .9f, .3f, 1.0f);
        const auto t = std::clamp((motion::style::animationClock() - glideStart) / 170.0, 0.0, 1.0);
        const auto eased = static_cast<double>(curve(static_cast<float>(t)));
        for (std::size_t index = 0; index < glideLast.size(); ++index) { glideLast[index] = t >= 1.0 ? glideTo[index] : std::lerp(glideFrom[index], glideTo[index], eased); }
        std::tie(viewStart, viewEnd, low, high) = std::tuple(glideLast[0], glideLast[1], glideLast[2], glideLast[3]);
        repaint();
        if (t >= 1.0) { viewGlide.reset(); }
    });
}

void MotionCurveEditor::fit(bool primaryOnly) {
    const auto clip = motion::findPropertyTarget(processor.document.project(), targetId);
    const auto* curve = findCurve(clip, propertyName);
    if (curve == nullptr) {
        return;
    }
    std::vector<const motion::Curve*> curves { curve };
    if (!primaryOnly) {
        for (const auto& [name, colour] : siblings(*clip)) {
            curves.push_back(clip->curve(name));
        }
    }
    auto first = clip->start, last = clip->end();
    for (const auto* framed : curves) {
        for (const auto& key : framed->keyframes()) {
            const auto time = clip->projectTime(key.time);
            if (std::isfinite(time)) { first = std::min(first, time); last = std::max(last, time); }
        }
    }
    const auto padding = (last - first) * 0.04;
    setView(first - padding, last + padding);
    low = high = curve->evaluateBase(clip->localTime(first));
    // Frame what plays too: routed modulators and links drive the result.
    auto withDrivers = *curve;
    withDrivers.drivers = resultDrivers(*curve);
    // Include sampled extrema of cubic segments as well as exact key values.
    const auto range = valueRange(*clip, propertyName);
    for (int i = 0; i <= 256; ++i) {
        const auto local = clip->localTime(std::lerp(first, last, i / 256.0));
        const auto base = curve->evaluateBase(local);
        low = std::min(low, base);
        high = std::max(high, base);
        const auto driven = withDrivers.evaluate(local);
        const auto value = range.has_value() ? std::clamp(driven, range->first, range->second) : driven;
        low = std::min(low, value);
        high = std::max(high, value);
    }
    for (const auto* framed : curves) {
        for (const auto& key : framed->keyframes()) {
            low = std::min(low, key.value);
            high = std::max(high, key.value);
            // A quick spring's peak can fall between the samples.
            if (key.interpolation == motion::Interpolation::spring) {
                const auto peak = framed->evaluateBase(key.time + key.springPeak());
                low = std::min(low, peak);
                high = std::max(high, peak);
            }
        }
        if (framed == curve) { continue; }
        for (int i = 0; i <= 128; ++i) {
            const auto value = framed->evaluateBase(clip->localTime(std::lerp(first, last, i / 128.0)));
            if (std::isfinite(value)) { low = std::min(low, value); high = std::max(high, value); }
        }
    }
    // A flat curve shows on an axis sized to its property (a hundred of its
    // steps: 10 dB for a gain, 100% for an opacity), kept within its range.
    const auto spec = motion::specFor(processor.document.project(), clip->id, propertyName);
    const auto minimumSpan = !spec.has_value() ? 1.0 : spec->turn > 0 && !spec->bounded() ? spec->turn / 4 : std::max(spec->step * 100, 1.0e-6);
    if (high - low < minimumSpan) {
        const auto middle = low * 0.5 + high * 0.5;
        low = middle - minimumSpan * 0.5;
        high = middle + minimumSpan * 0.5;
        if (spec.has_value() && spec->maximum - spec->minimum >= minimumSpan) {
            const auto shift = low < spec->minimum ? spec->minimum - low : high > spec->maximum ? spec->maximum - high : 0.0;
            low += shift;
            high += shift;
        }
    }
    const auto margin = (high - low) * 0.15;
    low -= margin;
    high += margin;
    normalizeValueRange();
}

void MotionCurveEditor::selectAllKeys() {
    const auto clip = motion::findPropertyTarget(processor.document.project(), targetId);
    selectedTime.reset();
    companions.clear();
    if (clip.has_value()) {
        for (const auto& name : groupNames(*clip)) {
            for (const auto& key : clip->curve(name)->keyframes()) {
                if (name == propertyName && !selectedTime.has_value()) { selectedTime = key.time; } else { companions.push_back({name, key.time}); }
            }
        }
    }
    selectionChanged();
    repaint();
}

bool MotionCurveEditor::easeSelected(bool in, bool out) {
    const auto keys = selection();
    if (keys.empty() || targetLocked()) {
        return false;
    }
    const auto id = targetId;
    const auto eased = processor.document.tryEdit(in && out ? "Easy ease" : (in ? "Easy ease in" : "Easy ease out"), [id, keys, in, out](motion::Project& project) {
        bool any = false;
        for (const auto& key : keys) {
            auto* target = mutableCurve(project, id, key.property);
            any = (target != nullptr && motion::easeKey(*target, key.time, in, out)) || any;
        }
        return any;
    });
    refresh();
    return eased;
}

std::vector<motion::Document::CopiedKey> MotionCurveEditor::copiedKeys() const {
    std::vector<motion::Document::CopiedKey> result;
    const auto target = motion::findPropertyTarget(processor.document.project(), targetId);
    if (!target.has_value()) { return result; }
    std::vector<std::pair<double, motion::Document::CopiedKey>> timed;
    double earliest = std::numeric_limits<double>::infinity();
    for (const auto& key : selection()) {
        const auto* curve = findCurve(target, key.property);
        const auto* keyframe = curve != nullptr ? curve->findKey(key.time) : nullptr;
        if (keyframe == nullptr) { continue; }
        const auto time = target->projectTime(keyframe->time);
        earliest = std::min(earliest, time);
        timed.push_back({time, {key.property, 0, *keyframe}});
    }
    for (auto& [time, copied] : timed) {
        copied.offset = time - earliest;
        result.push_back(std::move(copied));
    }
    return result;
}

bool MotionCurveEditor::deleteSelected() {
    const auto clip = motion::findPropertyTarget(processor.document.project(), targetId);
    if (!clip.has_value() || clip->locked) { return false; }
    auto keys = selection();
    std::erase_if(keys, [&clip](const KeyRef& key) {
        const auto* curve = findCurve(clip, key.property);
        return curve == nullptr || curve->findKey(key.time) == nullptr;
    });
    if (keys.empty()) {
        return false;
    }
    const auto id = targetId;
    processor.document.edit(keys.size() > 1 ? "Delete keys" : "Delete key", [id, keys](motion::Project& project) {
        for (const auto& key : keys) {
            auto* target = mutableCurve(project, id, key.property);
            if (target != nullptr) { target->removeKey(key.time); }
        }
    });
    selectedTime.reset();
    companions.clear();
    refresh();
    return true;
}

// Empty space: a key added there, or the view framed on the curves.
void MotionCurveEditor::showSpaceMenu(juce::Point<float> position) {
    const auto clip = motion::findPropertyTarget(processor.document.project(), targetId);
    juce::PopupMenu menu;
    menu.addItem(motion::style::menuItem("Add key here", 1, "Double-click").setEnabled(clip.has_value() && !clip->locked));
    menu.addSeparator();
    menu.addItem(motion::style::menuItem("Frame all curves", 2, "F"));
    menu.addItem(motion::style::menuItem("Frame this curve", 3, "Shift+F"));
    const juce::Component::SafePointer<MotionCurveEditor> owner(this);
    motion::ui::showDocumentMenu(menu, *this, processor.document, juce::PopupMenu::Options().withTargetComponent(this).withMousePosition(), [owner, position](int result) {
        if (owner == nullptr) { return; }
        if (result == 1) { owner->addKeyAt(position, {}); }
        if (result == 2) { owner->frame(); }
        if (result == 3) { owner->frame(true); }
    });
}

void MotionCurveEditor::showKeyMenu() {
    const auto clip = motion::findPropertyTarget(processor.document.project(), targetId);
    // The selection is captured when the menu opens; the primary key (or
    // else the first selected) shows the current choice.
    const auto keys = selection();
    const auto reference = selectedTime.has_value() ? keys.back() : keys.front();
    const auto* curve = findCurve(clip, reference.property);
    const auto* key = curve != nullptr ? curve->findKey(reference.time) : nullptr;
    if (key == nullptr) {
        return;
    }
    const auto editable = !clip->locked;
    juce::PopupMenu menu;
    const auto hops = keySelection().hops;
    for (std::size_t index = 0; index < motion::interpolationCount; ++index) {
        const auto interpolation = static_cast<motion::Interpolation>(index);
        if (interpolation == motion::Interpolation::hop && !hops) { continue; }
        juce::PopupMenu::Item item(motion::interpolationLabels[index]);
        item.itemID = static_cast<int>(index) + 1;
        item.isEnabled = editable;
        item.isTicked = key->interpolation == interpolation;
        item.image = motion::ui::menu_icons::interpolation(interpolation);
        menu.addItem(std::move(item));
    }
    menu.addSeparator();
    // Each ease as the curve it makes into and out of the key: easing in
    // arrives flat, easing out leaves flat.
    const auto ease = [editable](const char* name, int id, const char* shortcut, bool leaving, bool arriving) {
        return motion::style::menuItem(name, id, shortcut).setEnabled(editable).setImage(motion::ui::menu_icons::ease(leaving, arriving));
    };
    menu.addItem(ease("Easy ease", 11, "F9", true, true));
    menu.addItem(ease("Easy ease in", 12, "Shift+F9", false, true));
    menu.addItem(ease("Easy ease out", 13, "Cmd+Shift+F9", true, false));
    motion::ui::showDocumentMenu(menu, *this, processor.document, juce::PopupMenu::Options().withTargetComponent(this).withMousePosition(), [this](int result) {
        if (result >= 11 && result <= 13) {
            easeSelected(result != 13, result != 12);
        } else if (result >= 1 && result <= static_cast<int>(motion::interpolationCount)) {
            setSelectedInterpolation(static_cast<motion::Interpolation>(result - 1));
        }
    });
}

void MotionCurveEditor::setSelectedInterpolation(motion::Interpolation next) {
    const auto keys = selection();
    const auto id = targetId;
    const auto current = motion::findPropertyTarget(processor.document.project(), id);
    if (!current.has_value() || current->locked) {
        return;
    }
    // No undo step when every selected key already uses the choice.
    const auto needed = std::any_of(keys.begin(), keys.end(), [&current, next](const KeyRef& ref) {
        const auto* owner = findCurve(current, ref.property);
        const auto* found = owner != nullptr ? owner->findKey(ref.time) : nullptr;
        return found != nullptr && found->interpolation != motion::keyedit::interpolationFor(ref.property, next).value_or(found->interpolation);
    });
    if (!needed) {
        return;
    }
    processor.document.edit("Change key interpolation", [id, keys, next](motion::Project& project) {
        for (const auto& ref : keys) {
            motion::setKeyInterpolation(project, id, ref.property, ref.time, next);
        }
    });
    refresh();
}

void MotionCurveEditor::shapeSelected(motion::Interpolation shape, const char* setting, const std::function<void(motion::Keyframe&)>& change) {
    const auto keys = selection();
    const auto clip = motion::findPropertyTarget(processor.document.project(), targetId);
    if (keys.empty() || !clip.has_value() || clip->locked || drag.has_value()) { return; }
    const auto originals = groupCurves(*clip);
    auto results = originals;
    for (const auto& ref : keys) {
        const auto found = results.find(ref.property);
        const auto* key = found != results.end() ? found->second.findKey(ref.time) : nullptr;
        if (key == nullptr || key->interpolation != shape) { continue; }
        auto shaped = *key;
        change(shaped);
        if (shaped.valid()) { found->second.setKey(shaped); }
    }
    auto changed = changedCurves(originals, std::move(results));
    if (changed.empty()) { return; }
    writeCurves(keys.size() > 1 ? "Shape keys" : "Shape key", "graph.key." + juce::String(setting) + ":" + juce::String(keys.back().time, 9) + ":", std::move(changed));
    refresh();
}

std::optional<MotionCurveEditor::ActiveKey> MotionCurveEditor::activeKey() const {
    const auto keys = selection();
    const auto clip = motion::findPropertyTarget(processor.document.project(), targetId);
    if (keys.size() != 1 || !clip.has_value()) { return std::nullopt; }
    const auto* curve = displayed(*clip, keys.front().property);
    const auto* key = curve != nullptr ? curve->findKey(keys.front().time) : nullptr;
    if (key == nullptr) { return std::nullopt; }
    return ActiveKey {keys.front().property, clip->projectTime(key->time), key->value, !clip->locked};
}

void MotionCurveEditor::setActiveKeyTime(double projectTime) {
    const auto keys = selection();
    const auto clip = motion::findPropertyTarget(processor.document.project(), targetId);
    if (keys.size() != 1 || !clip.has_value() || clip->locked || drag.has_value() || !std::isfinite(projectTime)) { return; }
    const auto time = clip->localTime(std::clamp(projectTime, clip->start, clip->end()));
    const auto originals = groupCurves(*clip);
    auto result = motion::keyedit::transformKeys(originals, keys, [time](double) { return time; }, 0.0, clip->offset, clip->localTime(clip->end()),
        [this, &clip](const std::string& property, double value) { return constrainedValue(*clip, value, property); });
    if (!result.has_value()) { return; }
    auto changed = changedCurves(originals, std::move(result->curves));
    adoptSelection(std::move(result->selection), selectedTime.has_value());
    if (changed.empty()) { return; }
    writeCurves("Move key", "graph.key.time:", std::move(changed));
    refresh();
}

void MotionCurveEditor::setActiveKeyValue(double value) {
    const auto keys = selection();
    const auto clip = motion::findPropertyTarget(processor.document.project(), targetId);
    if (keys.size() != 1 || !clip.has_value() || clip->locked || drag.has_value() || !std::isfinite(value)) { return; }
    const auto ref = keys.front();
    const auto constrained = constrainedValue(*clip, value, ref.property);
    // Its value already: nothing to record.
    const auto* curve = findCurve(clip, ref.property);
    const auto* current = curve != nullptr ? curve->findKey(ref.time) : nullptr;
    if (current == nullptr || current->value == constrained) { return; }
    const auto id = targetId;
    // Joins only edits of the same key.
    const auto control = "graph.key.value:" + juce::String(id) + ":" + juce::String(ref.property) + ":" + juce::String(ref.time, 9);
    processor.document.editCoalesced("Change key", control, [id, ref, constrained](motion::Project& project) {
        auto* curve = mutableCurve(project, id, ref.property);
        const auto* key = curve != nullptr ? curve->findKey(ref.time) : nullptr;
        if (key == nullptr) { return; }
        auto changed = *key;
        changed.value = constrained;
        curve->setKey(changed);
    });
    refresh();
}

bool MotionCurveEditor::nudgeSelected(int frames, double values) {
    const auto keys = selection();
    const auto clip = motion::findPropertyTarget(processor.document.project(), targetId);
    if (keys.empty() || !clip.has_value() || clip->locked) { return !keys.empty(); }
    const auto& project = processor.document.project();
    const auto seconds = frames / (project.frameRate > 0 ? project.frameRate : 30.0);
    const auto originals = groupCurves(*clip);
    auto result = motion::keyedit::transformKeys(originals, keys, [&clip, seconds](double time) { return clip->localTime(clip->projectTime(time) + seconds); }, values,
        clip->offset, clip->localTime(clip->end()), [this, &clip](const std::string& property, double value) { return constrainedValue(*clip, value, property); });
    // Nothing moves past the clip or onto another key.
    if (!result.has_value()) { return true; }
    auto changed = changedCurves(originals, std::move(result->curves));
    adoptSelection(std::move(result->selection), selectedTime.has_value());
    if (!changed.empty()) { writeCurves(keys.size() > 1 ? "Nudge keys" : "Nudge key", frames != 0 ? "graph.nudge.time:" : "graph.nudge.value:", std::move(changed)); }
    refresh();
    return true;
}
