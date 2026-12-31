#pragma once

#include "MotionIcons.h"
#include <algorithm>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace motion::ui {
// Something the person should see, and what kind of thing it is: what they
// asked for failed, something needs them (or changed by itself), an offer they
// may take, or a hint about what they just did.
struct Message {
    enum class Kind { failed, needsYou, offer, hint };

    static Message failed(juce::String text) { return Message(Kind::failed, std::move(text)); }
    static Message needsYou(juce::String text) { return Message(Kind::needsYou, std::move(text)); }
    static Message offer(juce::String text) { return Message(Kind::offer, std::move(text)); }
    static Message hint(juce::String text) { return Message(Kind::hint, std::move(text)); }

    // The part of the text that names a file or a source: stands out, and is
    // shortened in its middle when long.
    Message named(juce::String part) && { name = std::move(part); return std::move(*this); }
    // A button that does what it suggests, and takes it down.
    Message with(juce::String label, std::function<void()> act) && { action = std::move(label); onAction = std::move(act); return std::move(*this); }
    // It goes for good once this is no longer so.
    Message whilst(std::function<bool()> isSo) && { holds = std::move(isSo); return std::move(*this); }
    // What it is about: the next one about the same thing takes its place.
    Message about(juce::String subject) && { key = std::move(subject); return std::move(*this); }
    // Only while this composition is open (0: the main one); it waits
    // otherwise.
    Message within(motion::Id composition) && { scope = composition; return std::move(*this); }
    // Whatever project is open: it is about the computer.
    Message everywhere() && { anyProject = true; return std::move(*this); }
    // An offer's icon: what it is about.
    Message drawn(motion::icons::Icon picture) && { icon = picture; return std::move(*this); }

    bool problem() const { return kind == Kind::failed || kind == Kind::needsYou; }

    Kind kind;
    juce::String text, name, action, key;
    std::function<void()> onAction;
    std::function<bool()> holds;
    std::optional<motion::Id> scope;
    motion::icons::Icon icon = motion::icons::Icon::note;
    bool anyProject = false;
    // From a key, so it is there at once.
    bool quick = false;

private:
    Message(Kind what, juce::String words) : kind(what), text(std::move(words)), key(kind == Kind::hint ? juce::String("hint") : text) {}
};

// What waits to be seen: problems before offers, the newest of each first. A
// hint is only ever said now: it never waits, and anything else takes its
// place.
class MessageQueue {
public:
    struct Entry {
        std::uint64_t id;
        Message message;
    };

    // Said again, word for word, it is the same one, now the newest.
    std::uint64_t add(Message message) {
        const auto same = std::find_if(entries.begin(), entries.end(), [&](const auto& entry) { return entry.message.key == message.key; });
        const auto again = same != entries.end() && same->message.text == message.text && same->message.action == message.action && same->message.kind == message.kind;
        const auto id = again ? same->id : ++lastId;
        if (same != entries.end()) { entries.erase(same); }
        clearHints();
        entries.push_back({id, std::move(message)});
        return id;
    }
    // What this was about has been put right, or answered elsewhere.
    void settle(const juce::String& key) { std::erase_if(entries, [&](const auto& entry) { return entry.message.key == key; }); }
    void remove(std::uint64_t id) { std::erase_if(entries, [id](const auto& entry) { return entry.id == id; }); }
    void clearHints() { std::erase_if(entries, [](const auto& entry) { return entry.message.kind == Message::Kind::hint; }); }
    // Those no longer so go; one about another composition is asked once that
    // is open.
    void check() { std::erase_if(entries, [this](const auto& entry) { return here(entry) && entry.message.holds != nullptr && !entry.message.holds(); }); }
    bool saying(const juce::String& key) const { return std::any_of(entries.begin(), entries.end(), [&](const auto& entry) { return entry.message.key == key; }); }
    // Answered: it goes, with what to do, or nothing if it is no longer so.
    std::function<void()> take(std::uint64_t id) {
        check();
        const auto found = std::find_if(entries.begin(), entries.end(), [id](const auto& entry) { return entry.id == id; });
        if (found == entries.end()) { return nullptr; }
        auto act = std::move(found->message.onAction);
        entries.erase(found);
        return act;
    }

