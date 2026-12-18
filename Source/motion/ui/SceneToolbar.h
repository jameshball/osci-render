#pragma once

#include <JuceHeader.h>
#include "MotionIcons.h"
#include "KeyPositions.h"
#include "Flyout.h"

// Blender-style tools inside the Scene: a vertical strip with the transform
// tools, the motion path, free look and framing, and Look through. Rest the
// pointer on it and it widens to name every tool and its key; one ring
// glides to the tool under the pointer.
class MotionSceneToolbar final : public motion::icons::ToolStrip, private juce::Timer {
public:
    using Tool = motion::icons::Button;

    MotionSceneToolbar() {
        setName("Scene tools");
        for (auto* tool : {&move, &rotate, &scale, &anchor, &parts}) { tool->setRadioGroupId(91); tool->setClickingTogglesState(true); }
        path.setClickingTogglesState(true);
        faces.setClickingTogglesState(true);
        faces.setToggleState(true, juce::dontSendNotification);
        // Their names are on the strip: a tooltip says only what a name can't.
        anchor.setTooltip("Drag the point the object rotates and scales about");
        faces.setTooltip("Faces hide the lines behind them");
        fly.setTooltip("Move the mouse to look around, " + motion::ui::keysAtPositions({motion::ui::KeyPosition::w, motion::ui::KeyPosition::a, motion::ui::KeyPosition::s, motion::ui::KeyPosition::d}) + " or the arrows to move, Esc to finish");
        lookThrough.setClickingTogglesState(true);
        // Their tips sit beside the strip, level with the row, so a tip
        // never covers the next tool down.
        for (auto* tool : {&anchor, &faces, &fly, &lookThrough}) { tool->getProperties().set(CustomTooltipWindow::besideProperty, inset + tipGap); }
        for (auto* tool : tools()) {
            tool->iconAtStart = true;
            tool->washOnHover = false;
        }
        setGroups({{&move, &rotate, &scale, &anchor, &parts}, {&path, &faces, &fly, &frame}, {&lookThrough}});
        addMouseListener(this, true);
        lens.onFrame = [this] { lensFrame(); };
    }
    Tool move {"Move tool", motion::icons::Icon::move}, rotate {"Rotate tool", motion::icons::Icon::rotate}, scale {"Scale tool", motion::icons::Icon::scale}, anchor {"Anchor tool", motion::icons::Icon::anchor}, parts {"Pick parts", motion::icons::Icon::parts};
    Tool lookThrough {"Look through camera", motion::icons::Icon::videocam};
    Tool path {"Show motion path", motion::icons::Icon::path}, faces {"Solid view", motion::icons::Icon::solidView}, fly {"Free look", motion::icons::Icon::fly}, frame {"Frame composition selection", motion::icons::Icon::frame};
    // A short Scene keeps only the transform tools.
    void setCompact(bool value) {
        if (compact == value) { return; }
        compact = value;
        for (auto* tool : {&path, &faces, &fly, &frame}) { tool->setVisible(!compact); }
        place(anchorPoint);
    }
    int fullHeight() const {
        const auto camera = lookThrough.isVisible() ? 1 : 0;
        return cell * (9 + camera) + groupGap * (1 + camera) + inset * 2;
    }
    bool compact = false;

    // Puts the strip's panel's top left at `point` in the parent. Widened,
    // the strip also holds the room its shadow needs.
    void place(juce::Point<int> point) {
        anchorPoint = point;
        const auto margin = open > 0.0f ? shadowMargin : 0;
        origin = {margin, margin};
        panelWidth = juce::roundToInt(juce::jmap(open, static_cast<float>(preferredWidth()), static_cast<float>(wideWidth())));
        setBounds(point.x - margin, point.y - margin, panelWidth + 2 * margin, preferredHeight() + 2 * margin);
        resized();
        if (onPlaced) { onPlaced(); }
    }
    // Called whenever it moves or widens, for what opens beside it.
    std::function<void()> onPlaced;
    // Where the panel ends now, widened or not, in the parent.
    int currentRight() const { return anchorPoint.x + panelWidth; }
    // Where the panel ends at rest: what the Scene keeps clear of.
    int restingRight() const { return anchorPoint.x + preferredWidth(); }
    // How far it has widened, from 0 to 1.
    float openness() const { return open; }
    // A tool's key, as its row shows it ("" for none).
    juce::String keyFor(const juce::Button& tool) const {
        for (const auto& [named, name] : names) {
            if (named == &tool) { return name.second; }
        }
        return {};
    }

