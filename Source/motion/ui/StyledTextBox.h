#pragma once

#include "MotionStyle.h"
#include "../model/TextSettings.h"

namespace motion::ui {
// A text box whose words can each be set their own way. JUCE's knows a font
// for each letter put in and no more, so the styles are kept here, moved by
// every edit, and the words put back in when they change; and undo is its own,
// which brings both back.
class StyledTextBox final : public juce::TextEditor {
public:
    // The words or how they are set changed; the caret or the selection moved.
    std::function<void()> onEdited, onMoved;

    // Letters that are no part of the words, such as a lyric's times: shown
    // small and in green, and never styled. With it the page is a list, from
    // the left whatever the alignment, with the caret's row lit. Set before
    // the content.
    std::function<std::vector<juce::Range<int>>(const juce::String&)> findAside;

    void setContent(const juce::String& text, const TextSettings& how) {
        settings = how;
        words = text;
        lookAside();
        done.clear();
        undone.clear();
        render(true);
    }
    const TextSettings& current() const { return settings; }

    // Changes how the text is set. What `change` does more than once under
    // one `joining` name, without anything between, is undone together.
    void restyle(const juce::String& joining, const std::function<void(TextSettings&)>& change) {
        auto next = settings;
        change(next);
        next.parts = wordsOnly(std::move(next.parts));
        if (next == settings) { return; }
        remember(joining);
        settings = std::move(next);
        render(false);
        if (onEdited) { onEdited(); }
    }
    // Calls `each(look)` for each stretch of the chosen words set alike.
    template <typename Each>
    void eachChosen(Each&& each) const {
        const auto chosen = getHighlightedRegion();
        auto at = chosen.getStart();
        const auto upTo = [&](int end) {
            styled::eachStretch(settings.parts, at, end, [&](int, int, const LetterStyle& style) { each(style); });
        };
        for (const auto& range : aside) {
            if (range.getEnd() <= at || range.getStart() >= chosen.getEnd()) { continue; }
            if (range.getStart() > at && words.substring(at, range.getStart()).trim().isNotEmpty()) { upTo(range.getStart()); }
            at = range.getEnd();
        }
        if (at < chosen.getEnd() && words.substring(at, chosen.getEnd()).trim().isNotEmpty()) { upTo(chosen.getEnd()); }
    }
    // Ends a run of joined changes: the next starts another step.
    void endJoining() { joined.clear(); }

    // Every edit but JUCE's undo comes through here: typing, pasting, cutting,
    // deleting and input methods.
    void insertTextAtCaret(const juce::String& text) override {
        if (rendering) {
            juce::TextEditor::insertTextAtCaret(text);
            return;
        }
        const auto over = getHighlightedRegion();
        const auto before = getTotalNumChars();
        if (text.isEmpty() && over.isEmpty()) { return; }
        // Letters typed one after another are undone a word at a time.
        const auto typing = text.length() == 1 && over.isEmpty() && !juce::CharacterFunctions::isWhitespace(text[0]);
        const auto deleting = text.isEmpty() && over.getLength() == 1;
        const auto follows = typing ? over.getStart() == lastCaret : over.getEnd() == lastCaret;
        remember((typing || deleting) && (follows || joined.isEmpty()) ? juce::String(typing ? "typing" : "deleting") : juce::String());
        setFont(settings.font(height(), styled::lookForNew(settings.parts, over.getStart(), over.getLength())));
        juce::TextEditor::insertTextAtCaret(text);
        const auto inserted = getTotalNumChars() - before + over.getLength();
        settings.parts = styled::edited(settings.parts, over.getStart(), over.getLength(), inserted);
        words = getText();
        lastCaret = getCaretPosition();
        // What was aside and what is may have changed; most typing only moves it.
        auto expected = aside;
        for (auto& range : expected) {
            if (range.getStart() >= over.getEnd()) { range += inserted - over.getLength(); }
        }
        lookAside();
        if (aside != expected) {
            settings.parts = wordsOnly(std::move(settings.parts));
            render(false);
        }
        if (onEdited) { onEdited(); }
        moved();
    }

    bool undoEdit() { return step(done, undone); }
    bool redoEdit() { return step(undone, done); }

