#pragma once

#include <JuceHeader.h>

namespace motion::ui {
// What a shortcut does while a popover is open, once nothing in the popover
// used the key (its fields keep their own typing, Cmd+Z and Escape). Saving
// and playing leave what the popover shows as it was, so they run and it
// stays open. Undo and redo close it first, as a click on their buttons
// does (the click that closes a popover goes on to the button), since what
// it shows would be out of date. Keys that take you somewhere else (search,
// open, save as, new, import, the shortcuts list) close it first too.
// Everything else waits, so nothing edits the project behind what the
// popover points at.
enum class BehindPopover { waits, runs, closesFirst };

inline BehindPopover behindPopover(const juce::KeyPress& key) {
    const auto modifiers = key.getModifiers();
    const auto shift = modifiers.isShiftDown();
    // Ctrl is a key of its own only where it isn't the command key (macOS).
    const auto ctrl = juce::ModifierKeys::ctrlModifier != juce::ModifierKeys::commandModifier && modifiers.isCtrlDown();
    if (key.getKeyCode() == juce::KeyPress::spaceKey && !modifiers.isCommandDown() && !modifiers.isCtrlDown() && !modifiers.isAltDown()) { return BehindPopover::runs; }
    if (!modifiers.isCommandDown() || ctrl || modifiers.isAltDown()) { return BehindPopover::waits; }
    switch (osci::shortcutKey(key)) {
        case 'S': return shift ? BehindPopover::closesFirst : BehindPopover::runs;
        case 'Z': return BehindPopover::closesFirst;
        case 'P': return shift ? BehindPopover::closesFirst : BehindPopover::waits;
        case 'F': case 'O': case 'N': case 'I': case '/': return shift ? BehindPopover::waits : BehindPopover::closesFirst;
        default: return BehindPopover::waits;
    }
}
}