    // An open strip also takes the gap before the flyout beside it, so it
    // still hears the pointer leave from there.
    bool hitTest(int x, int y) override { return panel().contains(x, y) || (wanted && gap().contains(x, y)); }
    void resized() override {
        across = panelWidth - 2 * inset;
        ToolStrip::resized();
    }
    void paint(juce::Graphics& g) override {
        const auto bounds = panel().toFloat();
        if (open > 0.0f) { paintShadow(g); }
        motion::style::fillFloatingPanel(g, bounds, osci::Colours::veryDark());
        g.setColour(motion::style::hairline());
        for (const auto at : separators) { g.fillRect(bounds.getX() + inset + 4.0f, bounds.getY() + static_cast<float>(at), bounds.getWidth() - 2.0f * inset - 8.0f, 1.0f); }
    }
    // The ring, then the names over everything.
    void paintOverChildren(juce::Graphics& g) override {
        const auto bounds = panel();
        g.reduceClipRegion(bounds.reduced(1));
        // Only its height glides: its width follows the strip's.
        if (lens.alpha() > 0.0f) { motion::style::paintLens(g, lensArea(), lens.alpha()); }
        if (open <= 0.0f) { return; }
        int row = 0;
        for (auto* tool : tools()) {
            if (!tool->isVisible()) { continue; }
            const auto& label = labels[static_cast<size_t>(row++)];
            if (label.alpha <= 0.0f) { continue; }
            const auto& name = names.at(tool);
            // Laid out at the full width, so the edge uncovers them.
            auto text = tool->getBounds().withWidth(wideWidth() - 2 * inset).withTrimmedLeft(cell + nameGap).withTrimmedRight(keysInset).toFloat().translated(label.shift, 0.0f);
            const auto on = tool->getToggleState();
            const auto enabled = tool->isEnabled() ? 1.0f : .35f;
            const auto nameColour = on ? juce::Colours::white : Tool::idle().interpolatedWith(osci::Colours::text(), tool->hover());
            g.setColour(nameColour.withMultipliedAlpha(label.alpha * enabled));
            g.setFont(motion::style::body());
            g.drawText(name.first, text, juce::Justification::centredLeft, false);
            const auto keysColour = on ? juce::Colours::white.withAlpha(.62f) : osci::Colours::textSubtle().interpolatedWith(osci::Colours::textMuted(), tool->hover());
            g.setColour(keysColour.withMultipliedAlpha(label.alpha * enabled));
            g.setFont(motion::style::caption());
            g.drawText(name.second, text, juce::Justification::centredRight, false);
        }
    }

    void mouseEnter(const juce::MouseEvent& event) override { pointerAt(event.getEventRelativeTo(this).getPosition()); }
    void mouseMove(const juce::MouseEvent& event) override { pointerAt(event.getEventRelativeTo(this).getPosition()); }
    void mouseExit(const juce::MouseEvent& event) override { pointerAt(event.getEventRelativeTo(this).getPosition()); }
    // What flies out beside it (how parts are picked) counts as part of it:
    // with the pointer there, an open strip stays open, names and all.
    void keepOpenOver(juce::Component& beside) {
        companion = &beside;
        beside.addMouseListener(this, true);
    }
    ~MotionSceneToolbar() override {
        if (companion != nullptr) { companion->removeMouseListener(this); }
    }

private:
    // Timings and curves as in the mockup (research/mockups/toolbar).
    static constexpr int shadowMargin = 30, nameGap = 4, keysGap = 12, keysInset = 9, tipGap = 8;
    static constexpr double restBeforeOpening = 180.0, restBeforeClosing = 150.0;
    static constexpr double opening = 220.0, closing = 170.0, namesDelay = 60.0, namesStagger = 10.0, namesIn = 160.0, namesOut = 80.0;

