#include <JuceHeader.h>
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

        beginTest("The beam is only said to be overloaded by frames that are prepared");
        {
            MotionOverloadMark mark;
            for (int step = 0; step < 100; ++step) { expect(!mark.update(true, false, step * 33.0), "not while they still draw every line"); }
            expect(!mark.update(true, true, 3300), "nor by what was drawn just before one was");
            expect(mark.update(true, true, 3333), "but by one that is, and still too much");
            expect(mark.update(false, true, 4000) && mark.update(true, false, 4700), "for a moment after");
            expect(!mark.update(true, false, 4900));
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
