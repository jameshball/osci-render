#pragma once

#include "MotionIcons.h"
#include "SceneEditing.h"
#include "ScrubField.h"
#include "StyledTextBox.h"
#include "../model/TextSettings.h"

// Edits a text source inside the Scene, like the drawing editor: a type bar
// under the header (font, size, style, alignment, spacing), the words in their
// fonts on the dark page, and the count or a problem in a strip at the foot.
// The bar's font, size, bold and italic are about the words selected, when
// some are; the rest of it is always about the whole text.
// The Scope shows the beam as you type. Per-character animation lives in the
// clip's Properties.
class MotionTextSourceEditor final : public juce::Component, public motion::ui::SceneEditing {
public:
    // A new text is in the project as it's typed. What couldn't be prepared
    // isn't, changed since or not.
    bool edited() const override { return !creating && (failed || text.getText() != original || !(currentSettings() == originalSettings)); }
    void finish() override {
        if (!doneButton.isEnabled()) {
            if (!edited() && onCancel) { onCancel(); }
            return;
        }
        if (onDone) { onDone(text.getText(), currentSettings()); }
    }

    // `aside`: which of the letters aren't words (see StyledTextBox).
    // `creating`: a new text, in the project from its first letter (as a
    // drawing is from its first stroke); Done ends the typing.
    MotionTextSourceEditor(const juce::String& initial, const juce::String& title, motion::TextSettings initialSettings, const juce::String& preparationError, bool creating = false, std::function<std::vector<juce::Range<int>>(const juce::String&)> aside = {})
        : original(initial), originalSettings(initialSettings), creating(creating), failed(preparationError.isNotEmpty()) {
        setName("Text editor");
        setWantsKeyboardFocus(true);
        cancelButton.setButtonText("Cancel");
        cancelButton.onClick = [this] { if (onCancel) { onCancel(); } };
        doneButton.setName(creating ? "Done" : "Apply text");
        doneButton.setTitle(creating ? "Done" : "Apply text");
        doneButton.setButtonText(creating ? "Done" : "Apply");
        doneButton.setTooltip((creating ? "Finish the text (" : "Apply the text (") + motion::style::shortcutText("Cmd+Return") + ")");
        motion::style::makePrimary(doneButton);
        doneButton.onClick = [this] { finish(); };
        for (auto* button : {&cancelButton, &doneButton}) { addAndMakeVisible(button); }

        families = juce::Font::findAllTypefaceNames();
        families.sort(true);
        family.setName("Text font family");
        family.addItem("Default font", 1);
        for (int i = 0; i < families.size(); ++i) { family.addItem(families[i], i + 2); }
        const auto known = [this](const juce::String& name) {
            if (name.isEmpty() || families.contains(name)) { return; }
            families.add(name);
            family.addItem(name + " (not installed)", families.size() + 1);
        };
        known(initialSettings.family);
        for (const auto& part : initialSettings.parts) { known(part.look.family.value_or(juce::String())); }
        family.setColour(juce::ComboBox::backgroundColourId, osci::Colours::veryDark());
        sourceName = title;
        family.setColour(juce::ComboBox::outlineColourId, juce::Colours::transparentBlack);
        family.onChange = [this] {
            const auto id = family.getSelectedId();
            if (id == 0) { return; }
            const auto name = id >= 2 && id - 2 < families.size() ? families[id - 2] : juce::String();
            text.restyle({}, [this, name](motion::TextSettings& settings) {
                if (chosen().isEmpty()) {
                    settings.family = name;
                } else {
                    restyleChosen(settings, [&](motion::LetterStyle& look) { look.family = name; });
                }
            });
            text.grabKeyboardFocus();
        };
        size.setSpec(sizeSpec);
        size.setName("Text size");
        size.onChange = [this](double percent) { setSize(percent); };
        size.onCommit = [this](double percent) {
            setSize(percent);
            text.endJoining();
        };
        size.onEnd = [this] { text.endJoining(); };
        size.onCancel = [this] { if (!chosen().isEmpty()) { setSize(size.getValue()); } };
        addAndMakeVisible(size);
        for (auto [button, flag] : {std::pair {&bold, motion::TextSettings::bold}, std::pair {&italic, motion::TextSettings::italic}}) {
            button->setClickingTogglesState(true);
            button->onClick = [this, button, flag] { setFlag(flag, button->getToggleState()); };
        }
        for (auto [button, value] : {std::pair {&alignLeft, 0}, std::pair {&alignCentre, 1}, std::pair {&alignRight, 2}}) {
            button->setRadioGroupId(71);
            button->setClickingTogglesState(true);
            button->onClick = [this, value] { text.restyle({}, [value](motion::TextSettings& settings) { settings.alignment = value; }); };
        }
        for (auto [field, spec, tip] : {std::tuple {&lineSpacing, &lineSpacingSpec, "Line spacing, in line heights"}, std::tuple {&tracking, &trackingSpec, "Extra space between letters"}}) {
            field->setSpec(*spec);
            field->setTooltip(tip);
            field->onChange = [this](double) { readFields(); };
            field->onCommit = [this](double) { readFields(); };
            // Escape mid-drag has put the field back: so are the settings.
            field->onCancel = [this] { readFields(); };
            addAndMakeVisible(*field);
        }
        wrap.setSpec(wrapSpec);
        wrap.setName("Text wrap");
        wrap.setTooltip("The most letters in a row before it goes on to the next. 0 for as many as there are");
        wrap.setNotation({[](double letters) { return letters < 1 ? juce::String("Off") : juce::String(juce::roundToInt(letters)); },
            [](const juce::String& typed) -> std::optional<double> { return typed.trim().equalsIgnoreCase("off") ? 0.0 : motion::ui::parseNumber(typed); },
            [](const juce::String& typed) { return motion::ui::typeInstead(typed, "Type a number, or Off"); }});
        wrap.onChange = [this](double) { readFields(); };
        wrap.onCommit = wrap.onChange;
        wrap.onCancel = [this] { readFields(); };
        // Only lyrics have rows to break: a title's are where it is typed.
        const auto rows = aside != nullptr;
        addChildComponent(wrap);
        wrap.setVisible(rows);
        lineSpacing.setName("Text line spacing");
        tracking.setName("Text tracking");
        for (auto* caption : {&sizeCaption, &lineCaption, &trackingCaption, &wrapCaption}) {
            caption->setFont(motion::style::caption());
            caption->setColour(juce::Label::textColourId, osci::Colours::textMuted());
            caption->setJustificationType(juce::Justification::centredRight);
            addAndMakeVisible(*caption);
        }
        wrapCaption.setVisible(rows);
        for (auto* button : std::initializer_list<juce::Component*> {&family, &bold, &italic, &alignLeft, &alignCentre, &alignRight}) { addAndMakeVisible(button); }

        text.setName("Source text");
        text.setMultiLine(true);
        text.setReturnKeyStartsNewLine(true);
        // Escape is the editor's.
        text.setEscapeAndReturnKeysConsumed(false);
        text.setScrollbarsShown(true);
        text.setColour(juce::TextEditor::backgroundColourId, juce::Colours::transparentBlack);
        text.setColour(juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
        text.setColour(juce::TextEditor::focusedOutlineColourId, juce::Colours::transparentBlack);
        text.setColour(juce::TextEditor::textColourId, osci::Colours::text());
        // The words start on the page's inset, like the type bar above.
        text.setIndents(0, 4);
        if (creating) { text.setTextToShowWhenEmpty("Type your text", osci::Colours::textMuted()); }
        text.onTextChange = [this] { text.catchUp(); };
        text.onEdited = [this] { changed(); };
        text.onMoved = [this] { refreshControls(); };
        addAndMakeVisible(text);
        text.findAside = std::move(aside);
        text.setContent(initial, initialSettings);
        clear.setName("Clear style");
        clear.setTitle(clear.getName());
        clear.setTooltip("Set these words like the rest");
        clear.onClick = [this] { clearStyle(); };
        addChildComponent(clear);
        status.setName("Text status");
        status.setFont(motion::style::caption());
        status.setJustificationType(juce::Justification::centredRight);
        addAndMakeVisible(status);
        error = preparationError.contains("geometry budget") ? "Too detailed to prepare: try a simpler font or shorter text." : preparationError;
        changed(false);
    }

    std::function<void(const juce::String&, const motion::TextSettings&)> onDone;
    std::function<void()> onCancel, onChanged;
    juce::String currentText() const { return text.getText(); }
    const motion::TextSettings& currentSettings() const { return text.current(); }
    // What its name ends in: .txt, or a lyric file's own.
    void setFileKind(const juce::String& extension) {
        fileKind = extension;
        repaint();
    }
    // The name the header shows (a new text's follows its first line).
    void setSourceName(const juce::String& name) {
        if (name == sourceName) { return; }
        sourceName = name;
        repaint();
    }
    void focusText() { text.grabKeyboardFocus(); text.moveCaretToEnd(); }
    // Puts the caret at the end of a row, counted from 0.
    void showRow(int row) {
        const auto written = text.getText();
        auto end = written.indexOfChar('\n');
        for (; row > 0 && end >= 0; --row) { end = written.indexOfChar(end + 1, '\n'); }
        text.grabKeyboardFocus();
        text.setCaretPosition(end >= 0 ? end : written.length());
    }


    void resized() override {
        titleArea = motion::style::sceneEditor::layoutHeader(getLocalBounds(), doneButton, cancelButton);
        auto page = motion::style::sceneEditor::page(getLocalBounds());
        // The type bar spans the page under the header: the font and its
        // style, alignment, then spacing. A narrow Scene folds it onto two
        // lines, and a narrower one onto three.
        constexpr int cell = motion::icons::ToolStrip::cell, groupGap = motion::icons::ToolStrip::groupGap;
        const int fieldsWidth = 34 + 58 + 8 + 56 + 58 + (wrap.isVisible() ? 8 + 38 + 46 : 0);
        constexpr int styleWidth = 2 * cell, alignWidth = 3 * cell;
        constexpr int sizeWidth = 34 + 58;
        const int oneLine = 150 + sizeWidth + groupGap + styleWidth + groupGap + alignWidth + groupGap + fieldsWidth;
        const auto room = page.getWidth() - 2 * motion::style::sceneEditor::inset;
        twoLines = room < oneLine;
        const auto threeLines = twoLines && room < alignWidth + groupGap + fieldsWidth;
        bar = page.removeFromTop((threeLines ? 3 : twoLines ? 2 : 1) * cell + 2 * barInset);
        separators.clear();
        const auto separate = [&](juce::Rectangle<int>& line) {
            separators.push_back(juce::Rectangle<float>(static_cast<float>(line.getX() + groupGap / 2), static_cast<float>(line.getY() + 5), 1.0f, static_cast<float>(cell - 10)));
            line.removeFromLeft(groupGap);
        };
        const auto spacing = [&](juce::Rectangle<int>& line) {
            lineCaption.setBounds(line.removeFromLeft(34).withTrimmedRight(4));
            lineSpacing.setBounds(line.removeFromLeft(58).reduced(0, 3));
            line.removeFromLeft(8);
            trackingCaption.setBounds(line.removeFromLeft(56).withTrimmedRight(4));
            tracking.setBounds(line.removeFromLeft(58).reduced(0, 3));
        };
        const auto wrapping = [&](juce::Rectangle<int>& line) {
            wrapCaption.setBounds(line.removeFromLeft(38).withTrimmedRight(4));
            wrap.setBounds(line.removeFromLeft(46).reduced(0, 3));
        };
        constexpr auto inset = motion::style::sceneEditor::inset;
        auto inner = bar.reduced(inset, barInset);
        auto first = inner.removeFromTop(cell);
        family.setBounds(first.removeFromLeft(twoLines ? first.getWidth() - sizeWidth - groupGap - styleWidth : std::min(200, room - (oneLine - 150))).reduced(0, 3));
        sizeCaption.setBounds(first.removeFromLeft(34).withTrimmedRight(4));
        size.setBounds(first.removeFromLeft(58).reduced(0, 3));
        separate(first);
        bold.setBounds(first.removeFromLeft(cell));
        italic.setBounds(first.removeFromLeft(cell));
        auto second = twoLines ? inner.removeFromTop(cell) : first;
        if (!twoLines) { separate(second); }
        for (auto* button : {&alignLeft, &alignCentre, &alignRight}) { button->setBounds(second.removeFromLeft(cell)); }
        if (threeLines) {
            // Wrap beside the alignment, which it goes with, and spacing below.
            if (wrap.isVisible()) {
                separate(second);
                wrapping(second);
            }
            auto third = inner.removeFromTop(cell);
            spacing(third);
        } else {
            separate(second);
            spacing(second);
            if (wrap.isVisible()) {
                second.removeFromLeft(8);
                wrapping(second);
            }
        }
        footer = page.removeFromBottom(footerHeight);
        auto foot = footer.reduced(inset, 0);
        clear.setBounds(foot.removeFromLeft(clear.idealWidth()));
        status.setBounds(foot);
        text.setBounds(page.reduced(inset, motion::style::padding));
    }

    void paint(juce::Graphics& g) override {
        motion::style::sceneEditor::paint(g, getLocalBounds(), titleArea, creating && text.getText().trim().isEmpty() ? juce::String() : sourceName + fileKind, creating ? "New text" : "Editing", error.isNotEmpty());
        // The type bar and the foot are bands of the panel's surface.
        for (const auto& band : {bar, footer}) {
            g.setColour(osci::Colours::surface());
            g.fillRect(band);
        }
        g.setColour(motion::style::hairline());
        g.fillRect(bar.withTop(bar.getBottom() - 1));
        g.fillRect(footer.withHeight(1));
        g.setColour(motion::style::hairline());
        for (const auto& separator : separators) { g.fillRect(separator); }
    }

    bool keyPressed(const juce::KeyPress& key) override {
        const auto command = key.getModifiers().isCommandDown();
        if (command && key.getKeyCode() == juce::KeyPress::returnKey) { finish(); return true; }
        // Escape leaves an untouched text; edits need Cancel, so typing is never
        // lost. A new text is in the project already: Escape finishes it, as
        // leaving a text box does elsewhere.
        if (key == juce::KeyPress::escapeKey) {
            if (creating && text.getText().trim().isNotEmpty()) {
                finish();
            } else if (text.getText() == original && currentSettings() == originalSettings && onCancel) {
                onCancel();
            }
            return true;
        }
        if (command && styleKey(key)) { return true; }
        // With a field in use rather than the words, undo is still the words'.
        const auto letter = osci::shortcutKey(key);
        if (command && (letter == 'Z' || letter == 'Y')) {
            if (letter == 'Y' || key.getModifiers().isShiftDown()) { text.redoEdit(); } else { text.undoEdit(); }
            return true;
        }
        return motion::style::sceneEditor::keeps(key);
    }

private:
    // Takes the selected words' own style away: green words, with their keys.
    struct ClearButton final : juce::Button {
        ClearButton() : juce::Button({}) { setWantsKeyboardFocus(false); setMouseCursor(juce::MouseCursor::PointingHandCursor); }
        const juce::String keys = motion::style::shortcutText("Cmd+\\");
        int wordsWidth() const { return juce::roundToInt(std::ceil(juce::TextLayout::getStringWidth(motion::style::caption(), "Clear style"))); }
        int idealWidth() const { return wordsWidth() + 10 + juce::roundToInt(std::ceil(juce::TextLayout::getStringWidth(motion::style::caption(), keys))) + 2; }
        void paintButton(juce::Graphics& g, bool over, bool down) override {
            auto area = getLocalBounds();
            g.setFont(motion::style::caption());
            g.setColour(motion::style::accent().brighter(down ? .35f : over ? .2f : 0.0f));
            g.drawText("Clear style", area.removeFromLeft(wordsWidth() + 10), juce::Justification::centredLeft, false);
            g.setColour(osci::Colours::textMuted());
            g.drawText(keys, area, juce::Justification::centredLeft, false);
        }
    };

    juce::Range<int> chosen() const { return text.getHighlightedRegion(); }
    // Changes the selected words' look; what is then the text's own isn't
    // theirs, so it goes on following it.
    template <typename Change>
    void restyleChosen(motion::TextSettings& settings, Change&& change) const {
        settings.parts = motion::styled::restyled(settings.parts, chosen().getStart(), chosen().getEnd(), [&](motion::LetterStyle& look) {
            change(look);
            if (look.family == settings.family) { look.family.reset(); }
            if (look.style == settings.style) { look.style.reset(); }
        });
    }
    void setSize(double percent) {
        if (chosen().isEmpty()) { return; }
        text.restyle("size", [&](motion::TextSettings& settings) { restyleChosen(settings, [&](motion::LetterStyle& look) { look.size = std::clamp(percent / 100, motion::LetterStyle::smallest, motion::LetterStyle::largest); }); });
    }
    void setFlag(int flag, bool on) {
        text.restyle({}, [&](motion::TextSettings& settings) {
            const auto set = [&](int style) { return on ? style | flag : style & ~flag; };
            if (chosen().isEmpty()) {
                settings.style = set(settings.style);
            } else {
                restyleChosen(settings, [&](motion::LetterStyle& look) { look.style = set(look.style.value_or(settings.style)); });
            }
        });
    }
    void clearStyle() {
        text.restyle({}, [&](motion::TextSettings& settings) { restyleChosen(settings, [](motion::LetterStyle& look) { look = {}; }); });
    }
    // Bold, italic, bigger, smaller and cleared, by their keys.
    bool styleKey(const juce::KeyPress& key) {
        const auto letter = osci::shortcutKey(key);
        const auto shift = key.getModifiers().isShiftDown();
        if (letter == 'B') { setFlag(motion::TextSettings::bold, !bold.getToggleState()); return true; }
        if (letter == 'I') { setFlag(motion::TextSettings::italic, !italic.getToggleState()); return true; }
        if (letter == '\\') { clearStyle(); return true; }
        const auto bigger = letter == '>' || (shift && letter == '.'), smaller = letter == '<' || (shift && letter == ',');
        if (!bigger && !smaller) { return false; }
        const auto step = bigger ? .1 : -.1;
        text.restyle({}, [&](motion::TextSettings& settings) {
            restyleChosen(settings, [&](motion::LetterStyle& look) { look.size = std::clamp(std::round((look.size + step) * 100) / 100, motion::LetterStyle::smallest, motion::LetterStyle::largest); });
        });
        return true;
    }
    void readFields() {
        const auto spacing = std::round(std::clamp(lineSpacing.getValue(), lineSpacingSpec.minimum, lineSpacingSpec.maximum) * 20.0) / 20.0;
        const auto apart = std::round(std::clamp(tracking.getValue(), trackingSpec.minimum, trackingSpec.maximum) * 100.0) / 100.0;
        text.restyle("spacing", [&](motion::TextSettings& settings) {
            settings.lineSpacing = spacing;
            settings.tracking = apart;
            settings.wrap = juce::roundToInt(wrap.getValue());
        });
    }
    void refreshControls() {
        const auto& settings = currentSettings();
        // How the selected words are set, and whether they all are.
        const auto words = chosen();
        std::optional<juce::String> name;
        std::optional<double> tall;
        auto style = motion::TextSettings::bold | motion::TextSettings::italic;
        bool names = false, sizes = false;
        text.eachChosen([&](const motion::LetterStyle& look) {
            const auto own = look.family.value_or(settings.family);
            names = names || (name.has_value() && *name != own);
            sizes = sizes || (tall.has_value() && *tall != look.size);
            name = name.value_or(own);
            tall = tall.value_or(look.size);
            style &= look.style.value_or(settings.style);
        });
        const auto any = name.has_value();
        if (!any) { style = settings.style; }
        const auto shown = name.value_or(settings.family);
        if (names) {
            family.setText("Mixed", juce::dontSendNotification);
        } else {
            family.setSelectedId(shown.isEmpty() ? 1 : families.indexOf(shown) + 2, juce::dontSendNotification);
        }
        size.setEnabled(any);
        sizeCaption.setAlpha(any ? 1.0f : .5f);
        size.setTooltip(any ? "How big these words are beside the rest of the text" : "Select some words to make them bigger or smaller than the rest. For the whole text, use Scale in Properties");
        size.setValue(tall.value_or(1) * 100);
        size.setMixed(sizes);
        const auto own = std::any_of(settings.parts.begin(), settings.parts.end(), [&](const auto& part) { return part.start < words.getEnd() && part.end() > words.getStart(); });
        clear.setVisible(own && !words.isEmpty());
        bold.setToggleState((style & motion::TextSettings::bold) != 0, juce::dontSendNotification);
        italic.setToggleState((style & motion::TextSettings::italic) != 0, juce::dontSendNotification);
        alignLeft.setToggleState(settings.alignment == 0, juce::dontSendNotification);
        alignCentre.setToggleState(settings.alignment == 1, juce::dontSendNotification);
        alignRight.setToggleState(settings.alignment == 2, juce::dontSendNotification);
        lineSpacing.setValue(settings.lineSpacing);
        wrap.setValue(settings.wrap);
        tracking.setValue(std::abs(settings.tracking) < 1.0e-9 ? 0.0 : settings.tracking);
        showStatus();
    }
    bool tooLong(int letters) const { return !text.findAside && letters > motion::TextSettings::mostLetters; }
    void showStatus() {
        const auto length = text.getTotalNumChars();
        const auto message = tooLong(length) ? juce::String("Maximum 16,384 characters") : error;
        // Lyrics by their lines, as their times would count among the letters.
        const auto lines = [this] {
            const auto words = text.getText();
            const auto times = text.findAside(words);
            return static_cast<int>(std::count_if(times.begin(), times.end(), [&words](const auto& range) { return words[range.getStart()] == '['; }));
        };
        const auto number = text.findAside ? lines() : length;
        const juce::String counted = text.findAside ? " line" : " character";
        const auto count = chosen().isEmpty() || text.findAside ? juce::String() : juce::String(chosen().getLength()) + " of ";
        status.setColour(juce::Label::textColourId, message.isNotEmpty() ? osci::Colours::danger() : osci::Colours::textMuted());
        status.setText(message.isNotEmpty() ? message : count + juce::String(number) + counted + (number == 1 ? "" : "s"), juce::dontSendNotification);
    }
    void changed(bool notify = true) {
        const auto content = text.getText();
        // A new text is in the project already: Done keeps whatever is there.
        doneButton.setEnabled(content.trim().isNotEmpty() && !tooLong(content.length()) && (creating || edited()));
        if (notify) { error.clear(); }
        refreshControls();
        if (notify) {
            if (onChanged) { onChanged(); }
        }
    }
    static constexpr motion::PropertySpec lineSpacingSpec {"text.lineSpacing", "Line spacing", "Text", "", 0.5, 4.0, 1.2, .05, 2, "\u00d7"};
    static constexpr motion::PropertySpec trackingSpec {"text.tracking", "Tracking", "Text", "", -0.2, 1.0, 0.0, .01, 2, " em"};

    static constexpr motion::PropertySpec wrapSpec {"text.wrap", "Wrap", "Text", "", 0, motion::TextSettings::longestWrap, 24, 1, 0, ""};
    static constexpr motion::PropertySpec sizeSpec {"text.size", "Size", "Text", "", motion::LetterStyle::smallest * 100, motion::LetterStyle::largest * 100, 100, 1, 0, "%"};

    const juce::String original;
    const motion::TextSettings originalSettings;
    const bool creating, failed;
    juce::String error;
    juce::StringArray families;
    static constexpr int barInset = 2, footerHeight = 26;
    juce::String sourceName;
    juce::String fileKind {".txt"};
    juce::Rectangle<int> bar, footer, titleArea;
    std::vector<juce::Rectangle<float>> separators;
    bool twoLines = false;
    juce::Label status, sizeCaption {{}, "Size"}, lineCaption {{}, "Line"}, trackingCaption {{}, "Tracking"}, wrapCaption {{}, "Wrap"};
    juce::TextButton cancelButton, doneButton;
    juce::ComboBox family;
    using Tool = motion::icons::Button;
    Tool bold {"Bold", motion::icons::Icon::bold}, italic {"Italic", motion::icons::Icon::italic};
    Tool alignLeft {"Align left", motion::icons::Icon::alignLeft}, alignCentre {"Align centre", motion::icons::Icon::alignCentre}, alignRight {"Align right", motion::icons::Icon::alignRight};
    motion::ui::ScrubField size, lineSpacing, tracking, wrap;
    ClearButton clear;
    motion::ui::StyledTextBox text;
};