    // Which composition is open.
    void setScope(motion::Id composition) { open = composition; }
    const Entry* first() const {
        const Entry* best = nullptr;
        for (const auto& entry : entries) {
            if (here(entry) && (best == nullptr || rank(entry) <= rank(*best))) { best = &entry; }
        }
        return best;
    }
    // How many more there are after the first.
    int others() const { return std::max(0, static_cast<int>(std::count_if(entries.begin(), entries.end(), [this](const auto& entry) { return here(entry); })) - 1); }
    bool holds(std::uint64_t id) const { return std::any_of(entries.begin(), entries.end(), [&](const auto& entry) { return entry.id == id && here(entry); }); }

private:
    static int rank(const Entry& entry) { return entry.message.problem() ? 0 : entry.message.kind == Message::Kind::offer ? 1 : 2; }
    bool here(const Entry& entry) const { return !entry.message.scope.has_value() || *entry.message.scope == open; }

    std::vector<Entry> entries;
    std::uint64_t lastId = 0;
    motion::Id open = 0;
};

// Under the timeline, which makes room for it at its foot: the first of what
// waits to be seen, on a card as long as its words, with what it suggests and
// the way to close it at their end. This is the room; the card stands in it,
// uncovered as the timeline's foot rises.
class MessageCard final : public juce::Component, private juce::Timer {
public:
    static constexpr int cardHeight = 32, height = motion::style::gap + cardHeight + motion::style::gap;
    // The card starts lower than it comes to rest, past the room's foot.
    static constexpr int below = 4;

    MessageCard() {
        setName("Messages");
        setInterceptsMouseClicks(false, true);
        addChildComponent(card);
    }

    // The room it takes changed: the timeline is laid out again.
    std::function<void()> onRoom;
    // The keyboard was on the card, which has gone.
    std::function<void()> onFocusLeft;

    int room() const { return juce::roundToInt(rise.at(clock())); }
    // A hint is said here only while nothing more is waiting.
    bool freeForHint() const { return !away && (queue.first() == nullptr || queue.first()->message.kind == Message::Kind::hint); }

    void say(Message message) {
        const auto id = queue.add(std::move(message));
        if (shown == id && !leaving) { stress(); }
        review();
    }
    void settle(const juce::String& key) {
        queue.settle(key);
        review();
    }
    void clearHints() {
        queue.clearHints();
        review();
    }
    bool saying(const juce::String& key) const { return queue.saying(key); }
    // Lets go of what is no longer so.
    void check(motion::Id composition) {
        queue.setScope(composition);
        queue.check();
        review();
    }
    // In full screen, which covers this: nothing new comes until it is over.
    void setAway(bool isAway) {
        away = isAway;
        review();
    }

    // The first problem waiting, for full screen to say.
    const MessageQueue::Entry* problem() const {
        const auto* first = queue.first();
        return first != nullptr && first->message.problem() ? first : nullptr;
    }
    // Does what a message suggests, if that still can be done.
    void use(std::uint64_t id) {
        const auto act = queue.take(id);
        answered = true;
        const juce::Component::SafePointer<MessageCard> self(this);
        if (act != nullptr) { act(); }
        if (self != nullptr) { review(); }
    }

    void resized() override { place(); }

private:
    // One of its values on the way to another, from wherever it is.
    struct Glide {
        float from = 0, to = 0;
        double start = 0, time = 0;
        const std::function<float(float)>* curve = nullptr;

