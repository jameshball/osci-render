#pragma once

#include "MotionIcons.h"
#include <functional>
#include <optional>
#include <vector>

namespace motion::ui {
// What a field has to say about what was typed in it: that it went to the
// nearest it can be (clamped), why it can't be read or used (refused), or what
// it would mean, with ways to go on (a question).
struct Remark {
    enum class Kind { clamped, refused, question };
    struct Choice {
        juce::String label;
        // Without it, the old value comes back.
        std::function<juce::Result()> act;
    };
    Kind kind = Kind::refused;
    juce::String words;
    std::vector<Choice> choices;

    static Remark clamped(juce::String words) { return {Kind::clamped, std::move(words), {}}; }
    static Remark refused(juce::String words) { return {Kind::refused, std::move(words), {}}; }
    // What the project said, without a sentence's full stop.
    static Remark failed(const juce::Result& result) { return refused(result.getErrorMessage().trimCharactersAtEnd(".")); }
};

// Says a field's Remark by the field itself. In a panel whose rows can move
// (style::Unfold) it is right under the field and what is below slides down to
// make room; anywhere else (the transport, a sheet, a popover) it is in a box
// just above the field, over what is there. The field keeps what was typed,
// outlined, until it is put right or withdrawn; a clamped one is only quiet
// words, which go by themselves.
class FieldNote final : private juce::Timer {
public:
    explicit FieldNote(juce::Component& typedIn) : field(typedIn), under(&typedIn) {}
    ~FieldNote() override {
        std::erase(said(), this);
        if (room != nullptr && view != nullptr) { room->forget(*view); }
    }

    // Puts the old value back, when the note goes without the field being
    // answered (something else was selected, the project changed).
    std::function<void()> onWithdraw;
    // Outlines the field (none: as it was), for one whose text editor doesn't
    // fill it.
    std::function<void(std::optional<juce::Colour>)> onOutline;
    // What it goes under, when that isn't the field (one laid over a picture).
    void setUnder(juce::Component& component) { under = &component; }

    void say(Remark next, juce::TextEditor* editor = nullptr) {
        const auto kept = remark.has_value() && !calmed && remark->kind == next.kind && remark->words == next.words;
        remark = std::move(next);
        calmed = false;
        outline(editor);
        // The same again stays as it is.
        if (kept) { return; }
        if (std::find(said().begin(), said().end(), this) == said().end()) { said().push_back(this); }
        whenReleased([this] { show(); });
    }
    // What was refused is being typed again: it stops insisting.
    void calm() {
        if (!refusing() || calmed) { return; }
        calmed = true;
        outline(nullptr);
        if (view != nullptr) { view->setCalm(true); }
    }
    // Answered: it goes.
    void clear() {
        if (!remark.has_value()) { return; }
        remark.reset();
        outline(nullptr);
        std::erase(said(), this);
        whenReleased([this] { hide(); });
    }
    void withdraw() {
        if (refusing() && onWithdraw) { onWithdraw(); }
        clear();
    }
    // Every note within `area`.
    static void withdrawIn(juce::Component& area) {
        for (auto* note : std::vector<FieldNote*>(said())) {
            const auto still = std::find(said().begin(), said().end(), note) != said().end();
            if (still && (note->shownIn(area) || area.isParentOf(&note->field))) { note->withdraw(); }
        }
    }

    bool saying() const { return remark.has_value(); }
    bool refusing() const { return remark.has_value() && remark->kind != Remark::Kind::clamped; }
    bool asking() const { return remark.has_value() && remark->kind == Remark::Kind::question; }
    // Moves the keys to a question's first choice.
    bool focusChoice() { return asking() && view != nullptr && view->isShowing() && view->focusChoice(0); }

private:
    static constexpr double fadeTime = 90.0;
    static constexpr int clampedFor = 4000, line = 16, iconRoom = 18, inset = 5;

