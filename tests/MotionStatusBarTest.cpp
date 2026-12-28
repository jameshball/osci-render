#include <JuceHeader.h>
#include "../Source/motion/ui/ImportStrip.h"
#include "../Source/motion/ui/StatusBar.h"

// The status bar is the one place a problem is said: one shown during a task
// (an export) shows at once, and the task's line comes back when it goes.
class MotionStatusBarTest final : public juce::UnitTest {
public:
    MotionStatusBarTest() : juce::UnitTest("Motion status bar", "Motion") {}

    void runTest() override {
        juce::MessageManager::getInstance();
        const auto named = [](juce::Component& root, const juce::String& name) -> juce::Component* {
            for (auto* child : root.getChildren()) {
                if (child->getName() == name) { return child; }
            }
            return nullptr;
        };
        const auto line = [&](MotionStatusBar& bar) { return dynamic_cast<juce::Label*>(named(bar, "Status message"))->getText(); };
        const auto actionShown = [&](MotionStatusBar& bar) {
            auto* action = dynamic_cast<juce::TextButton*>(named(bar, "Status action"));
            return action->isVisible() ? action->getButtonText() : juce::String();
        };

        beginTest("Preparing a source is only said when it takes a while, and then for long enough to read");
        {
            const auto shownFor = [](double busyFor, bool slow) {
                MotionImportPatience patience;
                std::vector<double> shown;
                for (double now = 1000; now < 6000; now += 33) {
                    if (patience.update(now < 1000 + busyFor, slow, now)) { shown.push_back(now - 1000); }
                }
                return shown.empty() ? std::pair(-1.0, 0.0) : std::pair(shown.front(), shown.back() - shown.front());
            };
            expect(shownFor(400, false).first < 0, "something quick never shows");
            const auto barely = shownFor(550, false);
            expect(barely.first >= 500 && barely.first < 540 && barely.second > 440 && barely.second < 560, "what only just does stays to be read");
            const auto known = shownFor(3000, true);
            expect(known.first == 0 && known.second > 2950 && known.second < 3250, "what is known to be slow is said at once, and goes when it is done");
            MotionImportPatience late;
            expect(!late.update(true, false, 1000) && !late.update(true, false, 1400) && late.update(true, false, 1800), "nor is it put off by a window told of it seldom");
            MotionImportPatience patience;
            auto changes = 0;
            auto last = false;
            for (double now = 1000; now < 5000; now += 33) {
                // Changes made one after another, each quick.
                const auto is = patience.update(std::fmod(now, 300) > 60, false, now);
                changes += is != last ? 1 : 0;
                last = is;
            }
            expectEquals(changes, 1, "work that goes on in short steps comes up once");
        }

        beginTest("One strip says what is being prepared, and how many more are waiting");
        {
            MotionImportStrip strip;
            strip.setBounds(0, 0, 900, MotionImportStrip::height);
            auto* cancel = dynamic_cast<juce::TextButton*>(named(strip, "Cancel import"));
            auto stopped = false;
            strip.onCancel = [&] { stopped = true; };
            strip.show("clip.mp4", "Preparing", .4);
            expectEquals(cancel->getButtonText(), juce::String("Cancel"));
            strip.show("clip.mp4", "Preparing", .4, 2);
            expectEquals(cancel->getButtonText(), juce::String("Cancel all"));
            cancel->onClick();
            expect(stopped);
            strip.stopping();
            expect(!cancel->isEnabled(), "asked for once");
            strip.show("next.mp4", "Preparing", .4);
            expect(cancel->isEnabled());
        }

        beginTest("The beam is only said to be overloaded by frames that are prepared");
        {
            MotionOverloadMark mark;
            for (int step = 0; step < 100; ++step) { expect(!mark.update(true, false, step * 33.0), "not while they still draw every line"); }
            expect(!mark.update(true, true, 3300), "nor by what was drawn just before one was");
            expect(mark.update(true, true, 3333), "but by one that is, and still too much");
            expect(mark.update(false, true, 4000) && mark.update(true, false, 4700), "for a moment after");
            expect(!mark.update(true, false, 4900));
        }

        beginTest("A live picture says how slow it is once it has been slow for a while, and not when it keeps up");
        {
            MotionLivePace pace;
            double now = 0, made = 0;
            const auto run = [&](double seconds, double rate) {
                auto said = 0;
                for (const auto end = now + seconds * 1000; now < end; now += 33) {
                    made += rate * .033;
                    said = pace.update(static_cast<std::uint64_t>(made), now);
                }
                return said;
            };
            expectEquals(run(5, 58), 0, "a frame lost now and then is nothing to say");
            expectEquals(run(1, 12), 0, "nor is one slow second");
            expectWithinAbsoluteError(run(3, 12), 12, 1);
            expect(run(3, 44) >= 43, "it doesn't come and go around one speed");
            expectEquals(run(3, 58), 0);
            expectEquals(run(4, 0), 1, "one that never comes is still said");
            expectEquals(pace.update({}, now), 0, "with nothing coming in, nothing is late");
            expectEquals(pace.update(static_cast<std::uint64_t>(made), now + 33), 0);
            MotionStatusBar bar;
            bar.setBounds(0, 0, 900, 20);
            auto* mark = dynamic_cast<juce::TextButton*>(named(bar, "Live pace"));
            expect(!mark->isVisible());
            bar.setLivePace(12);
            expect(mark->isVisible() && mark->getButtonText() == "Live at 12 fps");
            bar.setLivePace(0);
            expect(!mark->isVisible());
        }

        beginTest("A problem during a task shows at once, and the task's line comes back when it goes");
        {
            MotionStatusBar bar;
            bar.setBounds(0, 0, 900, 20);
            auto cancelled = false;
            bar.showTask("Exporting a.wav · 0%", "Cancel", [&] { cancelled = true; });
            bar.show("A notice", MotionStatusBar::Kind::notice);
            expectEquals(line(bar), juce::String("Exporting a.wav · 0%"), "A notice waits behind the task");
            bar.show("Couldn't read \"abc\" as a length", MotionStatusBar::Kind::error);
            expectEquals(line(bar), juce::String("Couldn't read \"abc\" as a length"));
            expectEquals(bar.text(), juce::String("Couldn't read \"abc\" as a length"));
            expectEquals(actionShown(bar), juce::String(), "The task's Cancel is not the problem's");
            bar.updateTask("Exporting a.wav · 40%");
            expectEquals(line(bar), juce::String("Couldn't read \"abc\" as a length"), "The task's progress doesn't cover the problem");
            bar.clear();
            expectEquals(line(bar), juce::String("Exporting a.wav · 40%"), "Dismissed: the task's latest line");
            expectEquals(actionShown(bar), juce::String("Cancel"));
            dynamic_cast<juce::TextButton*>(named(bar, "Status action"))->triggerClick();
            juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
            expect(cancelled, "Cancel still cancels the task");
            bar.endTask();
        }

        beginTest("A problem shown when a task ends stays");
        {
            MotionStatusBar bar;
            bar.setBounds(0, 0, 900, 20);
            bar.showTask("Exporting b.mp4 · 0%", "Cancel", [] {});
            bar.show("The export failed: disk full", MotionStatusBar::Kind::error);
            bar.endTask();
            expectEquals(line(bar), juce::String("The export failed: disk full"));
            bar.clear();
            expectEquals(line(bar), juce::String());
        }
    }
};

static MotionStatusBarTest motionStatusBarTest;