    void paint(juce::Graphics& g) override {
        juce::TextEditor::paint(g);
        if (!findAside) { return; }
        // From the start of the row the caret is in to its end, however many
        // lines that takes here.
        const auto caret = getCaretPosition();
        const auto start = words.substring(0, caret).lastIndexOfChar('\n') + 1;
        const auto next = words.indexOfChar(caret, '\n');
        const auto row = getTextBounds({start, next >= 0 ? next : words.length()}).getBounds();
        if (row.isEmpty()) { return; }
        const auto band = row.withX(0).withWidth(getWidth()).expanded(0, 3).getIntersection(getLocalBounds());
        g.setColour(motion::style::hoverFill());
        g.fillRoundedRectangle(band.toFloat(), motion::style::radiusControl);
    }

    bool keyPressed(const juce::KeyPress& key) override {
        const auto letter = osci::shortcutKey(key);
        if (key.getModifiers().isCommandDown() && (letter == 'Z' || letter == 'Y')) {
            if (letter == 'Y' || key.getModifiers().isShiftDown()) { redoEdit(); } else { undoEdit(); }
            return true;
        }
        const auto taken = juce::TextEditor::keyPressed(key);
        moved();
        return taken;
    }
    void mouseDown(const juce::MouseEvent& event) override {
        juce::TextEditor::mouseDown(event);
        moved();
    }
    void mouseDrag(const juce::MouseEvent& event) override {
        juce::TextEditor::mouseDrag(event);
        moved();
    }
    void mouseUp(const juce::MouseEvent& event) override {
        juce::TextEditor::mouseUp(event);
        moved();
    }
    void mouseDoubleClick(const juce::MouseEvent& event) override {
        juce::TextEditor::mouseDoubleClick(event);
        moved();
    }
    void addPopupMenuItems(juce::PopupMenu& menu, const juce::MouseEvent*) override {
        namespace ids = juce::StandardApplicationCommandIDs;
        const auto chosen = !getHighlightedRegion().isEmpty();
        menu.addItem(ids::cut, "Cut", chosen);
        menu.addItem(ids::copy, "Copy", chosen);
        menu.addItem(ids::paste, "Paste");
        menu.addItem(ids::del, "Delete", chosen);
        menu.addSeparator();
        menu.addItem(ids::selectAll, "Select all");
        menu.addSeparator();
        menu.addItem(ids::undo, "Undo", !done.empty());
        menu.addItem(ids::redo, "Redo", !undone.empty());
    }
    void performPopupMenuAction(int item) override {
        if (item == juce::StandardApplicationCommandIDs::undo) {
            undoEdit();
        } else if (item == juce::StandardApplicationCommandIDs::redo) {
            redoEdit();
        } else {
            juce::TextEditor::performPopupMenuAction(item);
            moved();
        }
    }
    // After the words were set some other way (assistive technology, say):
    // what is the same at each end keeps its styles.
    void catchUp() {
        const auto now = getText();
        if (rendering || now == words) { return; }
        const auto was = words.toUTF32(), is = now.toUTF32();
        const auto before = words.length(), after = now.length(), shorter = std::min(before, after);
        int start = 0, end = 0;
        while (start < shorter && is[start] == was[start]) { ++start; }
        while (end < shorter - start && is[after - 1 - end] == was[before - 1 - end]) { ++end; }
        remember({});
        settings.parts = styled::edited(settings.parts, start, before - start - end, after - start - end);
        words = now;
        lookAside();
        settings.parts = wordsOnly(std::move(settings.parts));
        render(false);
        if (onEdited) { onEdited(); }
        moved();
    }

private:
    struct State {
        juce::String words;
        TextSettings settings;
        juce::Range<int> chosen;
    };
    // How tall the page shows plain letters: a list's smaller, so that more of
    // it is seen.
    float height() const { return findAside ? 21.0f : 28.0f; }
    static constexpr std::size_t mostSteps = 200;