    class View final : public juce::Component {
    public:
        explicit View(FieldNote& note) : owner(note) {
            setName("Field message");
            setInterceptsMouseClicks(false, true);
        }
        void set(const Remark& remark, bool floats) {
            kind = remark.kind;
            text = remark.words;
            floating = floats;
            calm = false;
            setTitle(text);
            choices.clear();
            for (std::size_t index = 0; index < remark.choices.size(); ++index) {
                auto button = std::make_unique<Choice>(*this, index);
                button->setButtonText(remark.choices[index].label);
                button->setName(remark.choices[index].label);
                if (index == 0) {
                    // As light on the panel as a strip's buttons are on it.
                    button->setColour(juce::TextButton::buttonColourId, osci::Colours::surfaceRaised().interpolatedWith(juce::Colours::white, .08f));
                } else {
                    motion::style::makeQuiet(*button);
                    button->setColour(juce::TextButton::textColourOffId, osci::Colours::text());
                }
                button->onClick = [this, index] { owner.choose(index); };
                addAndMakeVisible(*button);
                choices.push_back(std::move(button));
            }
            repaint();
        }
        void setCalm(bool value) {
            calm = value;
            repaint();
        }
        bool focusChoice(std::size_t index) {
            if (index >= choices.size()) { return false; }
            choices[index]->grabKeyboardFocus();
            return true;
        }

        // Under `below`, for a field at `box`, in a panel `width` wide: its
        // height and the space over and under it.
        int arrange(juce::Rectangle<int> box, juce::Rectangle<int> below, int width) {
            const auto right = width - 2 * motion::style::padding, left = motion::style::padding;
            const auto icon = kind == Remark::Kind::clamped ? 0 : iconRoom;
            const auto wanted = widthOf(text);
            auto x = box.getX() + inset;
            if (icon == 0) {
                // A clamped value's words end where the value does.
                x = std::max(left, box.getRight() - inset - wanted);
            } else if (x + icon + wanted > right) {
                // As far left as it takes to end where the values do.
                x = std::max(left + inset, right - icon - wanted);
            }
            const auto room = std::max(40, (icon == 0 ? std::max(box.getRight() - inset, x + 40) : right) - x - icon);
            lines = wrap(text, room);
            words = {icon, 0, room, lines.size() * line};
            auto height = words.getHeight();
            const auto gap = choices.empty() ? motion::style::gap : 6;
            if (!choices.empty()) {
                height += 6;
                auto across = icon;
                for (auto& choice : choices) {
                    const auto needs = widthOf(choice->getButtonText()) + (across == icon ? 20 : 16);
                    if (across > icon && across + needs > right - x) {
                        across = icon;
                        height += motion::style::controlHeight + 2;
                    }
                    choice->setBounds(across, height, std::min(needs, right - x - icon), motion::style::controlHeight);
                    across += needs + motion::style::gap;
                }
                height += motion::style::controlHeight;
            }
            setBounds(x, below.getBottom() + gap, std::max(words.getRight(), right - x), height);
            return gap + height + (choices.empty() ? 0 : 2);
        }
        // In a box over the field at `box`, or under it where there is no
        // room above, within `area`.
        void floatBy(juce::Rectangle<int> box, juce::Rectangle<int> area) {
            const auto room = std::min(300, area.getWidth() - 2 * (edge + motion::style::padding) - 20);
            lines = wrap(text, room);
            auto widest = 0;
            for (const auto& each : lines) { widest = std::max(widest, widthOf(each)); }
            auto frame = juce::Rectangle<int>(box.getX(), 0, widest + 20, lines.size() * line + 16);
            above = box.getY() - pointer - frame.getHeight() >= area.getY() + motion::style::gap;
            frame.setY(above ? box.getY() - pointer - frame.getHeight() : box.getBottom() + pointer);
            frame.setX(juce::jlimit(area.getX() + motion::style::padding, std::max(area.getX() + motion::style::padding, area.getRight() - motion::style::padding - frame.getWidth()), frame.getX()));
            const auto bounds = frame.expanded(edge);
            setBounds(bounds);
            tip = juce::jlimit(frame.getX() + 14, frame.getRight() - 14, box.getX() + std::min(28, box.getWidth() / 2)) - bounds.getX();
            words = frame.reduced(10, 8) - bounds.getPosition();
        }