    std::array<Tool*, 10> tools() { return {&move, &rotate, &scale, &anchor, &parts, &path, &faces, &fly, &frame, &lookThrough}; }
    juce::Rectangle<int> panel() const { return {origin.x, origin.y, panelWidth, preferredHeight()}; }
    juce::Rectangle<int> flyout() const {
        if (companion == nullptr || !companion->isVisible()) { return {}; }
        return getLocalArea(companion->getParentComponent(), companion->getBounds());
    }
    juce::Rectangle<int> gap() const {
        const auto beside = flyout();
        return beside.isEmpty() ? juce::Rectangle<int>() : beside.withLeft(panel().getRight()).withRight(beside.getX());
    }
    // Measured once: the names never change, and measuring them every frame
    // of the widening costs more than drawing them.
    int wideWidth() const {
        if (!wide.has_value()) {
            float widest = 0.0f;
            for (const auto& [tool, name] : names) {
                const auto keys = juce::TextLayout::getStringWidth(motion::style::caption(), name.second);
                widest = std::max(widest, juce::TextLayout::getStringWidth(motion::style::body(), name.first) + (keys > 0.0f ? keysGap + keys : 0.0f));
            }
            wide = 2 * inset + cell + nameGap + juce::roundToInt(std::ceil(widest)) + keysInset;
        }
        return *wide;
    }
    // The shadow of the widened strip is blurred once and kept. At any width
    // between, its two halves are drawn apart, so a frame only copies it.
    void paintShadow(juce::Graphics& g) {
        const auto full = juce::Rectangle<int>(shadowMargin, shadowMargin, wideWidth(), preferredHeight());
        const auto scale = g.getInternalContext().getPhysicalPixelScaleFactor();
        if (shadow.isNull() || shadowSize != full.getBottomRight() || !juce::approximatelyEqual(shadowScale, scale)) {
            shadowSize = full.getBottomRight();
            shadowScale = scale;
            shadow = juce::Image(juce::Image::ARGB, juce::roundToInt((full.getRight() + shadowMargin) * scale), juce::roundToInt((full.getBottom() + shadowMargin) * scale), true);
            juce::Graphics image(shadow);
            image.addTransform(juce::AffineTransform::scale(scale));
            juce::Path shape;
            shape.addRoundedRectangle(full.toFloat(), motion::style::radiusPanel);
            juce::DropShadow(juce::Colours::black.withAlpha(.45f), 22, {0, 8}).drawForPath(image, shape);
        }
        const auto offset = (origin - juce::Point<int>(shadowMargin, shadowMargin)).toFloat();
        const auto height = static_cast<float>(shadow.getHeight()) / shadowScale;
        // The left half up to the middle of the strip as it is now, then the
        // right half from there.
        const auto middle = static_cast<float>(shadowMargin) + static_cast<float>(panelWidth) / 2.0f;
        const auto cut = static_cast<float>(shadowMargin) + static_cast<float>(full.getWidth()) - static_cast<float>(panelWidth) / 2.0f;
        const auto right = static_cast<float>(shadow.getWidth()) / shadowScale - cut;
        g.setOpacity(open);
        const auto part = [&](float from, float width, float at) {
            juce::Graphics::ScopedSaveState state(g);
            g.reduceClipRegion(juce::Rectangle<float>(offset.x + at, offset.y, width, height).getSmallestIntegerContainer());
            g.drawImageTransformed(shadow, juce::AffineTransform::scale(1.0f / shadowScale).translated(offset.x + at - from, offset.y));
        };
        part(0.0f, middle, 0.0f);
        part(cut, right, middle);
        g.setOpacity(1.0f);
    }

    void pointerAt(juce::Point<int> point) {
        // The flyout beside it, and the gap between them, keep it open (or
        // opening), but never open it: opening moves the flyout away.
        const auto besideIt = flyout().withLeft(panel().getX()).contains(point);
        const auto inside = panel().contains(point) || (besideIt && wanted);
        Tool* over = nullptr;
        if (panel().contains(point)) {
            for (auto* tool : tools()) {
                if (tool->isVisible() && tool->getBounds().contains(point)) { over = tool; }
            }
        }
        // Between tools (the gaps between groups) the ring waits.
        if (over == nullptr && panel().contains(point)) {
            lens.leave(panel());
        } else {
            aimLens(over);
        }
        if (inside == wanted) { return; }
        wanted = inside;
        // Back in while it is still open: no wait.
        if (wanted && open > 0.0f) {
            stopTimer();
            setOpen(true);
            return;
        }
        startTimer(static_cast<int>(wanted ? restBeforeOpening : restBeforeClosing));
    }
    void timerCallback() override {
        stopTimer();
        setOpen(wanted);
    }

