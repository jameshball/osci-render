#pragma once

#include "MotionIcons.h"
#include "MotionStyle.h"
#include <functional>

// The playback speed as a chip, as a video player shows it: 1×, or lit as
// a toggled tool is when playing faster or slower. Clicking it offers the
// speeds.
class MotionSpeedChip final : public juce::TextButton {
public:
    MotionSpeedChip() {
        setName("Playback speed");
        setTooltip("Playback speed, and Reverse (< and > change the speed)");
        setSpeed(1.0);
    }
    // "2×", "½×"; backwards, with a minus: "−1×".
    static juce::String text(double speed) {
        const auto size = std::abs(speed);
        const auto shown = (size == 0.25 ? juce::String::fromUTF8("\xc2\xbc") : size == 0.5 ? juce::String::fromUTF8("\xc2\xbd") : juce::String(static_cast<int>(size))) + juce::String::fromUTF8("\xc3\x97");
        return speed < 0 ? juce::String::fromUTF8("\xe2\x88\x92") + shown : shown;
    }
    void setSpeed(double speed) {
        normal = speed == 1.0;
        setButtonText(text(speed));
    }
    void paintButton(juce::Graphics& g, bool over, bool down) override {
        const auto bounds = getLocalBounds().toFloat();
        g.setColour(!normal ? motion::style::onFill() : motion::style::wash(over ? 1.0f : 0.0f, down));
        g.fillRoundedRectangle(bounds, motion::style::radiusControl);
        g.setFont(motion::style::heading());
        g.setColour(osci::Colours::text().withAlpha(!normal ? 1.0f : over ? .9f : .6f));
        g.drawText(getButtonText(), bounds, juce::Justification::centred, false);
    }

private:
    bool normal = true;
};

// What is wrong, in one line above the full-screen transport, where the message
// card can't be seen. It comes and goes with the transport, so nobody watching
// the picture sees it unless the pointer moves.
class MotionScopeNote final : public juce::Component {
public:
    struct Problem {
        juce::String text, action;
        bool error = false;
        // The message it is, or none: live pictures can't keep up.
        std::optional<std::uint64_t> message;
        bool operator==(const Problem&) const = default;
    };

    MotionScopeNote() {
        setName("Full-screen problem");
        action.setName("Full-screen problem action");
        action.setColour(juce::TextButton::buttonColourId, juce::Colours::transparentBlack);
        action.setColour(juce::TextButton::textColourOffId, motion::style::accent());
        action.setMouseCursor(juce::MouseCursor::PointingHandCursor);
        action.setWantsKeyboardFocus(false);
        action.onClick = [this] { if (onAct && problem.has_value()) { onAct(*problem); } };
        addChildComponent(action);
        setInterceptsMouseClicks(false, false);
    }
    std::function<void(const Problem&)> onAct;

