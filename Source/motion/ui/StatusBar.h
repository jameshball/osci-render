#pragma once

#include "MotionStyle.h"

// One quiet line at the foot of the window: the latest message on the left
// (errors stay until dismissed, notices fade after a few seconds; a problem
// flashes its pill as it arrives, the one place it is said), with a
// button to act on it when there is something to do, and live beam
// statistics on the right, led by a small red mark while frames are more
// than the beam has time to draw.
// Whether to say the beam is overloaded: frames leave strokes out to fit, and
// have been prepared (their hidden lines removed). One that hasn't draws every
// line it has for now, which says nothing of how it will be. It is said until
// a moment has passed without, so it doesn't flicker as frames come and go.
class MotionOverloadMark {
public:
    bool update(bool simplified, bool prepared, double milliseconds) {
        // What is drawn may still be of the moment before: prepared twice.
        if (simplified && prepared && wasPrepared) { seen = milliseconds; }
        wasPrepared = prepared;
        return milliseconds - seen < 1500;
    }

private:
    bool wasPrepared = false;
    double seen = -1.0e9;
};

// How many pictures a second to say a live one is down to, when working them
// out can't keep up with the sound it follows: none until it has been slow for
// two seconds, and a new number at most once a second.
class MotionLivePace {
public:
    // `workedOut`: how many so far, or none while nothing waits for one.
    int update(std::optional<std::uint64_t> workedOut, double milliseconds) {
        if (!workedOut.has_value()) {
            since.reset();
            slowFor = shown = 0;
            return 0;
        }
        if (since.has_value() && milliseconds - *since < 1000) { return shown; }
        if (since.has_value()) {
            const auto rate = static_cast<double>(*workedOut - from) * 1000 / (milliseconds - *since);
            slowFor = rate < (shown > 0 ? 50 : 40) ? slowFor + 1 : 0;
            shown = slowFor > 1 ? std::max(1, juce::roundToInt(rate)) : 0;
        }
        since = milliseconds;
        from = *workedOut;
        return shown;
    }

private:
    std::optional<double> since;
    std::uint64_t from = 0;
    int slowFor = 0, shown = 0;
};

class MotionStatusBar final : public juce::Component, private juce::Timer {
public:
    enum class Kind { notice, warning, error };

    MotionStatusBar() {
        setName("Status bar");
        dismiss.setIconPadding(2);
        dismiss.onClick = [this] { fadeAway(); };
        addChildComponent(dismiss);
        message.setName("Status message");
        message.setFont(motion::style::caption());
        message.setMinimumHorizontalScale(1.0f);
        addAndMakeVisible(message);
        stats.setFont(motion::style::caption());
        stats.setJustificationType(juce::Justification::centredRight);
        stats.setMinimumHorizontalScale(1.0f);
        stats.setColour(juce::Label::textColourId, osci::Colours::textSubtle());
        stats.setName("Rates");
        stats.addMouseListener(this, false);
        stats.setMouseCursor(juce::MouseCursor::PointingHandCursor);
        addAndMakeVisible(stats);
        action.setName("Status action");
        action.getProperties().set(motion::style::captionButton, true);
        action.setColour(juce::TextButton::buttonColourId, juce::Colours::transparentBlack);
        action.setColour(juce::TextButton::textColourOffId, motion::style::accent());
        action.setMouseCursor(juce::MouseCursor::PointingHandCursor);
        action.onClick = [this] {
            auto act = std::move(onAction);
            // A task's action (Cancel) leaves its line until the task ends.
            if (task && !interrupted) {
                action.setVisible(false);
                resized();
            } else {
                clear();
            }
            if (act) { act(); }
        };
        addChildComponent(action);
        overload.setButtonText("Beam overloaded");
        overload.setName("Beam overloaded");
        overload.setTitle("Beam overloaded");
        overload.setTooltip("Some frames are simplified to fit the beam's time. Click for what would help.");
        overload.getProperties().set(motion::style::captionButton, true);
        overload.setColour(juce::TextButton::buttonColourId, juce::Colours::transparentBlack);
        overload.setColour(juce::TextButton::textColourOffId, osci::Colours::danger().withAlpha(.85f));
        overload.setMouseCursor(juce::MouseCursor::PointingHandCursor);
        overload.onClick = [this] { if (onOverload) { onOverload(overload); } };
        addChildComponent(overload);
        pace.setName("Live pace");
        pace.setTooltip("This picture takes too long to work out to keep up with live sound. Click for what would help.");
        pace.getProperties().set(motion::style::captionButton, true);
        pace.setColour(juce::TextButton::buttonColourId, juce::Colours::transparentBlack);
        pace.setColour(juce::TextButton::textColourOffId, osci::Colours::warning());
        pace.setMouseCursor(juce::MouseCursor::PointingHandCursor);
        pace.onClick = [this] { if (onPace) { onPace(pace); } };
        addChildComponent(pace);
        webcam.setName("Inputs on");
        webcam.getProperties().set(motion::style::captionButton, true);
        webcam.setColour(juce::TextButton::buttonColourId, juce::Colours::transparentBlack);
        webcam.setColour(juce::TextButton::textColourOffId, osci::Colours::text());
        webcam.setMouseCursor(juce::MouseCursor::PointingHandCursor);
        webcam.onClick = [this] { if (onWebcam) { onWebcam(); } };
        addChildComponent(webcam);
    }

