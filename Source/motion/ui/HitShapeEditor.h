#pragma once

#include "../model/Modulation.h"
#include "../model/SoundHits.h"
#include "PropertyHelp.h"
#include "ScrubField.h"

namespace motion::ui {
// What a Music modulator does at each hit, drawn, with a handle for each part of
// it to pull: how long it rises before the hit, holds at the top and falls after
// or, on Steps, how long each step takes. The one value box is the handle's last
// touched.
class HitShapeEditor final : public juce::Component {
public:
    enum class Part { rise, hold, fall, settle };
    static constexpr int height = 72;

    HitShapeEditor() {
        setName("Hit shape");
        setTitle("Hit shape");
        for (auto& handle : handles) { addAndMakeVisible(handle); }
        field.setFill(osci::Colours::surfaceRaised());
        field.setNoteUnder(*this);
        field.onBegin = [this] { begin(); };
        field.onEnd = [this] { end(); };
        field.onCancel = [this] { if (onCancel) { onCancel(); } };
        field.onChange = [this](double value) { set(part, value); };
        field.onCommit = field.onChange;
        addAndMakeVisible(field);
        choose(Part::fall);
    }

    // A gesture is one undo step: begin, any number of changes, then end or cancel.
    std::function<void()> onBegin, onEnd, onCancel;
    std::function<void(Part, double)> onChange;

    // `other`: another modulator's shape, rather than this one changed.
    void show(const Modulation& next, bool other) {
        const auto swapped = other || next.follows != shape.follows;
        shape = next;
        const auto steps = shape.follows == MusicFollows::steps;
        for (auto& handle : handles) { handle.setVisible((handle.part == Part::settle) == steps); }
        if (swapped) { choose(steps ? Part::settle : Part::fall); }
        field.setValue(valueOf(part));
        if (swapped) {
            glide.reset();
            seconds = fitting();
        } else if (!isEditing()) {
            zoomOut();
        }
        place();
    }
    bool isEditing() const { return dragged || field.isEditing(); }

    void resized() override {
        field.setBounds(getWidth() - fieldWidth - 3, 3, fieldWidth, 19);
        place();
    }

    void paint(juce::Graphics& g) override {
        const auto area = getLocalBounds().toFloat();
        style::fillWell(g, area);
        g.setFont(style::caption());
        g.setColour(osci::Colours::textMuted());
        g.drawText(nameOf(part), field.getBounds().withX(hitAt + 14).withRight(field.getX() - 5), juce::Justification::centredRight, false);
        g.drawText("Hit", juce::Rectangle<int>(hitAt - 20, 4, 40, 14), juce::Justification::centred, false);
        g.setColour(juce::Colours::white.withAlpha(.35f));
        g.fillRect(juce::Rectangle<float>(static_cast<float>(hitAt), 19, 1, static_cast<float>(foot - 19)));
        // Time, either side of it.
        g.setColour(juce::Colours::white.withAlpha(.28f));
        const auto across = perSecond();
        const auto every = tick(across);
        for (auto time = -std::floor(hitAt / across / every) * every; xOf(time) < area.getRight() - 3; time += every) {
            if (xOf(time) > 3) { g.fillRect(juce::Rectangle<float>(std::floor(xOf(time)), static_cast<float>(foot + 4), 1, 3)); }
        }
        juce::Graphics::ScopedSaveState state(g);
        g.reduceClipRegion(getLocalBounds());
        juce::Path path;
        path.startNewSubPath(0, yOf(levelAt((0 - static_cast<double>(hitAt)) / across)));
        // Its corners by themselves, so they stay sharp between two steps along.
        std::vector<std::pair<double, double>> corners {{0, 0}, {shape.settle, 1}};
        if (shape.follows != MusicFollows::steps) {
            corners = {{-shape.rise, 0}, {0, 1}, {shape.hold, 1}, {shape.hold + shape.fall, 0}};
        }
        auto corner = corners.begin();
        for (auto x = .5f; x <= area.getWidth(); x += .5f) {
            const auto time = (x - hitAt) / across;
            for (; corner != corners.end() && corner->first <= time; ++corner) { path.lineTo(xOf(corner->first), yOf(corner->second)); }
            path.lineTo(x, yOf(levelAt(time)));
        }
        g.setColour(style::key());
        g.strokePath(path, juce::PathStrokeType(1.6f, juce::PathStrokeType::mitered, juce::PathStrokeType::rounded));
    }