        float at(double now) const { return time <= 0 || now >= start + time ? to : from + (to - from) * (*curve)(static_cast<float>(std::max(0.0, now - start) / time)); }
        bool moving(double now) const { return time > 0 && now < start + time; }
        void go(float target, double length, const std::function<float(float)>& easing, double now, double delay = 0) {
            from = at(now);
            to = target;
            start = now + delay;
            time = length;
            curve = &easing;
        }
        void jump(float target) {
            from = to = target;
            time = 0;
        }
    };
    static const std::function<float(float)>& arriving() { static const auto curve = juce::Easings::createCubicBezier(.22f, .8f, .25f, 1.0f); return curve; }
    static const std::function<float(float)>& going() { static const auto curve = juce::Easings::createCubicBezier(.4f, 0.0f, .2f, 1.0f); return curve; }
    static const std::function<float(float)>& stretching() { static const auto curve = juce::Easings::createCubicBezier(.25f, .9f, .3f, 1.0f); return curve; }
    static const std::function<float(float)>& ease() { static const auto curve = juce::Easings::createEase(); return curve; }
    static const std::function<float(float)>& easeOut() { static const auto curve = juce::Easings::createEaseOut(); return curve; }
    static double clock() { return motion::style::animationClock(); }
    static int widthOf(const juce::Font& font, const juce::String& text) { return juce::roundToInt(std::ceil(juce::TextLayout::getStringWidth(font, text))); }

    static constexpr int iconLeft = 7, wordsLeft = 25, inside = 4, cell = 24;
    static constexpr double hintFor = 6000.0;

    // What the keyboard is on is outlined.
    static void paintFocus(juce::Graphics& g, juce::Component& component) {
        if (!component.hasKeyboardFocus(false)) { return; }
        g.setColour(motion::style::accentStrong());
        g.drawRoundedRectangle(component.getLocalBounds().toFloat().reduced(.5f), motion::style::radiusControl, 1.0f);
    }

    class Action final : public juce::TextButton {
    public:
        Action() {
            setName("Message action");
            setMouseClickGrabsKeyboardFocus(false);
            setMouseCursor(juce::MouseCursor::PointingHandCursor);
        }
        void paintButton(juce::Graphics& g, bool over, bool down) override {
            g.setColour(osci::Colours::surfaceRaised().interpolatedWith(juce::Colours::white, down ? .16f : .08f + .04f * osci::HoverFade::amount(*this, over)));
            g.fillRoundedRectangle(getLocalBounds().toFloat(), motion::style::radiusControl);
            g.setFont(motion::style::body());
            g.setColour(osci::Colours::text());
            g.drawText(getButtonText(), getLocalBounds(), juce::Justification::centred, false);
            paintFocus(g, *this);
        }
    };
    class Close final : public motion::icons::Button {
    public:
        Close() : motion::icons::Button("Close message", motion::icons::Icon::close) {
            setTooltip("Close");
            setWantsKeyboardFocus(true);
        }
        void paintButton(juce::Graphics& g, bool, bool down) override {
            if (hover() > 0.0f || down) {
                g.setColour(motion::style::wash(hover(), down));
                g.fillRoundedRectangle(getLocalBounds().toFloat(), motion::style::radiusControl);
            }
            motion::icons::draw(g, motion::icons::Icon::close, getLocalBounds().toFloat(), osci::Colours::textMuted().interpolatedWith(osci::Colours::text(), hover()), motion::style::iconSmall);
            paintFocus(g, *this);
        }
    };
    class Words final : public juce::Component, public juce::SettableTooltipClient {
    public:
        Words() { setName("Message"); }
        // As much of it as fits in `most`: the name gives way first, in its
        // middle, then the end of what is said.
        int set(const Message& message, int most) {
            const auto text = message.text.replaceCharacters("\r\n", "  ").trim();
            const auto at = message.name.isNotEmpty() ? text.indexOf(message.name) : -1;
            const auto before = at < 0 ? text : text.substring(0, at);
            auto name = at < 0 ? juce::String() : message.name;
            auto after = at < 0 ? juce::String() : text.substring(at + name.length());
            const auto rest = widthOf(motion::style::body(), before) + widthOf(motion::style::body(), after);
            name = shortened(name, motion::style::title(), std::clamp(most - rest, 80, 320));
            const auto over = [&] { return widthOf(motion::style::body(), before) + widthOf(motion::style::title(), name) + widthOf(motion::style::body(), after) > most; };
            auto lead = before;
            if (over()) {
                auto& last = at < 0 ? lead : after;
                last = cut(last, most - (at < 0 ? 0 : widthOf(motion::style::body(), before) + widthOf(motion::style::title(), name)));
            }
            juce::AttributedString line;
            line.setJustification(juce::Justification::centredLeft);
            line.setWordWrap(juce::AttributedString::none);
            const auto colour = message.kind == Message::Kind::hint ? osci::Colours::textMuted() : osci::Colours::text();
            line.append(lead, motion::style::body(), colour);
            line.append(name, motion::style::title(), colour);
            line.append(after, motion::style::body(), colour);
            layout.createLayout(line, 100000.0f);
            setTitle(text);
            setTooltip(lead + name + after == text ? juce::String() : text);
            return juce::roundToInt(std::ceil(layout.getWidth()));
        }
        void paint(juce::Graphics& g) override { layout.draw(g, getLocalBounds().toFloat()); }
        std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override { return std::make_unique<juce::AccessibilityHandler>(*this, juce::AccessibilityRole::staticText); }

