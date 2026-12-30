#pragma once

#include "FieldNote.h"

namespace motion::ui {
// A label a value is typed into: the tempo, the playhead's time, a clip's
// timing. What can't be used stays as it was typed, the field still being
// edited, with why by it (FieldNote); left like that, the old value comes back.
class TypedLabel : public juce::Label {
public:
    // `field`: what the label is the text of, when that is more than itself.
    explicit TypedLabel(juce::Component* field = nullptr) : note(field != nullptr ? *field : *this) {
        motion::style::inspector::editInPlace(*this);
        note.onWithdraw = [this] { finish(); };
        // Text given to it as if typed (automation).
        onTextChange = [this] {
            const auto text = getText();
            if (onSettled) { onSettled(); }
            type(text);
        };
    }

    // Uses what was typed, or says what is wrong with it.
    std::function<std::optional<Remark>(const juce::String&)> take;
    // Shows the value there is now: after one was taken, and when what was
    // typed is given up.
    std::function<void()> onSettled;
    // Brings it into view, to ask something about a value given to it.
    std::function<void()> onShow;

    // `text` as if typed in and Return pressed (automation, search). A
    // question it raises is asked here, and why it can't be used is said
    // here, in quiet words; false when that couldn't be.
    bool type(const juce::String& text) {
        if (!take || !isEditable() || !isEnabled()) { return false; }
        const juce::Component::SafePointer<TypedLabel> self(this);
        if (onEditorShow != nullptr) { onEditorShow(); }
        const auto remark = take(text);
        if (self == nullptr) { return true; }
        const auto asks = remark.has_value() && remark->kind == Remark::Kind::question;
        if (asks && !isShowing() && onShow) { onShow(); }
        if (asks && isShowing()) {
            showEditor();
            auto* editor = getCurrentTextEditor();
            if (editor == nullptr) { return false; }
            editor->setText(text, false);
            say(*remark, *editor);
            return true;
        }
        finish();
        note.clear();
        if (!remark.has_value()) { return true; }
        if (isShowing()) { note.say(Remark::clamped(remark->words)); }
        return isShowing() || remark->kind == Remark::Kind::clamped;
    }

    FieldNote note;

    bool keyPressed(const juce::KeyPress& key) override {
        if (key.getKeyCode() != juce::KeyPress::tabKey || !isBeingEdited()) { return juce::Label::keyPressed(key); }
        // The value is taken first; one that can't be stays, and a question
        // has the keys next.
        const juce::Component::SafePointer<TypedLabel> self(this);
        if (enter()) {
            if (self != nullptr) { moveKeyboardFocusToSibling(!key.getModifiers().isShiftDown()); }
        } else {
            note.focusChoice();
        }
        return true;
    }
    void inputAttemptWhenModal() override { leave(); }

protected:
    void textEditorReturnKeyPressed(juce::TextEditor&) override { enter(); }
    void textEditorEscapeKeyPressed(juce::TextEditor&) override {
        finish();
        note.clear();
    }
    void textEditorFocusLost(juce::TextEditor&) override { leave(); }
    void textEditorTextChanged(juce::TextEditor& editor) override {
        if (note.asking()) {
            // It asked about another value: that is over, and so is waiting
            // while something else is pressed.
            note.clear();
            enterModalState(false);
        }
        note.calm();
        juce::Label::textEditorTextChanged(editor);
    }

private:
    // Return and Tab: false while what was typed stays to be put right.
    bool enter() {
        auto* editor = getCurrentTextEditor();
        if (editor == nullptr || use(*editor, true)) { return true; }
        editor = getCurrentTextEditor();
        if (editor != nullptr) { editor->selectAll(); }
        return false;
    }
    // Something else was pressed: a question waits for its answer, anything
    // else that can't be used is given up.
    void leave() {
        auto* editor = getCurrentTextEditor();
        if (editor == nullptr || note.asking() || use(*editor, false) || note.asking()) { return; }
        finish();
        note.clear();
    }
    // False when it can't be: said, unless it is being left (`stays` false).
    bool use(juce::TextEditor& editor, bool stays) {
        const juce::Component::SafePointer<TypedLabel> self(this);
        const auto text = editor.getText();
        const auto remark = take && text != getText() ? take(text) : std::nullopt;
        if (self == nullptr) { return true; }
        auto* still = getCurrentTextEditor();
        if (remark.has_value() && remark->kind != Remark::Kind::clamped && still != nullptr) {
            if (stays || remark->kind == Remark::Kind::question) { say(*remark, *still); }
            return false;
        }
        finish();
        if (remark.has_value()) { note.say(*remark); } else { note.clear(); }
        return true;
    }
    void say(const Remark& remark, juce::TextEditor& editor) {
        note.say(remark, &editor);
        // It waits while the rest of the app is used.
        if (note.asking()) { exitModalState(0); }
    }
    void finish() {
        const juce::Component::SafePointer<TypedLabel> self(this);
        hideEditor(true);
        if (self != nullptr && onSettled) { onSettled(); }
    }
};

// A list whose value can be typed too, taken as a TypedLabel's is. The app's
// look (style::LookAndFeel) makes its text field with textField().
class TypedCombo final : public juce::ComboBox, public motion::style::TextFieldMaker {
public:
    std::function<std::optional<Remark>(const juce::String&)> take;
    std::function<void()> onSettled;

    std::unique_ptr<juce::Label> textField() override {
        auto label = std::make_unique<TypedLabel>(this);
        // Within the list's own outline.
        for (const auto id : {juce::TextEditor::outlineColourId, juce::TextEditor::focusedOutlineColourId}) { label->setColour(id, juce::Colours::transparentBlack); }
        label->take = [this](const juce::String& text) { return take ? take(text) : std::nullopt; };
        label->onSettled = [this] { if (onSettled) { onSettled(); } };
        label->note.onOutline = [this](std::optional<juce::Colour> colour) {
            outline = colour;
            repaint();
        };
        return label;
    }
    void paintOverChildren(juce::Graphics& g) override {
        if (!outline.has_value()) { return; }
        g.setColour(*outline);
        g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(.5f), motion::style::radiusControl, 1.0f);
    }

private:
    std::optional<juce::Colour> outline;
};
}