    void setProblem(const std::optional<Problem>& next) {
        if (next == problem) { return; }
        problem = next;
        if (problem.has_value()) {
            setTitle(problem->text);
            action.setButtonText(problem->action);
            action.setTitle(problem->action);
        }
        action.setVisible(problem.has_value() && problem->action.isNotEmpty());
        place();
        present(getAlpha(), interactive);
    }
    // Above `foot`, in its middle, no wider than `most`.
    void sitOn(juce::Rectangle<int> foot, int most) {
        below = foot;
        widest = most;
        place();
    }
    void present(float alpha, bool clickable) {
        interactive = clickable;
        setAlpha(alpha);
        setVisible(problem.has_value() && alpha > 0);
        setInterceptsMouseClicks(false, clickable);
    }
    void paint(juce::Graphics& g) override {
        if (!problem.has_value()) { return; }
        motion::style::fillFloatingPanel(g, getLocalBounds().toFloat(), osci::Colours::veryDark());
        g.setColour(problem->error ? osci::Colours::danger() : osci::Colours::warning());
        g.fillEllipse(juce::Rectangle<float>(6, 6).withCentre({static_cast<float>(left) + 3.0f, static_cast<float>(getHeight()) * .5f}));
        g.setFont(motion::style::body());
        g.setColour(osci::Colours::text());
        g.drawText(problem->text, words, juce::Justification::centredLeft, true);
    }
    void resized() override {
        auto area = getLocalBounds().withTrimmedLeft(left + 6 + 8).withTrimmedRight(right);
        if (action.isVisible()) {
            // A button keeps its words this far in, and would squeeze them.
            action.setBounds(area.removeFromRight(actionWidth()).expanded(8, 0).reduced(0, 4));
            area.removeFromRight(actionGap);
        }
        words = area;
    }

private:
    static constexpr int height = 32, left = 12, right = 12, actionGap = 12;
    static int widthOf(const juce::String& text) { return juce::roundToInt(std::ceil(juce::TextLayout::getStringWidth(motion::style::body(), text))) + 1; }
    int actionWidth() const { return widthOf(action.getButtonText()); }
    void place() {
        if (!problem.has_value()) { return; }
        const auto wanted = left + 6 + 8 + widthOf(problem->text) + (action.isVisible() ? actionGap + actionWidth() : 0) + right;
        setBounds(juce::Rectangle<int>(std::min(widest, wanted), height).withCentre(below.getCentre()).withY(below.getY() - 8 - height));
        resized();
        repaint();
    }
    std::optional<Problem> problem;
    juce::TextButton action;
    juce::Rectangle<int> below, words;
    int widest = 0;
    bool interactive = false;
};

// The full-screen Scope's transport, along its foot as a video player's is:
// go to start, play or pause, go to end, a bar to seek through the whole
// composition (its loop shaded), the time, the speed, and the way out of
// full screen (as Escape is): the full-screen Scope's only bar. It shows
// while the pointer moves over the picture and fades once it rests, so the
// picture is all there is the rest of the time. A child of the Scope, so an
// OpenGL view never covers it.
class MotionScopeTransport final : public juce::Component, private juce::Timer {
public:
    MotionScopeTransport() {
        setName("Full-screen transport");
        start.setTooltip("Go to start (Home)");
        end.setTooltip("Go to end (End)");
        play.setTooltip("Play / pause (Space)");
        exitFullScreen.setTooltip("Exit full screen (Esc)");
        for (auto* button : std::initializer_list<juce::Button*> {&start, &play, &end, &speed, &exitFullScreen}) {
            button->setWantsKeyboardFocus(false);
            addAndMakeVisible(button);
        }
        start.onClick = [this] { if (onStart) { onStart(); } };
        end.onClick = [this] { if (onEnd) { onEnd(); } };
        play.onClick = [this] { if (onPlay) { onPlay(); } };
        speed.onClick = [this] { if (onSpeedMenu) { onSpeedMenu(speed); } };
        exitFullScreen.onClick = [this] { if (onExit) { onExit(); } };
        // On its buttons is still on it.
        for (auto* button : std::initializer_list<juce::Component*> {&start, &play, &end, &speed, &exitFullScreen}) { button->addMouseListener(&buttonHover, false); }
        setAlpha(0.0f);
        setInterceptsMouseClicks(false, false);
    }
    ~MotionScopeTransport() override { if (watched != nullptr) { watched->removeMouseListener(&pointer); } }
    // Wakes when the pointer moves anywhere over `picture` (the Scope).
    void watch(juce::Component& picture) {
        watched = &picture;
        picture.addMouseListener(&pointer, true);
    }

    std::function<void()> onStart, onEnd, onPlay, onExit;
    std::function<void(double)> onSeek;
    std::function<void(juce::Component&)> onSpeedMenu;

    struct State {
        double position = 0, duration = 0, loopStart = 0, loopEnd = 0, speed = 1;
        bool playing = false, looping = false;
        juce::String time, length;
        bool operator==(const State&) const = default;
    };
    void setState(const State& next) {
        if (next == state) { return; }
        const auto playingChanged = next.playing != state.playing || (next.speed < 0) != (state.speed < 0);
        state = next;
        if (playingChanged) {
            play.setIcon(state.playing ? motion::icons::Icon::pause : state.speed < 0 ? motion::icons::Icon::playReverse : motion::icons::Icon::play);
            play.setTooltip(state.playing ? "Pause (Space)" : "Play (Space)");
        }
        speed.setSpeed(state.speed);
        repaint();
    }