    static const PropertySpec& specOf(Part which) {
        static const std::array<PropertySpec, 4> specs {{{"rise", "Rise", "", "", 0, 5, 0, .01, 2, "s"}, {"hold", "Hold", "", "", 0, 5, 0, .01, 2, "s"},
            {"fall", "Fall", "", "", .02, 10, .28, .01, 2, "s"}, {"step.settle", "Settles in", "", "", 0, 5, .15, .01, 2, "s"}}};
        return specs[static_cast<std::size_t>(which)];
    }
    static juce::String nameOf(Part which) { return juce::String(specOf(which).label.data(), specOf(which).label.size()); }

private:
    // A part's dot, over a wider place to take hold of it.
    class Handle final : public juce::Component, public juce::SettableTooltipClient {
    public:
        Handle(HitShapeEditor& editor, Part which) : part(which), owner(editor) {
            // An odd size, so its middle is the middle of a pixel, as the line's is.
            setSize(25, 25);
            setName((which == Part::settle ? "Step " : "Hit ") + nameOf(which).toLowerCase() + " handle");
            setTitle(nameOf(which));
            setWantsKeyboardFocus(true);
            setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
            setTooltip(which == Part::rise ? "Rise: drag left to start before the hit and land on it. Live sound has none: its hits aren't known before they happen"
                : which == Part::hold ? "Hold: drag right to stay at the top"
                : which == Part::fall ? "Fall: how long each hit takes to fall away"
                                      : "Settles in: how long each step takes. At the line it's straight there");
        }
        const Part part;

        // Where two are close, the nearer has it.
        bool hitTest(int x, int y) override {
            const auto at = juce::Point<int>(x, y) + getPosition();
            const auto away = [at](const Handle& handle) { return handle.getBounds().getCentre().getDistanceSquaredFrom(at); };
            return std::none_of(owner.handles.begin(), owner.handles.end(), [&](const Handle& other) { return &other != this && other.isVisible() && away(other) < away(*this); });
        }
        void paint(juce::Graphics& g) override {
            const auto centre = getLocalBounds().toFloat().getCentre();
            const auto lit = osci::HoverFade::amount(*this, isMouseOverOrDragging() || dragging, 0);
            const auto dot = [&](float across) { return juce::Rectangle<float>(across, across).withCentre(centre); };
            g.setColour(style::key().withAlpha(.22f * lit));
            g.fillEllipse(dot(14));
            g.setColour(osci::Colours::veryDark().interpolatedWith(style::key(), lit));
            g.fillEllipse(dot(8));
            g.setColour(style::key());
            g.drawEllipse(dot(6.5f), 1.5f);
            if (hasKeyboardFocus(false)) {
                g.setColour(style::accent().withAlpha(.8f));
                g.drawEllipse(dot(15), 1);
            }
        }
        void mouseEnter(const juce::MouseEvent&) override { repaint(); }
        void mouseExit(const juce::MouseEvent&) override {
            touched = false;
            repaint();
        }
        // Once it's been taken hold of, its words would only cover its number.
        juce::String getTooltip() override { return touched ? juce::String() : juce::SettableTooltipClient::getTooltip(); }
        void focusGained(FocusChangeType) override {
            owner.choose(part);
            repaint();
        }
        void focusLost(FocusChangeType) override { repaint(); }
        void mouseDown(const juce::MouseEvent& event) override {
            if (!event.mods.isLeftButtonDown()) { return; }
            owner.choose(part);
            touched = true;
            value = owner.valueOf(part);
            lastX = event.getScreenPosition().x;
            abandoned = false;
        }
        void mouseDrag(const juce::MouseEvent& event) override {
            if (!event.mods.isLeftButtonDown() || abandoned || (!dragging && !event.mouseWasDraggedSinceMouseDown())) { return; }
            if (!dragging) {
                dragging = true;
                owner.dragged = true;
                owner.begin();
            }
            const auto x = event.getScreenPosition().x;
            const auto moved = (x - lastX) * (part == Part::rise ? -1.0 : 1.0) * (event.mods.isShiftDown() ? .1 : 1.0);
            lastX = x;
            // Kept as it is past either end, so it comes back with the pointer.
            value += moved / owner.perSecond();
            owner.set(part, specOf(part).clamp(std::round(value * 100) / 100));
        }
        void mouseUp(const juce::MouseEvent&) override {
            if (!dragging) { return; }
            finish();
            owner.end();
        }
        void mouseDoubleClick(const juce::MouseEvent&) override { owner.field.beginTyping(); }
        bool keyPressed(const juce::KeyPress& key) override {
            if (key == juce::KeyPress::escapeKey && dragging) {
                abandoned = true;
                finish();
                if (owner.onCancel) { owner.onCancel(); }
                return true;
            }
            if (key == juce::KeyPress::returnKey) {
                owner.field.beginTyping();
                return true;
            }
            const auto code = key.getKeyCode();
            if (code != juce::KeyPress::leftKey && code != juce::KeyPress::rightKey) { return false; }
            const auto way = (code == juce::KeyPress::rightKey) == (part != Part::rise) ? 1.0 : -1.0;
            owner.set(part, specOf(part).clamp(std::round((owner.valueOf(part) + way * (key.getModifiers().isShiftDown() ? .1 : .01)) * 100) / 100));
            return true;
        }