    void remember(const juce::String& joining) {
        undone.clear();
        if (joining.isNotEmpty() && joining == joined && !done.empty()) { return; }
        joined = joining;
        if (done.size() >= mostSteps) { done.erase(done.begin()); }
        done.push_back({words, settings, getHighlightedRegion()});
    }
    bool step(std::vector<State>& from, std::vector<State>& to) {
        if (from.empty()) { return false; }
        to.push_back({words, settings, getHighlightedRegion()});
        const auto state = std::move(from.back());
        from.pop_back();
        const auto again = state.words != words;
        words = state.words;
        settings = state.settings;
        lookAside();
        joined.clear();
        render(again);
        choose(state.chosen);
        if (onEdited) { onEdited(); }
        moved();
        return true;
    }
    void lookAside() { aside = findAside ? findAside(words) : std::vector<juce::Range<int>> {}; }
    StyledParts wordsOnly(StyledParts parts) const {
        for (const auto& range : aside) {
            parts = styled::restyled(parts, range.getStart(), range.getEnd(), [](LetterStyle& style) { style = {}; });
        }
        return parts;
    }
    void choose(juce::Range<int> range) {
        setCaretPosition(range.getStart());
        if (!range.isEmpty()) { setHighlightedRegion(range); }
        lastCaret = -1;
    }
    void moved() {
        const auto chosen = getHighlightedRegion();
        if (chosen == shown) { return; }
        shown = chosen;
        if (findAside) { repaint(); }
        if (onMoved) { onMoved(); }
    }
    // The words as they are set, the view and what is chosen left where they
    // were. `again`: the words themselves are others.
    void render(bool again) {
        const auto horizontal = findAside ? juce::Justification::left : settings.alignment == 1 ? juce::Justification::horizontallyCentred : settings.alignment == 2 ? juce::Justification::right : juce::Justification::left;
        setJustification(juce::Justification::top | horizontal);
        setLineSpacing(static_cast<float>(std::max(1.0, settings.lineSpacing)));
        const juce::ScopedValueSetter<bool> busy(rendering, true);
        // Each stretch set apart is put in by itself, and JUCE goes over every
        // row again for each: a song is nothing, but a film's subtitles would
        // take a minute. Those show their times as they do their words.
        const auto rowCount = static_cast<std::size_t>(std::count(words.toRawUTF8(), words.toRawUTF8() + words.getNumBytesAsUTF8(), '\n')) + 1;
        const auto quick = [rowCount](std::size_t stretches) { return stretches * rowCount < 100000; };
        const auto apart = quick(2 * (aside.size() + settings.parts.size())) ? aside : std::vector<juce::Range<int>> {};
        const auto parts = quick(2 * settings.parts.size()) ? settings.parts : StyledParts {};
        if (parts.empty() && apart.empty() && !styledBefore && !again) {
            applyFontToAllText(settings.font(height()));
            return;
        }
        styledBefore = !parts.empty() || !apart.empty();
        const auto chosen = getHighlightedRegion();
        auto* view = findView();
        const auto looking = view != nullptr ? view->getViewPosition() : juce::Point<int>();
        setText({}, false);
        int at = 0;
        const auto write = [&](int end) {
            styled::eachStretch(parts, at, end, [this](int from, int to, const LetterStyle& style) {
                setFont(settings.font(height(), style));
                juce::TextEditor::insertTextAtCaret(words.substring(from, to));
            });
            at = end;
        };
        const auto ink = findColour(textColourId);
        for (const auto& range : apart) {
            write(range.getStart());
            setColour(textColourId, motion::style::key().withMultipliedAlpha(.85f));
            setFont(settings.font(height() * .62f));
            juce::TextEditor::insertTextAtCaret(words.substring(range.getStart(), range.getEnd()));
            setColour(textColourId, ink);
            at = range.getEnd();
        }
        write(words.length());
        choose(chosen.getIntersectionWith({0, words.length()}));
        if (view != nullptr) { view->setViewPosition(looking); }
    }
    juce::Viewport* findView() const {
        for (auto* child : getChildren()) {
            if (auto* view = dynamic_cast<juce::Viewport*>(child)) { return view; }
        }
        return nullptr;
    }

    TextSettings settings;
    juce::String words, joined;
    std::vector<State> done, undone;
    std::vector<juce::Range<int>> aside;
    juce::Range<int> shown;
    int lastCaret = -1;
    bool rendering = false, styledBefore = false;
};
}
