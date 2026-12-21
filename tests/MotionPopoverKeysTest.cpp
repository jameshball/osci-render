#include <JuceHeader.h>
#include "../Source/motion/ui/PopoverKeys.h"

// Which shortcuts work while a popover is open, once nothing in it used the key.
class MotionPopoverKeysTest : public juce::UnitTest {
public:
    MotionPopoverKeysTest() : juce::UnitTest("Motion popover keys", "Motion") {}

    void runTest() override {
        using motion::ui::BehindPopover;
        using motion::ui::behindPopover;
        const auto command = juce::ModifierKeys::commandModifier;
        const auto shift = juce::ModifierKeys::shiftModifier;
        const auto alt = juce::ModifierKeys::altModifier;

        beginTest("Saving and playing run with the popover open");
        expect(behindPopover(juce::KeyPress('s', command, 0)) == BehindPopover::runs);
        // Linux reports Ctrl with a letter as the lowercase letter, others the capital.
        expect(behindPopover(juce::KeyPress('S', command, 0)) == BehindPopover::runs);
        expect(behindPopover(juce::KeyPress(juce::KeyPress::spaceKey)) == BehindPopover::runs);
        expect(behindPopover(juce::KeyPress(juce::KeyPress::spaceKey, shift, 0)) == BehindPopover::runs);

        beginTest("Undo, redo and keys that go elsewhere close it first");
        for (const auto& key : {juce::KeyPress('z', command, 0), juce::KeyPress('z', command | shift, 0), juce::KeyPress('s', command | shift, 0), juce::KeyPress('f', command, 0),
                                juce::KeyPress('p', command | shift, 0), juce::KeyPress('o', command, 0), juce::KeyPress('n', command, 0), juce::KeyPress('i', command, 0), juce::KeyPress('/', command, 0)}) {
            expect(behindPopover(key) == BehindPopover::closesFirst, key.getTextDescription());
        }

        beginTest("Edits and everything else wait while it is open");
        for (const auto& key : {juce::KeyPress(juce::KeyPress::deleteKey), juce::KeyPress(juce::KeyPress::backspaceKey), juce::KeyPress(juce::KeyPress::backspaceKey, shift, 0),
                                juce::KeyPress('d', command, 0), juce::KeyPress('k', command, 0), juce::KeyPress('v', command, 0), juce::KeyPress('k', 0, 0), juce::KeyPress('t', 0, 0),
                                juce::KeyPress(juce::KeyPress::leftKey), juce::KeyPress(juce::KeyPress::escapeKey), juce::KeyPress(juce::KeyPress::returnKey), juce::KeyPress(juce::KeyPress::tabKey),
                                juce::KeyPress('s', command | alt, 0), juce::KeyPress('p', command, 0), juce::KeyPress('f', command | shift, 0), juce::KeyPress(juce::KeyPress::spaceKey, command, 0)}) {
            expect(behindPopover(key) == BehindPopover::waits, key.getTextDescription());
        }
       #if JUCE_MAC
        // Cmd+Ctrl+F is full screen, not search.
        expect(behindPopover(juce::KeyPress('f', command | juce::ModifierKeys::ctrlModifier, 0)) == BehindPopover::waits);
       #endif
    }
};

static MotionPopoverKeysTest motionPopoverKeysTest;