    private:
        static juce::String dots() { return juce::String::fromUTF8("\xe2\x80\xa6"); }
        // Its beginning and its ending, which tells what kind of file it is.
        static juce::String shortened(const juce::String& name, const juce::Font& font, int most) {
            if (widthOf(font, name) <= most) { return name; }
            for (auto kept = name.length() - 1; kept > 2; --kept) {
                const auto head = juce::roundToInt(kept * .6);
                const auto tried = name.substring(0, head).trimEnd() + dots() + name.substring(name.length() - (kept - head)).trimStart();
                if (widthOf(font, tried) <= most) { return tried; }
            }
            return dots();
        }
        static juce::String cut(const juce::String& text, int most) {
            for (auto kept = text.length() - 1; kept > 0; --kept) {
                const auto tried = text.substring(0, kept).trimEnd() + dots();
                if (widthOf(motion::style::body(), tried) <= most) { return tried; }
            }
            return dots();
        }
        juce::TextLayout layout;
    };

    // What one message puts on the card: its icon, its words and its button.
    class Face final : public juce::Component {
    public:
        Face(const Message& message, int most) : kind(message.kind), icon(message.icon) {
            setInterceptsMouseClicks(false, true);
            addAndMakeVisible(words);
            const auto label = message.onAction != nullptr ? message.action : juce::String();
            const auto button = label.isEmpty() ? 0 : widthOf(motion::style::body(), label) + 20;
            const auto width = words.set(message, std::max(60, most - wordsLeft - (button > 0 ? 12 + button : 0)));
            words.setBounds(wordsLeft, 0, width + 1, cardHeight);
            ideal = wordsLeft + width;
            if (button > 0) {
                action.setButtonText(label);
                action.setTitle(label);
                action.setBounds(ideal + 12, (cardHeight - motion::style::controlHeight) / 2, button, motion::style::controlHeight);
                addAndMakeVisible(action);
                ideal = action.getRight();
            }
            setSize(ideal + 1, cardHeight);
        }
        // On its way out: only a picture of what was there.
        void retire() {
            setInterceptsMouseClicks(false, false);
            setAccessible(false);
            action.setWantsKeyboardFocus(false);
        }
        void paint(juce::Graphics& g) override {
            const auto glyph = kind == Message::Kind::failed ? motion::icons::Icon::error : kind == Message::Kind::needsYou ? motion::icons::Icon::warning : kind == Message::Kind::offer ? icon : motion::icons::Icon::info;
            motion::icons::draw(g, glyph, juce::Rectangle<float>(iconLeft, 0, motion::style::iconSmall, cardHeight), colour(), motion::style::iconSmall);
        }
        juce::Colour colour() const {
            switch (kind) {
                case Message::Kind::failed: return osci::Colours::danger();
                case Message::Kind::needsYou: return osci::Colours::warning();
                case Message::Kind::offer: return osci::Colours::textMuted();
                case Message::Kind::hint: break;
            }
            return osci::Colours::textSubtle();
        }
        const Message::Kind kind;
        Words words;
        Action action;
        int ideal = 0;