    static float clamp01(double value) { return static_cast<float>(juce::jlimit(0.0, 1.0, value)); }
    double now() const { return motion::style::animationClock(); }

    void setOpen(bool shouldOpen) {
        if (shouldOpen == opened && phaseStart > 0.0) { return; }
        opened = shouldOpen;
        phaseStart = now();
        openFrom = open;
        for (auto& label : labels) { label.from = label.alpha; }
        if (shouldOpen) { toFront(false); }
        animate();
    }
    juce::Rectangle<float> lensArea() const {
        const auto bounds = panel().toFloat();
        return {bounds.getX() + inset + 1.0f, bounds.getY() + lens.bounds().getY() + 1.0f, bounds.getWidth() - 2.0f * inset - 2.0f, cell - 2.0f};
    }
    // A frame of the ring repaints only the rows it leaves and enters, not
    // the whole strip and the Scene under its shadow.
    void lensFrame() {
        const auto now = lensArea().getSmallestIntegerContainer().expanded(2);
        repaint(lensPainted.isEmpty() ? now : now.getUnion(lensPainted));
        lensPainted = now;
    }
    // Coming in, the ring appears where the pointer is; between tools it glides.
    void aimLens(Tool* tool) {
        if (tool == nullptr) {
            lens.aim(std::nullopt);
            return;
        }
        lens.aim(juce::Rectangle<float>(0.0f, static_cast<float>(tool->getY() - origin.y), 1.0f, static_cast<float>(cell)));
    }

    void animate() {
        if (!frames.has_value()) { frames.emplace(this, [this] { step(); }); }
        step();
    }
    void step() {
        const auto t = now();
        bool moving = false;
        // The width.
        const auto since = t - phaseStart;
        if (phaseStart > 0.0) {
            if (opened) {
                open = openFrom + (1.0f - openFrom) * openCurve(clamp01(since / opening));
                moving |= since < opening;
            } else {
                open = openFrom * (1.0f - closeCurve(clamp01(since / closing)));
                moving |= since < closing;
            }
        }
        // The names: in one after another, out together.
        for (size_t row = 0; row < labels.size(); ++row) {
            auto& label = labels[row];
            if (opened) {
                const auto delay = namesDelay + namesStagger * static_cast<double>(row);
                const auto fade = clamp01((since - delay) / namesIn);
                label.alpha = label.from + (1.0f - label.from) * easeCurve(fade);
                label.shift = -5.0f * (1.0f - openCurve(clamp01((since - delay) / opening)));
                moving |= since < delay + opening;
            } else {
                const auto fade = clamp01(since / namesOut);
                label.alpha = label.from * (1.0f - fade);
                label.shift = -5.0f * fade;
                moving |= since < namesOut;
            }
        }
        place(anchorPoint);
        repaint();
        if (!moving) { frames.reset(); }
    }

    struct Label { float alpha = 0.0f, from = 0.0f, shift = -5.0f; };
    const std::map<Tool*, std::pair<juce::String, juce::String>> names {
        {&move, {"Move", "G"}}, {&rotate, {"Rotate", "R"}}, {&scale, {"Scale", "S"}}, {&anchor, {"Anchor", "Y"}}, {&parts, {"Pick parts", "Tab"}},
        {&path, {"Motion path", "P"}}, {&faces, {"Solid view", ""}}, {&fly, {"Free look", "N"}}, {&frame, {"Frame selection", "F"}}, {&lookThrough, {"Look through camera", ""}}};
    std::function<float(float)> openCurve = juce::Easings::createCubicBezier(.22f, .8f, .25f, 1.0f);
    std::function<float(float)> closeCurve = juce::Easings::createCubicBezier(.4f, 0.0f, .2f, 1.0f);
    std::function<float(float)> easeCurve = juce::Easings::createEase();
    std::array<Label, 10> labels;
    osci::Glide lens {*this};
    juce::Point<int> anchorPoint;
    int panelWidth = cell + 2 * inset;
    float open = 0.0f, openFrom = 0.0f;
    bool wanted = false, opened = false;
    double phaseStart = 0.0;
    juce::Component::SafePointer<juce::Component> companion;
    std::optional<juce::VBlankAttachment> frames;
    mutable std::optional<int> wide;
    juce::Rectangle<int> lensPainted;
    juce::Image shadow;
    juce::Point<int> shadowSize;
    float shadowScale = 0.0f;
};