    // How many webcams and live sounds are on, and whether one is being
    // recorded: said for as long as one is, whatever is selected. A click calls
    // `onWebcam`.
    void setInputsOn(int webcams, int sounds, bool recorded) {
        if (webcams == webcamsOn && sounds == soundsOn && recorded == recording) { return; }
        webcamsOn = webcams;
        soundsOn = sounds;
        recording = recorded;
        const auto camera = webcams > 1 ? juce::String(webcams) + " webcams" : juce::String("Webcam");
        const auto sound = sounds > 1 ? juce::String(sounds) + " live sounds" : juce::String("Live sound");
        webcam.setButtonText(recording ? juce::String("Recording") : (sounds == 0 ? camera : webcams == 0 ? sound : camera + " and " + sound.toLowerCase()) + " on");
        webcam.setTooltip(recording ? juce::String("Recording into this project. Click to stop and keep it, or discard it.") : "osci-motion is " + juce::String(sounds == 0 ? "using a camera" : webcams == 0 ? "listening to an input" : "using a camera and listening to an input") + ". Click for its settings.");
        webcam.setTitle(webcam.getButtonText());
        webcam.setVisible(webcams + sounds > 0 || recording);
        resized();
        repaint();
    }
    std::function<void()> onWebcam;

    // The overloaded mark, shown or not; a click on it calls `onOverload`
    // with it, to anchor what it opens.
    void setOverloaded(bool overloaded) {
        if (overload.isVisible() == overloaded) { return; }
        overload.setVisible(overloaded);
        resized();
        repaint();
    }
    std::function<void(juce::Component&)> onOverload;

    // What a live picture that can't keep up is down to, or 0 when it does;
    // a click calls `onPace` with it, to anchor what it opens.
    void setLivePace(int picturesPerSecond) {
        if (livePace == picturesPerSecond) { return; }
        livePace = picturesPerSecond;
        pace.setVisible(livePace > 0);
        if (livePace > 0) { pace.setButtonText("Live at " + juce::String(livePace) + " fps"); }
        pace.setTitle(pace.getButtonText());
        resized();
        repaint();
    }
    std::function<void(juce::Component&)> onPace;