    // The pointer moved over the picture: show, and fade again once it rests.
    void wake() {
        lastActivity = juce::Time::getMillisecondCounterHiRes();
        show(getAlpha(), true);
        if (!isTimerRunning()) { startTimerHz(60); }
    }
    // Gone with full screen: hidden at once, ready to fade in next time.
    void sleep() {
        stopTimer();
        show(0.0f, false);
        scrubbing = false;
        hovered = false;
    }

    // What is wrong, above it: a sibling, there while this is.
    MotionScopeNote note;

    static constexpr int preferredHeight = 40;
    void paint(juce::Graphics& g) override {
        const auto bounds = getLocalBounds().toFloat();
        motion::style::fillFloatingPanel(g, bounds, osci::Colours::veryDark());
        // The bar: the whole composition; the loop shaded on it; played so far
        // filled; the playhead a knob.
        const auto track = trackArea();
        const auto centre = track.getCentreY();
        const auto rail = juce::Rectangle<float>(track.getX(), centre - 2.0f, track.getWidth(), 4.0f);
        g.setColour(juce::Colours::white.withAlpha(.14f));
        g.fillRoundedRectangle(rail, 2.0f);
        if (state.duration > 0 && state.loopEnd > state.loopStart) {
            const auto from = xOf(state.loopStart), to = xOf(state.loopEnd);
            g.setColour(juce::Colours::white.withAlpha(state.looping ? .3f : .12f));
            g.fillRoundedRectangle(juce::Rectangle<float>(from, centre - 2.0f, std::max(2.0f, to - from), 4.0f), 2.0f);
        }
        const auto head = xOf(shownPosition());
        g.setColour(juce::Colours::white.withAlpha(.6f));
        g.fillRoundedRectangle(rail.withRight(head), 2.0f);
        const auto grown = scrubbing || hovered;
        g.setColour(juce::Colours::white);
        g.fillEllipse(juce::Rectangle<float>(grown ? 12.0f : 9.0f, grown ? 12.0f : 9.0f).withCentre({head, centre}));
        // Fixed-width digits, so the time doesn't shift as it plays.
        g.setFont(motion::style::monoCaption());
        g.setColour(osci::Colours::text().withAlpha(.85f));
        g.drawText(state.time, timeArea(), juce::Justification::centredRight, false);
        g.setColour(osci::Colours::textMuted());
        g.drawText(state.length, lengthArea(), juce::Justification::centredLeft, false);
    }
    void resized() override {
        auto area = getLocalBounds().reduced(6, 0);
        const auto cell = juce::Rectangle<int>(0, 0, 28, 28);
        for (auto* button : std::initializer_list<juce::Component*> {&start, &play, &end}) { button->setBounds(cell.withCentre({area.removeFromLeft(30).getCentreX(), area.getCentreY()})); }
        // The way out at the far right, as a video player has it.
        exitFullScreen.setBounds(cell.withCentre({area.removeFromRight(30).getCentreX(), area.getCentreY()}));
        speed.setBounds(area.removeFromRight(38).withSizeKeepingCentre(34, 22));
    }
    void mouseDown(const juce::MouseEvent& event) override {
        if (!trackArea().expanded(0, 10).contains(event.position)) { return; }
        scrubbing = true;
        seekTo(event.position.x);
    }
    void mouseDrag(const juce::MouseEvent& event) override {
        if (scrubbing) { seekTo(event.position.x); }
    }
    void mouseUp(const juce::MouseEvent&) override {
        scrubbing = false;
        repaint();
    }
    void mouseMove(const juce::MouseEvent&) override {
        hovered = true;
        wake();
        repaint();
    }
    void mouseEnter(const juce::MouseEvent&) override {
        hovered = true;
        wake();
    }
    void mouseExit(const juce::MouseEvent& event) override {
        // Onto one of its own buttons is still on it.
        hovered = getLocalBounds().contains(event.getEventRelativeTo(this).getPosition());
        repaint();
    }

private:
    void timerCallback() override {
        // Held up while the pointer is on it or seeking; otherwise two seconds.
        if (hovered || scrubbing || (note.isVisible() && note.isMouseOver(true))) { lastActivity = juce::Time::getMillisecondCounterHiRes(); }
        const auto idle = juce::Time::getMillisecondCounterHiRes() - lastActivity;
        const auto target = idle < 2000 ? 1.0f : 0.0f;
        const auto alpha = getAlpha();
        const auto next = target > alpha ? std::min(1.0f, alpha + .2f) : std::max(0.0f, alpha - .06f);
        const auto gone = next == 0.0f && target == 0.0f;
        if (next != alpha || gone) { show(next, !gone); }
        if (gone) { stopTimer(); }
    }
    void show(float alpha, bool interactive) {
        setAlpha(alpha);
        setInterceptsMouseClicks(interactive, interactive);
        note.present(alpha, interactive);
    }
    // Where the bar runs: between the buttons and the time, the length and the speed.
    juce::Rectangle<float> trackArea() const {
        const auto left = static_cast<float>(end.getRight()) + 8.0f + timeWidth + 10.0f;
        const auto right = static_cast<float>(speed.getX()) - 8.0f - timeWidth - 10.0f;
        return {left, 0.0f, std::max(10.0f, right - left), static_cast<float>(getHeight())};
    }
    juce::Rectangle<float> timeArea() const { return {static_cast<float>(end.getRight()) + 8.0f, 0.0f, timeWidth, static_cast<float>(getHeight())}; }
    juce::Rectangle<float> lengthArea() const { return {trackArea().getRight() + 10.0f, 0.0f, timeWidth, static_cast<float>(getHeight())}; }
    float xOf(double time) const {
        const auto track = trackArea();
        const auto fraction = state.duration > 0 ? std::clamp(time / state.duration, 0.0, 1.0) : 0.0;
        return track.getX() + static_cast<float>(fraction) * track.getWidth();
    }
    // While seeking, the knob is where the pointer put it, not a block behind.
    double shownPosition() const { return scrubbing ? scrubTime : state.position; }
    void seekTo(float x) {
        const auto track = trackArea();
        const auto fraction = std::clamp((x - track.getX()) / std::max(1.0f, track.getWidth()), 0.0f, 1.0f);
        scrubTime = state.duration * static_cast<double>(fraction);
        if (onSeek) { onSeek(scrubTime); }
        repaint();
    }