    private:
        const motion::icons::Icon icon;
    };

    class Card final : public juce::Component {
    public:
        explicit Card(MessageCard& room) : owner(room) {
            setName("Message card");
            close.onClick = [this] { owner.closed(); };
            addAndMakeVisible(close);
            // JUCE lets what is in a see-through component out of its bounds,
            // so it is this that keeps the words clear of the count.
            faces.setInterceptsMouseClicks(false, true);
            addAndMakeVisible(faces);
        }
        void setOthers(int count) {
            fresh = more.isEmpty();
            more = count > 0 ? juce::String(count) + " more" : juce::String();
            resized();
            repaint();
        }
        // After the words or the button: "1 more" past its rule, then the X.
        int tail() const { return !closable ? 12 - inside : inside + cell + (more.isEmpty() ? 0 : 20 + moreWidth()); }
        int idealWidth() const { return face != nullptr ? face->ideal + tail() + inside : 0; }
        void resized() override {
            close.setVisible(closable);
            close.setBounds(getWidth() - inside - cell, (getHeight() - cell) / 2, cell, cell);
            faces.setBounds(0, 0, std::max(0, getWidth() - inside - tail() + 1), cardHeight);
        }
        void paint(juce::Graphics& g) override {
            const auto bounds = getLocalBounds().toFloat();
            g.setColour(osci::Colours::surfaceRaised());
            g.fillRoundedRectangle(bounds, motion::style::radiusPanel);
            if (wash > 0.0f && face != nullptr) {
                juce::Graphics::ScopedSaveState state(g);
                juce::Path shape;
                shape.addRoundedRectangle(bounds, motion::style::radiusPanel);
                g.reduceClipRegion(shape);
                g.setGradientFill(juce::ColourGradient::horizontal(face->colour().withAlpha(.4f * wash), 0.0f, face->colour().withAlpha(0.0f), 160.0f));
                g.fillRect(bounds.withWidth(160.0f));
            }
            g.setColour(motion::style::hairline());
            g.drawRoundedRectangle(bounds.reduced(.5f), motion::style::radiusPanel, 1.0f);
            if (more.isNotEmpty() && closable && face != nullptr) {
                const auto right = close.getX() - inside;
                // New, it comes with the words, past their end as the card
                // grows.
                const auto seen = fresh ? face->getAlpha() : 1.0f;
                if (fresh) { g.reduceClipRegion(getLocalBounds().withLeft(face->ideal + 1)); }
                g.setColour(motion::style::hairline().withMultipliedAlpha(seen));
                g.fillRect(right - moreWidth() - 10, (getHeight() - 16) / 2, 1, 16);
                g.setFont(motion::style::caption());
                g.setColour(osci::Colours::textMuted().withMultipliedAlpha(seen));
                g.drawText(more, right - moreWidth(), 0, moreWidth(), getHeight(), juce::Justification::centredLeft, false);
            }
        }
        bool keyPressed(const juce::KeyPress& key) override {
            if (key != juce::KeyPress::escapeKey) { return false; }
            owner.closed();
            return true;
        }
        std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override { return std::make_unique<juce::AccessibilityHandler>(*this, juce::AccessibilityRole::group); }

        juce::Component faces;
        std::unique_ptr<Face> face, old;
        Close close;
        juce::String more;
        bool closable = false, fresh = false;
        float wash = 0;

    private:
        int moreWidth() const { return widthOf(motion::style::caption(), more); }
        MessageCard& owner;
    };

    bool over() const { return card.isVisible() && card.isMouseOver(true); }