// How parts are picked, beside the parts tool while it is on: a box, a
// lasso, or whole separate pieces.
class MotionPartPickToolbar final : public motion::icons::ToolStrip {
public:
    using Tool = motion::icons::Button;

    MotionPartPickToolbar() {
        setName("Part picking");
        horizontal = true;
        for (auto* tool : {&box, &lasso, &connected}) { tool->setRadioGroupId(92); tool->setClickingTogglesState(true); }
        box.setTooltip("Box: drag a rectangle round parts");
        lasso.setTooltip("Lasso: draw round parts");
        connected.setTooltip("Pieces: click to pick a whole piece, such as a letter");
        box.setToggleState(true, juce::dontSendNotification);
        setGroups({{&box, &lasso, &connected}});
        setVisible(false);
    }
    // Out of the strip beside it, as the parts tool turns on and off.
    void setShown(bool shown) { flyout.setShown(shown); }
    void hideNow() { flyout.snapHidden(); }
    Tool box {"Box pick", motion::icons::Icon::box}, lasso {"Lasso pick", motion::icons::Icon::lasso}, connected {"Pick pieces", motion::icons::Icon::connected};

private:
    motion::style::Flyout flyout {*this, motion::style::Flyout::From::left};
};

// The Scope's controls: sharing its picture with other apps (lit while it
// is shared), its settings, then the popout and full screen. Docked, they
// run across the Scope's header on its own fill; on a Scope too narrow for
// its header they float down the picture's top right as the Scene's strip
// does (full screen, the transport takes their place). The canvas is the
// composition's (its Format). Video is made by Export, drawn offline, never
// recorded live.
class MotionScopeToolbar final : public motion::icons::ToolStrip {
public:
    using Tool = motion::icons::Button;

    MotionScopeToolbar() {
        setName("Preview tools");
        textureOutput.setTooltip("Share the Preview's picture with other apps (Syphon on macOS, Spout on Windows)");
        // On or off, as the visualiser has it, for screen readers too.
        textureOutput.setToggleable(true);
        settings.setTooltip("Scope settings: picture, display and jumps");
        popout.setTooltip("Open the Preview in its own window");
        fullScreen.setTooltip("Full screen");
        setGroups({{&textureOutput}, {&settings}, {&popout, &fullScreen}});
    }
    Tool textureOutput {"Share picture", motion::icons::Icon::cast};
    Tool settings {"Scope settings", motion::icons::Icon::settings};
    Tool popout {"Pop out Preview", motion::icons::Icon::openInNew}, fullScreen {"Full screen Preview", motion::icons::Icon::fullscreen};
    void setDocked(bool value) {
        if (docked == value) { return; }
        docked = value;
        horizontal = value;
        resized();
    }
    // How long it runs, docked or floating.
    int extent() const { return horizontal ? preferredWidth() : preferredHeight(); }
    void resized() override {
        ToolStrip::resized();
        if (!docked) { return; }
        // As tall as the header's other controls (the undo buttons, the
        // recording stopwatch).
        for (auto* tool : tools()) {
            if (tool->isVisible()) { tool->setBounds(tool->getX(), 3, cell, getHeight() - 6); }
        }
    }
    void paint(juce::Graphics& g) override {
        if (!docked) {
            ToolStrip::paint(g);
            return;
        }
        // The header shows through; hairlines part the groups.
        g.setColour(motion::style::hairline());
        juce::Component* previous = nullptr;
        for (auto* tool : tools()) {
            if (!tool->isVisible()) { continue; }
            if (previous != nullptr && tool->getX() - previous->getRight() >= groupGap) { g.fillRect(static_cast<float>(previous->getRight() + groupGap / 2), tool->getY() + 4.0f, 1.0f, tool->getHeight() - 8.0f); }
            previous = tool;
        }
    }

private:
    std::array<juce::Component*, 4> tools() { return {&textureOutput, &settings, &popout, &fullScreen}; }
    bool docked = false;
};