    struct ButtonHover final : juce::MouseListener {
        explicit ButtonHover(MotionScopeTransport& owner) : transport(owner) {}
        void mouseEnter(const juce::MouseEvent&) override { transport.hovered = true; transport.wake(); }
        void mouseMove(const juce::MouseEvent&) override { transport.wake(); }
        MotionScopeTransport& transport;
    } buttonHover {*this};
    struct Pointer final : juce::MouseListener {
        explicit Pointer(MotionScopeTransport& owner) : transport(owner) {}
        // JUCE also reports moves when what is under a still pointer changes;
        // only the pointer really moving wakes the transport.
        void mouseMove(const juce::MouseEvent& event) override { moved(event); }
        void mouseDrag(const juce::MouseEvent& event) override { moved(event); }
        void moved(const juce::MouseEvent& event) {
            const auto at = event.getScreenPosition();
            if (!transport.isVisible() || at.getDistanceFrom(last) < 3) { return; }
            last = at;
            transport.wake();
        }
        MotionScopeTransport& transport;
        juce::Point<int> last {-100, -100};
    } pointer {*this};
    juce::Component::SafePointer<juce::Component> watched;
    static constexpr float timeWidth = 60.0f;
    motion::icons::Button start {"Go to start", motion::icons::Icon::start}, play {"Play", motion::icons::Icon::play}, end {"Go to end", motion::icons::Icon::end};
    motion::icons::Button exitFullScreen {"Exit full screen", motion::icons::Icon::fullscreenExit};
    MotionSpeedChip speed;
    State state;
    double lastActivity = 0, scrubTime = 0;
    bool scrubbing = false, hovered = false;
};