    // Closed by the person: what comes next is there at once.
    void closed() {
        if (!shown.has_value()) { return; }
        queue.remove(*shown);
        answered = true;
        review();
    }

    // Brings what is shown in line with what waits. Nothing moves under a
    // press, and nothing new comes under the pointer, where a click may be on
    // its way: it waits for either to be over.
    void review() {
        const auto forced = std::exchange(answered, false);
        const auto* next = queue.first();
        const auto up = shown.has_value() && !leaving;
        const auto held = up && queue.holds(*shown);
        const auto settled = up ? held && next->id == *shown && queue.others() == counted : next == nullptr || away;
        waiting = false;
        if (!settled) {
            const auto guarded = !forced && over();
            if (!forced && juce::ModifierKeys::getCurrentModifiers().isAnyMouseButtonDown()) {
                waiting = true;
            } else if (held && (guarded || away)) {
                waiting = guarded;
            } else if (held && next->id == *shown) {
                count();
            } else if (next == nullptr || away || guarded) {
                if (up) { leave(); }
                waiting = next != nullptr && !away;
            } else {
                present(*next);
            }
        }
        if (!waiting && !hinting()) {
            stopTimer();
        } else if (!isTimerRunning()) {
            startTimer(50);
        }
    }
    bool hinting() const { return shown.has_value() && !leaving && card.face->kind == Message::Kind::hint; }
    void timerCallback() override {
        if (hinting() && !over() && clock() - shownAt > hintFor) { queue.remove(*shown); }
        review();
    }

    int most() const { return std::max(120, getWidth()); }
    void present(const MessageQueue::Entry& entry) {
        const auto now = clock();
        const auto& message = entry.message;
        const auto there = card.isVisible();
        const auto focused = card.hasKeyboardFocus(true);
        // What can be seen best of what was there fades away.
        if (there && card.face != nullptr && faceShown.at(now) >= oldShown.at(now)) {
            card.old = std::move(card.face);
            card.old->retire();
            oldShown.jump(faceShown.at(now));
        }
        shown = entry.id;
        leaving = false;
        laidWidth = getWidth();
        counted = queue.others();
        card.closable = message.kind != Message::Kind::hint;
        card.setOthers(counted);
        card.face = std::make_unique<Face>(message, most() - inside - card.tail());
        card.face->action.onClick = [this, id = entry.id] { use(id); };
        card.faces.addAndMakeVisible(*card.face, 0);
        if (there) {
            oldShown.go(0.0f, 60, ease(), now);
            faceShown.jump(0.0f);
            faceShown.go(1.0f, 120, ease(), now, 50);
            width.go(static_cast<float>(card.idealWidth()), 170, stretching(), now);
        } else {
            card.setVisible(true);
            oldShown.jump(0.0f);
            faceShown.jump(1.0f);
            width.jump(static_cast<float>(card.idealWidth()));
            alpha.jump(0.0f);
            lift.jump(8.0f);
        }
        rise.go(static_cast<float>(height), message.quick ? 80 : 200, message.quick ? easeOut() : arriving(), now);
        lift.go(0.0f, message.quick ? 80 : 200, message.quick ? easeOut() : arriving(), now);
        alpha.go(1.0f, message.quick ? 80 : 120, ease(), now);
        stress();
        if (focused) { focusCard(); }
        animate();
        juce::AccessibilityHandler::postAnnouncement(message.text, message.problem() ? juce::AccessibilityHandler::AnnouncementPriority::high : juce::AccessibilityHandler::AnnouncementPriority::medium);
    }
    // Another waits behind it, or one fewer.
    void count() {
        counted = queue.others();
        card.setOthers(counted);
        // Its words give way to the count where there is no room for both.
        if (card.idealWidth() > most()) { refit(); }
        width.go(static_cast<float>(card.idealWidth()), 170, stretching(), clock());
        animate();
    }
    // The words again, for the width there is now.
    void refit() {
        const auto* entry = queue.first();
        if (entry == nullptr || shown != entry->id) { return; }
        const auto focused = card.face->action.hasKeyboardFocus(false);
        card.face = std::make_unique<Face>(entry->message, most() - inside - card.tail());
        card.face->action.onClick = [this, id = entry->id] { use(id); };
        card.faces.addAndMakeVisible(*card.face, 0);
        if (focused) { focusCard(); }
    }
    void leave() {
        const auto now = clock();
        const auto focused = card.hasKeyboardFocus(true);
        leaving = true;
        card.face->retire();
        rise.go(0.0f, 150, going(), now);
        alpha.go(0.0f, 90, ease(), now);
        if (focused && onFocusLeft) { onFocusLeft(); }
        animate();
    }
    void focusCard() {
        if (card.face->action.isVisible()) {
            card.face->action.grabKeyboardFocus();
        } else if (card.closable) {
            card.close.grabKeyboardFocus();
        } else if (onFocusLeft) {
            onFocusLeft();
        }
    }
    // A problem's colour washes in as it arrives, and again when it is said
    // again; a hint said again stays as long again.
    void stress() {
        shownAt = clock();
        washing = card.face->kind == Message::Kind::failed || card.face->kind == Message::Kind::needsYou;
        animate();
    }