        void paint(juce::Graphics& g) override {
            if (floating) { paintBox(g); }
            if (!floating && kind != Remark::Kind::clamped) {
                const auto refused = kind == Remark::Kind::refused;
                motion::icons::draw(g, refused ? motion::icons::Icon::error : motion::icons::Icon::warning, juce::Rectangle<float>(0, 1, motion::style::iconSmall, motion::style::iconSmall), calm ? osci::Colours::textMuted() : colourOf(kind), motion::style::iconSmall);
            }
            g.setFont(motion::style::body());
            g.setColour(calm || kind == Remark::Kind::clamped ? osci::Colours::textMuted() : osci::Colours::text());
            auto area = words;
            for (const auto& each : lines) { g.drawText(each, area.removeFromTop(line), kind == Remark::Kind::clamped && !floating ? juce::Justification::centredRight : juce::Justification::centredLeft, false); }
        }
        std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override { return std::make_unique<juce::AccessibilityHandler>(*this, juce::AccessibilityRole::staticText); }

        static juce::Colour colourOf(Remark::Kind kind) { return kind == Remark::Kind::question ? osci::Colours::warning() : osci::Colours::danger(); }

    private:
        class Choice final : public juce::TextButton {
        public:
            Choice(View& view, std::size_t place) : owner(view), index(place) { setMouseClickGrabsKeyboardFocus(false); }
            bool keyPressed(const juce::KeyPress& key) override {
                if (key == juce::KeyPress::escapeKey) {
                    owner.owner.withdraw();
                    return true;
                }
                if (key.getKeyCode() == juce::KeyPress::tabKey) {
                    owner.step(index, !key.getModifiers().isShiftDown());
                    return true;
                }
                return juce::TextButton::keyPressed(key);
            }

        private:
            View& owner;
            const std::size_t index;
        };

        // Tab goes through the choices and on from the field; back from the
        // first, to what was typed.
        void step(std::size_t from, bool forward) {
            if (forward) {
                if (!focusChoice(from + 1)) { owner.field.moveKeyboardFocusToSibling(true); }
            } else if (from > 0) {
                focusChoice(from - 1);
            } else if (owner.typed != nullptr) {
                owner.typed->grabKeyboardFocus();
            }
        }
        void paintBox(juce::Graphics& g) {
            juce::Path shape;
            const auto frame = words.expanded(10, 8).toFloat();
            const auto x = static_cast<float>(tip), y = above ? frame.getBottom() : frame.getY(), out = above ? 5.0f : -5.0f;
            shape.addRoundedRectangle(frame.reduced(.5f), motion::style::radiusPanel);
            juce::Path point;
            point.addTriangle(x - 6, y - (above ? 1.0f : -1.0f), x + 6, y - (above ? 1.0f : -1.0f), x, y + out);
            juce::DropShadow(juce::Colours::black.withAlpha(.5f), 14, {0, 4}).drawForPath(g, shape);
            const auto edgeColour = kind == Remark::Kind::clamped || calm ? osci::Colours::surfaceRaised().interpolatedWith(juce::Colours::white, .12f) : osci::Colours::surfaceRaised().interpolatedWith(colourOf(kind), .6f);
            g.setColour(edgeColour);
            g.fillPath(point);
            g.setColour(osci::Colours::surfaceRaised());
            g.fillPath(shape);
            g.setColour(edgeColour);
            g.strokePath(shape, juce::PathStrokeType(1.0f));
            // The point is one with the box: its fill runs on over the edge.
            juce::Path inner;
            inner.addTriangle(x - 6, y - (above ? 2.5f : -2.5f), x + 6, y - (above ? 2.5f : -2.5f), x, y + out - (above ? 1.5f : -1.5f));
            g.setColour(osci::Colours::surfaceRaised());
            g.fillPath(inner);
        }
        static int widthOf(const juce::String& words) { return juce::roundToInt(std::ceil(juce::TextLayout::getStringWidth(motion::style::body(), words))) + 1; }
        static juce::StringArray wrap(const juce::String& text, int width) {
            juce::StringArray result;
            for (const auto& word : juce::StringArray::fromTokens(text, " ", {})) {
                const auto joined = result.isEmpty() ? word : result[result.size() - 1] + " " + word;
                if (result.isEmpty() || widthOf(joined) > width) { result.add(word); } else { result.set(result.size() - 1, joined); }
            }
            return result;
        }

