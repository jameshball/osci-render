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