    // What is wrong now, for full screen, which covers this: the problem the
    // message tells of, with its action, or else that live pictures can't keep
    // up.
    struct Problem {
        juce::String text, action;
        bool error = false, slow = false;
        bool operator==(const Problem&) const = default;
    };
    std::optional<Problem> problem() const {
        if (current != Kind::notice && message.getText().isNotEmpty()) { return Problem {message.getText(), action.isVisible() ? action.getButtonText() : juce::String(), current == Kind::error, false}; }
        if (livePace > 0) { return Problem {"Too much to work out live, so it looks choppy.", "Go to Record", false, true}; }
        return std::nullopt;
    }
    void act() { action.onClick(); }

    // `actionLabel` and `act`, when given: a button after the message that
    // does what it suggests, and clears it. `stays`: a notice that waits to
    // be dismissed or replaced, for news that may arrive unwatched.
    void show(const juce::String& text, Kind kind = Kind::error, const juce::String& actionLabel = {}, std::function<void()> act = {}, bool stays = false) {
        const auto problem = kind != Kind::notice && text.isNotEmpty();
        // A notice waits behind a task; a problem shows at once, and the
        // task's line comes back when it goes.
        if (task && !problem) {
            held = {text, kind, actionLabel, std::move(act), false, stays};
            return;
        }
        if (task && !interrupted) {
            interrupted = true;
            taskLine = {message.getText(), Kind::notice, action.getButtonText(), std::move(onAction), true};
        }
        if (text.isEmpty()) { clear(); return; }
        // Onto an empty line it fades in from nothing; while the last one
        // fades away it comes back from where that had got to; replacing
        // another it is there at once.
        const auto arriving = message.getText().isEmpty() || presenceTarget == 0.0f;
        if (message.getText().isEmpty()) {
            presenceTarget = 0.0f;
            presenceStart = motion::style::animationClock() - 1000.0;
        }
        current = kind;
        onAction = std::move(act);
        action.setButtonText(actionLabel);
        action.setTitle(actionLabel);
        action.setVisible(actionLabel.isNotEmpty() && onAction != nullptr);
        message.setText(text, juce::dontSendNotification);
        message.setColour(juce::Label::textColourId, kind == Kind::notice ? osci::Colours::textMuted() : osci::Colours::text().withAlpha(.9f));
        dismiss.setVisible(true);
        // A notice with something to do waits longer for it.
        if (kind == Kind::notice && !stays) { startTimer(action.isVisible() ? 15000 : 6000); } else { stopTimer(); }
        // Bright as it arrives, again for a repeat, then its resting tint:
        // what catches the eye from the corner.
        if (problem) {
            flashStart = motion::style::animationClock();
            if (!frames.has_value()) { frames.emplace(this, [this] { flashStep(); }); }
        } else {
            frames.reset();
        }
        fadeTo(1.0f, arriving);
        resized();
        repaint();
    }
    // A notice that stays while the work it describes goes on.
    void showWorking(const juce::String& text) {
        if (task) {
            held = {text, Kind::notice, {}, {}, true};
            return;
        }
        show(text, Kind::notice);
        stopTimer();
        dismiss.setVisible(false);
        resized();
    }
    // Work the user may stop (an export): a working notice with an action
    // (Cancel) and no dismiss, kept until endTask(). Messages shown
    // meanwhile wait behind it, the latest of them shown when it ends.
    void showTask(const juce::String& text, const juce::String& actionLabel, std::function<void()> act) {
        if (task) { endTask(); }
        held = {};
        showWorking(text);
        onAction = std::move(act);
        action.setButtonText(actionLabel);
        action.setTitle(actionLabel);
        action.setVisible(onAction != nullptr);
        task = true;
        resized();
        repaint();
    }
    // The task's line as it goes on ("Exporting name.wav · 42%").
    void updateTask(const juce::String& text) {
        if (!task) { return; }
        if (interrupted) {
            taskLine.text = text;
            return;
        }
        if (message.getText() == text) { return; }
        message.setText(text, juce::dontSendNotification);
        resized();
        repaint();
    }
    void endTask() {
        if (!task) { return; }
        task = false;
        // A problem shown over it stays.
        if (interrupted) {
            interrupted = false;
            taskLine = {};
            held = {};
            return;
        }
        auto next = std::move(held);
        held = {};
        clear();
        if (next.text.isEmpty()) { return; }
        if (next.working) {
            showWorking(next.text);
        } else {
            show(next.text, next.kind, next.actionLabel, std::move(next.act), next.stays);
        }
    }
    // A notice goes; a problem stays until dismissed.
    void clearNotice() {
        if (!task && current == Kind::notice && message.getText().isNotEmpty()) { clear(); }
    }
    void clear() {
        // During a task, what is cleared is any message waiting behind it,
        // or a problem shown over it.
        if (task) {
            held = {};
            if (interrupted) { resumeTask(); }
            return;
        }
        stopTimer();
        frames.reset();
        fadeTo(1.0f, false);
        message.setText({}, juce::dontSendNotification);
        message.setTooltip({});
        dismiss.setVisible(false);
        action.setVisible(false);
        onAction = nullptr;
        repaint();
    }
    // The latest message; during a task, the one waiting behind it.
    juce::String text() const { return task && !interrupted ? held.text : message.getText(); }
    // The rates on the right were clicked: where they are set.
    std::function<void()> onStatisticsClicked;
    void mouseUp(const juce::MouseEvent& event) override {
        if (event.eventComponent == &stats && onStatisticsClicked && !event.mods.isPopupMenu() && event.getDistanceFromDragStart() < 4) { onStatisticsClicked(); }
    }
    void mouseEnter(const juce::MouseEvent& event) override {
        if (event.eventComponent == &stats && onStatisticsClicked) { stats.setColour(juce::Label::textColourId, osci::Colours::text()); }
    }
    void mouseExit(const juce::MouseEvent& event) override {
        if (event.eventComponent == &stats) { stats.setColour(juce::Label::textColourId, osci::Colours::textSubtle()); }
    }