        static constexpr int edge = 20, pointer = 11;
        FieldNote& owner;
        Remark::Kind kind = Remark::Kind::refused;
        juce::String text;
        juce::StringArray lines;
        juce::Rectangle<int> words;
        std::vector<std::unique_ptr<Choice>> choices;
        int tip = 0;
        bool floating = false, above = true, calm = false;
    };

    // While it shows: it keeps by its field, and goes once the field is out
    // of sight or, refused, once somewhere else is pressed.
    class Watch final : public juce::ComponentMovementWatcher, private juce::MouseListener {
    public:
        explicit Watch(FieldNote& note) : juce::ComponentMovementWatcher(&note.field), owner(note) { juce::Desktop::getInstance().addGlobalMouseListener(this); }
        ~Watch() override { juce::Desktop::getInstance().removeGlobalMouseListener(this); }
        void componentMovedOrResized(bool, bool) override { if (owner.room == nullptr) { owner.place(); } }
        void componentPeerChanged() override {}
        void componentVisibilityChanged() override { if (!owner.field.isShowing()) { later([](FieldNote& note) { if (!note.field.isShowing()) { note.withdraw(); } }); } }

    private:
        void mouseDown(const juce::MouseEvent& event) override {
            const auto inside = [&event](juce::Component& component) { return &component == event.eventComponent || component.isParentOf(event.eventComponent); };
            if (!owner.remark.has_value() || owner.remark->kind != Remark::Kind::refused || owner.calmed || inside(owner.field) || (owner.view != nullptr && inside(*owner.view))) { return; }
            later([](FieldNote& note) { if (note.refusing() && !note.calmed) { note.withdraw(); } });
        }
        void later(std::function<void(FieldNote&)> act) {
            juce::MessageManager::callAsync([note = juce::WeakReference<FieldNote>(&owner), act = std::move(act)] { if (note != nullptr) { act(*note); } });
        }
        FieldNote& owner;
    };

    static std::vector<FieldNote*>& said() {
        static std::vector<FieldNote*> notes;
        return notes;
    }
    bool shownIn(juce::Component& area) const { return view != nullptr && area.isParentOf(view.get()); }

    void show() {
        if (!remark.has_value()) { return; }
        auto* unfold = motion::style::Unfold::around(field);
        // One at a time in a panel: another field's goes, its value back.
        for (auto* other : std::vector<FieldNote*>(said())) {
            if (other != this && unfold != nullptr && other->room == unfold) { other->withdraw(); }
        }
        fade.reset();
        if (view == nullptr) { view = std::make_unique<View>(*this); }
        view->set(*remark, unfold == nullptr);
        view->setCalm(calmed);
        room = unfold;
        if (unfold != nullptr) {
            unfold->open(*under, *view, [this](juce::Point<int> at, int width) {
                return view->arrange(field.getLocalBounds() + at + under->getLocalPoint(&field, juce::Point<int>()), under->getLocalBounds() + at, width);
            });
        } else {
            auto* host = field.findParentComponentOfClass<juce::AudioProcessorEditor>();
            auto& top = host != nullptr ? *static_cast<juce::Component*>(host) : *field.getTopLevelComponent();
            const auto arriving = view->getParentComponent() != &top || !view->isVisible();
            top.addAndMakeVisible(*view);
            view->setAlwaysOnTop(true);
            place();
            if (arriving) { motion::style::enter(*view, {0.0f, 4.0f}); }
        }
        if (watch == nullptr) { watch = std::make_unique<Watch>(*this); }
        if (remark->kind == Remark::Kind::clamped) { startTimer(clampedFor); }
        juce::AccessibilityHandler::postAnnouncement(remark->words, juce::AccessibilityHandler::AnnouncementPriority::medium);
    }
    void place() {
        auto* parent = view != nullptr ? view->getParentComponent() : nullptr;
        if (parent == nullptr) { return; }
        view->floatBy(parent->getLocalArea(&field, field.getLocalBounds()), parent->getLocalBounds());
        view->repaint();
    }
    void hide() {
        if (remark.has_value() || view == nullptr) { return; }
        watch.reset();
        if (view->hasKeyboardFocus(true)) { field.grabKeyboardFocus(); }
        if (room != nullptr) {
            room->close(*view);
            return;
        }
        if (osci::reduceMotion() || !view->isShowing()) {
            view->setVisible(false);
            return;
        }
        fade.emplace(view.get(), [this, from = motion::style::animationClock()] {
            const auto left = 1.0 - (motion::style::animationClock() - from) / fadeTime;
            view->setAlpha(static_cast<float>(std::max(0.0, left)));
            if (left <= 0.0) {
                view->setVisible(false);
                fade.reset();
            }
        });
    }