    void animate() {
        if (osci::reduceMotion() || !isShowing()) {
            for (auto* glide : {&rise, &lift, &alpha, &width, &faceShown, &oldShown}) { glide->jump(glide->to); }
            washing = false;
        } else if (!frames.has_value()) {
            frames.emplace(this, [this] { step(); });
        }
        apply();
    }
    void step() {
        const auto now = clock();
        const auto moving = washing || rise.moving(now) || lift.moving(now) || alpha.moving(now) || width.moving(now) || faceShown.moving(now) || oldShown.moving(now);
        if (!moving) { frames.reset(); }
        apply();
    }
    void apply() {
        const auto now = clock();
        if (washing) {
            const auto elapsed = now - shownAt;
            card.wash = elapsed < 64 ? static_cast<float>(elapsed / 64) : elapsed < 250 ? 1.0f : 1.0f - easeOut()(static_cast<float>(std::min(1.0, (elapsed - 250) / 550)));
            washing = elapsed < 800;
        }
        if (!washing) { card.wash = 0.0f; }
        if (card.old != nullptr) {
            card.old->setAlpha(oldShown.at(now));
            if (!oldShown.moving(now)) { card.old.reset(); }
        }
        if (card.face != nullptr) { card.face->setAlpha(faceShown.at(now)); }
        card.setAlpha(alpha.at(now));
        const auto space = room();
        if (space != laid) {
            laid = space;
            if (onRoom) { onRoom(); }
        }
        place();
        card.repaint();
        if (leaving && space == 0 && !alpha.moving(now)) {
            leaving = false;
            shown.reset();
            card.setVisible(false);
            card.face.reset();
            card.old.reset();
            if (waiting) { review(); }
        }
    }
    // Its place under the timeline's foot; it is the foot that moves, and only
    // a little the card.
    void place() {
        const auto now = clock();
        if (shown.has_value() && !leaving && laidWidth != getWidth() && getWidth() > 0) {
            laidWidth = getWidth();
            refit();
            width.jump(static_cast<float>(card.idealWidth()));
        }
        card.setBounds(0, getHeight() - below - motion::style::gap - cardHeight, juce::roundToInt(width.at(now)), cardHeight);
        card.setTransform(juce::AffineTransform::translation(0.0f, lift.at(now)));
    }

    MessageQueue queue;
    Card card {*this};
    std::optional<std::uint64_t> shown;
    double shownAt = 0;
    int counted = 0, laid = 0, laidWidth = 0;
    bool leaving = false, away = false, answered = false, waiting = false, washing = false;
    Glide rise, lift, alpha, width, faceShown, oldShown;
    std::optional<juce::VBlankAttachment> frames;
};
}