    // Shown whole while it fits in half the bar; its tooltip has `details`
    // (or, when cut short, the text itself, whole).
    void setStatistics(const juce::String& text, const juce::String& details = {}) {
        if (stats.getText() == text && statsDetails == details) { return; }
        statsDetails = details;
        stats.setText(text, juce::dontSendNotification);
        resized();
    }

    // A problem is a pill as long as its words: a dot in its colour, the
    // message, and the dismiss button inside it. A notice is just text.
    void paint(juce::Graphics& g) override {
        if (webcam.isVisible()) {
            const auto centre = static_cast<float>(webcam.getBounds().getCentreY());
            g.setColour(recording ? motion::style::error() : motion::style::accent());
            g.fillEllipse(juce::Rectangle<float>(7, 7).withCentre({static_cast<float>(webcam.getX()) + 7.5f, centre}));
            g.setColour(motion::style::hairline());
            g.fillRect(juce::Rectangle<float>(1, 10).withCentre({static_cast<float>(webcam.getRight()) + 4.0f, centre}));
        }
        // The marks' dots, in their colours.
        for (const auto* mark : {&overload, &pace}) {
            if (mark->isVisible()) {
                g.setColour(mark->findColour(juce::TextButton::textColourOffId));
                g.fillEllipse(juce::Rectangle<float>(5, 5).withCentre({static_cast<float>(mark->getX()) + 4.5f, static_cast<float>(mark->getBounds().getCentreY())}));
            }
        }
        if (message.getText().isEmpty() || current == Kind::notice) { return; }
        const auto colour = current == Kind::error ? osci::Colours::danger() : osci::Colours::warning();
        const auto alpha = message.getAlpha();
        g.setColour(colour.withAlpha(problemFill() * alpha));
        g.fillRoundedRectangle(pill.toFloat(), pill.getHeight() * .5f);
        g.setColour(colour.withMultipliedAlpha(alpha));
        g.fillEllipse(juce::Rectangle<float>(6, 6).withCentre({static_cast<float>(pill.getX()) + 10.0f, static_cast<float>(pill.getCentreY())}));
    }
    void resized() override {
        auto area = getLocalBounds().reduced(motion::style::padding, 0);
        const auto statsWidth = juce::roundToInt(juce::TextLayout::getStringWidth(stats.getFont(), stats.getText())) + 8;
        stats.setBounds(area.removeFromRight(std::min(statsWidth, area.getWidth() / 2)));
        if (webcam.isVisible()) {
            const auto width = juce::roundToInt(juce::TextLayout::getStringWidth(motion::style::buttonFont(webcam), webcam.getButtonText())) + 32;
            area.removeFromRight(8);
            webcam.setBounds(area.removeFromRight(width).withSizeKeepingCentre(width, 20));
        }
        for (auto* mark : {&pace, &overload}) {
            if (mark->isVisible()) {
                const auto width = juce::roundToInt(juce::TextLayout::getStringWidth(motion::style::buttonFont(*mark), mark->getButtonText())) + 22;
                mark->setBounds(area.removeFromRight(width).withSizeKeepingCentre(width, 20));
            }
        }
        area.removeFromRight(motion::style::padding);
        // The action keeps its whole label; the message gives way to it.
        constexpr int actionHeight = 20;
        const auto actionWidth = action.isVisible() ? std::min(area.getWidth(), juce::roundToInt(juce::TextLayout::getStringWidth(motion::style::buttonFont(action), action.getButtonText())) + 16) : 0;
        const auto problem = current != Kind::notice;
        // A problem's pill holds its close button; a notice with an action
        // ends in it, after the action, so the action follows the words.
        const auto closeAtEnd = !problem && action.isVisible() && dismiss.isVisible();
        const auto messageArea = area.withTrimmedRight((actionWidth > 0 ? actionWidth + motion::style::gap : 0) + (closeAtEnd ? 26 : 0));
        const auto text = juce::roundToInt(juce::TextLayout::getStringWidth(motion::style::caption(), message.getText())) + 2;
        const auto lead = problem ? 20 : 0, trail = dismiss.isVisible() && !closeAtEnd ? 22 : 0;
        const auto pillWidth = std::max(0, std::min(messageArea.getWidth(), lead + text + trail + (problem ? 4 : 0)));
        pill = messageArea.withWidth(pillWidth).withSizeKeepingCentre(pillWidth, 18).withX(messageArea.getX());
        auto inside = pill;
        inside.removeFromLeft(lead);
        if (dismiss.isVisible() && !closeAtEnd) { dismiss.setBounds(inside.removeFromRight(trail).withSizeKeepingCentre(14, 14)); }
        message.setBounds(inside.withY(area.getY()).withHeight(area.getHeight()));
        if (action.isVisible()) { action.setBounds(pill.getRight() + motion::style::gap, area.getY() + (area.getHeight() - actionHeight) / 2, actionWidth, actionHeight); }
        if (closeAtEnd) { dismiss.setBounds(juce::Rectangle<int>(action.getRight() + 4, area.getY(), 22, area.getHeight()).withSizeKeepingCentre(14, 14)); }
        motion::style::tooltipWhenCut(message);
        if (statsDetails.isNotEmpty()) {
            stats.setTooltip(statsDetails + (onStatisticsClicked ? "\n\nClick to set the beam's frequency" : ""));
        } else {
            motion::style::tooltipWhenCut(stats);
        }
    }

private:
    void timerCallback() override {
        stopTimer();
        fadeAway();
    }
    // The message goes by fading (120 ms), then is cleared; shown again
    // meanwhile, it stays.
    void fadeAway() {
        if (task || message.getText().isEmpty()) {
            clear();
            return;
        }
        fadeTo(0.0f, true);
    }
    // The message, its pill, action and dismiss at `target` presence, eased
    // there (`animate`) or at once.
    void fadeTo(float target, bool animate) {
        const auto now = motion::style::animationClock();
        presenceFrom = presence(now);
        presenceTarget = target;
        presenceStart = animate ? now : now - 1000.0;
        if (!animate) {
            fading.reset();
            applyPresence();
            return;
        }
        if (!fading.has_value()) { fading.emplace(this, [this] { fadeStep(); }); }
        fadeStep();
    }
    float presence(double now) const {
        const auto arriving = presenceTarget > presenceFrom;
        const auto t = static_cast<float>(juce::jlimit(0.0, 1.0, (now - presenceStart) / (arriving ? 150.0 : 120.0)));
        static const auto in = juce::Easings::createCubicBezier(.22f, .8f, .25f, 1.0f), out = juce::Easings::createCubicBezier(.4f, 0.0f, .2f, 1.0f);
        return presenceFrom + (presenceTarget - presenceFrom) * (arriving ? in(t) : out(t));
    }
    void applyPresence() {
        const auto alpha = presence(motion::style::animationClock());
        for (auto* part : std::initializer_list<juce::Component*> {&message, &action, &dismiss}) { part->setAlpha(alpha); }
        repaint(pill.expanded(2));
    }
    void fadeStep() {
        applyPresence();
        if (motion::style::animationClock() - presenceStart < (presenceTarget > 0.0f ? 150.0 : 120.0)) { return; }
        fading.reset();
        if (presenceTarget == 0.0f) { clear(); }
    }
    // A problem's pill: its peak held for 250 ms, then easing to the resting
    // tint over 550 ms. An error's peak is stronger, as red is darker than
    // orange, so the two flash equally bright.
    static constexpr double flashHold = 250, flashSettle = 550;
    float problemFill() const {
        constexpr float rest = .12f;
        const auto peak = current == Kind::error ? .65f : .45f;
        if (!frames.has_value()) { return rest; }
        const auto elapsed = motion::style::animationClock() - flashStart;
        if (elapsed < flashHold) { return peak; }
        static const auto ease = juce::Easings::createEaseOut();
        const auto progress = static_cast<float>(std::min(1.0, (elapsed - flashHold) / flashSettle));
        return juce::jmap(ease(progress), peak, rest);
    }
    void flashStep() {
        repaint(pill);
        if (motion::style::animationClock() - flashStart >= flashHold + flashSettle) { frames.reset(); }
    }
    // The task's line again, as it was when a problem showed over it.
    void resumeTask() {
        interrupted = false;
        stopTimer();
        frames.reset();
        auto line = std::move(taskLine);
        taskLine = {};
        current = Kind::notice;
        message.setText(line.text, juce::dontSendNotification);
        message.setTooltip({});
        message.setColour(juce::Label::textColourId, osci::Colours::textMuted());
        dismiss.setVisible(false);
        onAction = std::move(line.act);
        action.setButtonText(line.actionLabel);
        action.setTitle(line.actionLabel);
        action.setVisible(line.actionLabel.isNotEmpty() && onAction != nullptr);
        resized();
        repaint();
    }

    juce::Label message, stats;
    juce::String statsDetails;
    juce::TextButton action, overload, pace, webcam;
    int livePace = 0;
    int webcamsOn = 0, soundsOn = 0;
    bool recording = false;
    std::function<void()> onAction;
    juce::Rectangle<int> pill;
    osci::CloseButton dismiss {"Dismiss message"};
    Kind current = Kind::notice;
    struct Held {
        juce::String text;
        Kind kind = Kind::notice;
        juce::String actionLabel;
        std::function<void()> act;
        bool working = false;
        bool stays = false;
    };
    bool task = false;
    Held held;
    // A problem shown over a task, and the task's line to come back to.
    bool interrupted = false;
    Held taskLine;
    double flashStart = 0;
    std::optional<juce::VBlankAttachment> frames, fading;
    float presenceFrom = 1.0f, presenceTarget = 1.0f;
    double presenceStart = 0.0;
};