    private:
        void finish() {
            dragging = false;
            owner.dragged = false;
            repaint();
        }
        HitShapeEditor& owner;
        double value = 0;
        int lastX = 0;
        bool dragging = false, abandoned = false, touched = false;
    };

    void begin() {
        glide.reset();
        if (onBegin) { onBegin(); }
    }
    void end() {
        if (onEnd) { onEnd(); }
        zoomOut();
    }
    void set(Part which, double value) {
        if (valueOf(which) == value) { return; }
        part = which;
        valueOf(which) = value;
        field.setValue(value);
        if (onChange) { onChange(which, value); }
        if (!isEditing()) { zoomOut(); }
        place();
    }
    void choose(Part which) {
        if (field.isEditing() && which != part) { return; }
        part = which;
        field.setSpec(specOf(which));
        field.setName((which == Part::settle ? "Step " : "Hit ") + nameOf(which).toLowerCase());
        field.setTitle(field.getName());
        field.setTooltip(propertyHelp(specOf(which).id));
        field.setValue(valueOf(which));
        repaint();
    }
    double& valueOf(Part which) { return which == Part::rise ? shape.rise : which == Part::hold ? shape.hold : which == Part::fall ? shape.fall : shape.settle; }

    double levelAt(double since) const {
        return shape.follows == MusicFollows::steps ? sound::stepAt(since, shape.settle) : sound::HitShape {shape.rise, shape.hold, shape.fall, shape.even}.at(since);
    }
    double perSecond() const { return std::max(1.0, static_cast<double>(getWidth() - hitAt)) / seconds; }
    float xOf(double since) const { return static_cast<float>(hitAt + .5 + since * perSecond()); }
    static float yOf(double level) { return static_cast<float>(foot + .5 - level * (foot - top)); }
    static double tick(double across) {
        for (const auto every : {.1, .2, .5, 1.0}) { if (every * across >= 20) { return every; } }
        return 2;
    }
    // How many seconds after the hit fit all of it, with room to pull it further.
    double fitting() const {
        const auto steps = shape.follows == MusicFollows::steps;
        const auto after = steps ? shape.settle : shape.hold + shape.fall, before = steps ? 0.0 : shape.rise;
        const auto width = std::max(1, getWidth() - hitAt);
        for (const auto most : {.5, 1.0, 2.0, 5.0, 10.0}) {
            if (most * .92 >= after && most * (hitAt - 8) / width >= before) { return most; }
        }
        return 20;
    }
    // To that, once it's let go: never under the pointer.
    void zoomOut() {
        const auto wanted = fitting();
        if (wanted == (glide.has_value() ? zoomTo : seconds)) { return; }
        zoomFrom = seconds;
        zoomTo = wanted;
        zoomStart = style::animationClock();
        if (osci::reduceMotion() || !isShowing()) {
            glide.reset();
            seconds = wanted;
            place();
            return;
        }
        glide.emplace(this, [this] {
            const auto gone = std::min(1.0, (style::animationClock() - zoomStart) / 180);
            const auto eased = 1 - std::pow(1 - gone, 3);
            seconds = zoomFrom * std::pow(zoomTo / zoomFrom, eased);
            place();
            if (gone >= 1) {
                seconds = zoomTo;
                place();
                glide.reset();
            }
        });
    }
    void place() {
        for (auto& handle : handles) {
            const auto time = handle.part == Part::rise ? -shape.rise : handle.part == Part::hold ? shape.hold : handle.part == Part::fall ? shape.hold + shape.fall : shape.settle;
            const auto up = handle.part == Part::hold || handle.part == Part::settle;
            const auto x = juce::jlimit(4.0f, static_cast<float>(std::max(8, getWidth() - 4)), xOf(time));
            handle.setCentrePosition(static_cast<int>(std::floor(x)), up ? top : foot);
        }
        repaint();
    }

    static constexpr int hitAt = 48, top = 27, foot = 62, fieldWidth = 51;
    Modulation shape;
    Part part = Part::fall;
    bool dragged = false;
    double seconds = .5, zoomFrom = .5, zoomTo = .5, zoomStart = 0;
    ScrubField field;
    std::array<Handle, 4> handles {{{*this, Part::rise}, {*this, Part::hold}, {*this, Part::fall}, {*this, Part::settle}}};
    std::optional<juce::VBlankAttachment> glide;
};
}