    void choose(std::size_t index) {
        if (!remark.has_value() || index >= remark->choices.size()) { return; }
        const auto act = remark->choices[index].act;
        const juce::WeakReference<FieldNote> self(this);
        const juce::Component::SafePointer<juce::TextEditor> editor(typed);
        const auto done = act != nullptr ? act() : juce::Result::ok();
        if (self == nullptr) { return; }
        if (done.failed() && editor != nullptr) { say(Remark::failed(done), editor); } else { withdraw(); }
    }

    // The thin outline round what was typed, instead of the field's own.
    void outline(juce::TextEditor* editor) {
        const auto insists = refusing() && !calmed;
        const auto over = [&](juce::Colour fill) { return fill.interpolatedWith(View::colourOf(remark->kind), remark->kind == Remark::Kind::question ? .65f : .7f); };
        if (onOutline) {
            onOutline(insists ? std::optional(over(osci::Colours::veryDark())) : std::nullopt);
            typed = editor;
            return;
        }
        if (typed != nullptr) {
            typed->setColour(juce::TextEditor::outlineColourId, usual.first);
            typed->setColour(juce::TextEditor::focusedOutlineColourId, usual.second);
        }
        typed = insists ? editor : nullptr;
        if (typed == nullptr) { return; }
        usual = {typed->findColour(juce::TextEditor::outlineColourId), typed->findColour(juce::TextEditor::focusedOutlineColourId)};
        const auto colour = over(typed->findColour(juce::TextEditor::backgroundColourId));
        for (const auto id : {juce::TextEditor::outlineColourId, juce::TextEditor::focusedOutlineColourId}) { typed->setColour(id, colour); }
    }

    // Nothing moves under a press: a click that left the field lands where it
    // was aimed, and a double-click's second one too.
    void whenReleased(std::function<void()> act) {
        waiting = nullptr;
        stopTimer();
        if (!juce::ModifierKeys::getCurrentModifiers().isAnyMouseButtonDown()) {
            act();
            return;
        }
        waiting = std::move(act);
        startTimer(20);
        released = 0;
    }
    void timerCallback() override {
        if (waiting == nullptr) {
            // Quiet words, read by now.
            stopTimer();
            clear();
            return;
        }
        const auto now = juce::Time::getMillisecondCounterHiRes();
        if (juce::ModifierKeys::getCurrentModifiers().isAnyMouseButtonDown()) {
            released = 0;
        } else if (released == 0) {
            released = now;
        } else if (now - released > 300) {
            stopTimer();
            std::exchange(waiting, nullptr)();
        }
    }

    juce::Component& field;
    juce::Component* under;
    std::optional<Remark> remark;
    std::unique_ptr<View> view;
    std::unique_ptr<Watch> watch;
    juce::WeakReference<motion::style::Unfold> room;
    std::optional<juce::VBlankAttachment> fade;
    juce::Component::SafePointer<juce::TextEditor> typed;
    std::pair<juce::Colour, juce::Colour> usual;
    std::function<void()> waiting;
    double released = 0;
    bool calmed = false;
    JUCE_DECLARE_WEAK_REFERENCEABLE(FieldNote)
};
}
