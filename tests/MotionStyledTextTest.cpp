#include <JuceHeader.h>
#include "../Source/motion/cli/Recipe.h"
#include "../Source/motion/import/SourceDecoding.h"
#include "../Source/motion/import/TextLayout.h"
#include "../Source/motion/import/TimedTextFiles.h"
#include "../Source/motion/ui/StyledTextBox.h"

// Words of a text or a lyric with a font, style or size of their own.
class MotionStyledTextTest : public juce::UnitTest {
public:
    MotionStyledTextTest() : juce::UnitTest("Motion styled text", "Motion") {}

    void runTest() override {
        using namespace motion;
        LetterStyle big, heavy;
        big.size = 1.6;
        heavy.style = LetterStyle::bold;

        beginTest("Styles are put on, split, joined and taken away");
        {
            auto parts = styled::restyled({}, 4, 10, [](LetterStyle& look) { look.size = 1.6; });
            expect(parts == StyledParts {{4, 6, big}});
            parts = styled::restyled(parts, 6, 8, [](LetterStyle& look) { look.style = LetterStyle::bold; });
            expectEquals(static_cast<int>(parts.size()), 3);
            expect(parts[1].start == 6 && parts[1].length == 2 && parts[1].look.size == 1.6 && parts[1].look.style == LetterStyle::bold);
            parts = styled::restyled(parts, 6, 8, [](LetterStyle& look) { look.style.reset(); });
            expect(parts == StyledParts {{4, 6, big}}, "joined again");
            expect(styled::restyled(parts, 0, 99, [](LetterStyle& look) { look = {}; }).empty());
            expect(styled::valid(parts) && !styled::valid({{4, 2, big}, {5, 2, big}}) && !styled::valid({{-1, 2, big}}));
        }

        beginTest("Typing in a styled word, or at its end, takes its style; before it, and after deleting it, doesn't");
        {
            const StyledParts parts {{3, 5, big}}; // at MIGHT now
            expect(styled::edited(parts, 5, 0, 2) == StyledParts {{3, 7, big}}, "inside");
            expect(styled::edited(parts, 8, 0, 1) == StyledParts {{3, 6, big}}, "at its end");
            expect(styled::edited(parts, 3, 0, 1) == StyledParts {{4, 5, big}}, "before it");
            expect(styled::edited(parts, 0, 3, 0) == StyledParts {{0, 5, big}}, "what was before it gone");
            expect(styled::edited(parts, 3, 5, 0).empty(), "deleted");
            expect(styled::edited(parts, 3, 5, 2) == StyledParts {{3, 2, big}}, "typed over");
            expect(styled::edited(parts, 1, 4, 1) == StyledParts {{2, 3, big}}, "typed over its start: as the first letter was");
            expect(styled::edited({{0, 2, big}, {4, 2, heavy}}, 2, 2, 0) == StyledParts {{0, 2, big}, {2, 2, heavy}});
        }

        beginTest("The text box keeps words and styles together through typing, pasting and undo");
        {
            ui::StyledTextBox box;
            box.setMultiLine(true);
            box.setReturnKeyStartsNewLine(true);
            box.setSize(400, 300);
            TextSettings settings;
            box.setContent("Paper boats\nat midnight", settings);
            int edits = 0;
            box.onEdited = [&] { ++edits; };
            const auto pick = [&](int start, int end) { box.setHighlightedRegion({start, end}); };
            const auto resize = [&](double size) {
                box.restyle("size", [&](TextSettings& look) {
                    const auto chosen = box.getHighlightedRegion();
                    look.parts = styled::restyled(look.parts, chosen.getStart(), chosen.getEnd(), [&](LetterStyle& each) { each.size = size; });
                });
            };
            pick(15, 23);
            resize(1.2);
            resize(1.6);
            box.endJoining();
            expect(box.current().parts == StyledParts {{15, 8, big}});
            expectEquals(box.getText(), juce::String("Paper boats\nat midnight"));
            expect(box.getHighlightedRegion() == juce::Range<int>(15, 23), "still chosen");
            box.setCaretPosition(0);
            box.insertTextAtCaret("Two ");
            expect(box.current().parts == StyledParts {{19, 8, big}});
            box.setCaretPosition(27);
            for (const auto* letter : {"s", "!"}) { box.insertTextAtCaret(letter); }
            expect(box.current().parts == StyledParts {{19, 10, big}} && box.getText().endsWith("midnights!"));
            expect(box.undoEdit());
            expectEquals(box.getText(), juce::String("Two Paper boats\nat midnight"), "typed together, undone together");
            expect(box.undoEdit() && box.current().parts == StyledParts {{15, 8, big}});
            expect(box.undoEdit() && box.current().parts.empty(), "both sizes were one drag");
            expect(!box.undoEdit());
            for (int step = 0; step < 3; ++step) { expect(box.redoEdit()); }
            expect(!box.redoEdit() && box.current().parts == StyledParts {{19, 10, big}} && box.getText().endsWith("midnights!"));
            pick(19, 29);
            box.insertTextAtCaret({});
            expect(box.current().parts.empty(), "the word deleted, its style goes");
            expect(edits > 8);
        }

        beginTest("A lyric's times are never styled, and are told from its words as it is typed");
        {
            const juce::String song = "[0:01.000 - 0:02.000] <0:01.000>Paper <0:01.500>boats\n[so] it goes";
            const auto times = timedtext::timesIn(song);
            expect(times == std::vector<juce::Range<int>> {{0, 21}, {22, 32}, {38, 48}});
            ui::StyledTextBox box;
            box.setMultiLine(true);
            box.setSize(400, 300);
            box.findAside = timedtext::timesIn;
            box.setContent(song, {});
            const auto all = [&](double size) {
                box.setHighlightedRegion({0, box.getTotalNumChars()});
                box.restyle({}, [&](TextSettings& look) { look.parts = styled::restyled(look.parts, 0, box.getTotalNumChars(), [&](LetterStyle& each) { each.size = size; }); });
            };
            all(1.6);
            for (const auto& range : times) { expect(styled::lookAt(box.current().parts, range.getStart()).plain() && styled::lookAt(box.current().parts, range.getEnd() - 1).plain()); }
            expect(styled::lookAt(box.current().parts, 33) == big && styled::lookAt(box.current().parts, song.length() - 1) == big);
            int stretches = 0;
            box.eachChosen([&](const LetterStyle& look) { expect(look == big, "all the words are alike, whatever is between them"); ++stretches; });
            expect(stretches > 0);
            // A row given times by hand: they're times once they can be read.
            box.setCaretPosition(box.getTotalNumChars());
            for (const auto* text : {"\n", "[0:03 - 0:04", "]", " on"}) { box.insertTextAtCaret(text); }
            const auto end = box.getTotalNumChars();
            expect(styled::lookAt(box.current().parts, end - 6).plain() && styled::lookAt(box.current().parts, end - 1) != LetterStyle {} == false);
            expectEquals(box.getText(), song + "\n[0:03 - 0:04] on");
        }

        beginTest("A bigger word is bigger, on the same line as the rest, and its row has the room");
        {
            TextSettings settings;
            const juce::String text = "Paper boats\nat midnight\nagain";
            const auto plain = textlayout::rows(settings, text, 30);
            settings.parts = {{15, 8, big}};
            const auto styledRows = textlayout::rows(settings, text, 30);
            expectEquals(styledRows.getNumGlyphs(), plain.getNumGlyphs());
            const auto find = [&](const juce::GlyphArrangement& glyphs, juce::juce_wchar letter) {
                for (int index = 0; index < glyphs.getNumGlyphs(); ++index) {
                    if (glyphs.getGlyph(index).getCharacter() == letter) { return glyphs.getGlyph(index); }
                }
                return juce::PositionedGlyph();
            };
            const auto widthOf = [&](const juce::GlyphArrangement& glyphs) {
                const auto d = find(glyphs, 'd');
                return d.getRight() - d.getLeft();
            };
            expectWithinAbsoluteError(widthOf(styledRows) / widthOf(plain), 1.6f, .02f);
            expectWithinAbsoluteError(find(styledRows, 'm').getBaselineY(), find(styledRows, 't').getBaselineY() + 0.0f, 200.0f);
            const auto step = settings.font(30).getHeight() * static_cast<float>(settings.lineSpacing);
            const auto baselines = [&](const juce::GlyphArrangement& glyphs) { return std::array {find(glyphs, 'P').getBaselineY(), find(glyphs, 'm').getBaselineY(), glyphs.getGlyph(glyphs.getNumGlyphs() - 1).getBaselineY()}; };
            const auto was = baselines(plain), now = baselines(styledRows);
            expectWithinAbsoluteError(was[1] - was[0], step, .01f);
            expectWithinAbsoluteError(now[2] - now[0], step * 2.6f, .01f, "one row of the three is 1.6 as tall");
            expect(now[1] - now[0] > step * 1.3f && now[2] - now[1] > step);
        }

        beginTest("Lyrics keep styles in their words, and take them wherever the line goes");
        {
            const juce::String plain = "[0:01.000 - 0:02.000] <0:01.000>Paper <0:01.500><font size=\"160%\">boats</font>\n[0:03.000 - 0:04.000] at <font face=\"Georgia\" style=\"bold italic\">midnight</font>\n<font size=\"50%\">[so] they</font> say\n";
            auto read = timedtext::readPlain(plain);
            expect(static_cast<bool>(read), read.error);
            const auto& lines = read.text.lines;
            expectEquals(lines[1].text, juce::String("at midnight\n[so] they say"));
            expect(lines[0].parts == StyledParts {{6, 5, big}});
            expect(lines[1].parts.size() == 2 && lines[1].parts[0].start == 3 && lines[1].parts[0].look.family == juce::String("Georgia") && lines[1].parts[0].look.style == 3 && lines[1].parts[1].start == 12 && lines[1].parts[1].length == 9);
            expect(lines[0].sung == std::vector<TimedLine::Sung> {{0, 1}, {6, 1.5}});
            expectEquals(timedtext::writePlain(read.text), plain);
            // The second line dragged before the first: its words go with it.
            const auto moved = timedtext::readPlain(timedtext::writePlain(shiftLine(read.text, 0, LinePart::whole, 0, 0, 9).text));
            expect(moved.text == read.text);
            const auto without = withoutLine(read.text, 0);
            expect(timedtext::readPlain(timedtext::writePlain(without.text)).text.lines[0].parts == lines[1].parts);

            // As it is edited: no marks, and back again.
            const auto words = timedtext::wordsOf(plain);
            expect(!words.text.contains("font") && words.text.contains("<0:01.500>boats") && words.parts.size() == 3);
            expectEquals(words.text.substring(words.parts[0].start, words.parts[0].end()), juce::String("boats"));
            expect(timedtext::readPlain(timedtext::plainFrom(words)).text == read.text);
            // A whole row styled, times and all: only the words are.
            const auto whole = timedtext::plainFrom({"[0:01.000 - 0:02.000] Paper boats\nand more", {{0, 42, big}}});
            expectEquals(whole, juce::String("[0:01.000 - 0:02.000] <font size=\"160%\">Paper boats</font>\n<font size=\"160%\">and more</font>"));
            // An end inside a mark doesn't break it.
            const auto inside = timedtext::plainFrom({"[0:01.000 - 0:02.000] a <0:01.500>b &lt; c", {{26, 14, big}}});
            const auto again = timedtext::readPlain(inside);
            expect(again.text.lines[0].text == "a b < c" && again.text.lines[0].sung.size() == 1, inside);
        }

        beginTest("Words that look like marks stay words, and marks inside marks keep to their sizes");
        {
            const juce::String odd = "[0:01.000 - 0:02.000] <i am here\n[0:02.000 - 0:03.000] <0:02.000>then <3 <i am there>";
            const auto words = timedtext::wordsOf(odd);
            expectEquals(words.text, odd);
            expect(words.parts.empty());
            const auto nested = timedtext::readPlain("[0:01.000 - 0:02.000] <font size=\"400%\"><font size=\"400%\">Hi</font></font> <font size=\"25%\"><font size=\"25%\">lo</font></font>");
            const auto& parts = nested.text.lines[0].parts;
            expect(parts.size() == 2 && parts[0].look.size == 4 && parts[1].look.size == .25);
        }

        beginTest("A film's subtitles open, and are typed in, without waiting");
        {
            juce::MemoryOutputStream film;
            constexpr int lineCount = 2000;
            for (int line = 0; line < lineCount; ++line) { film << "[" << timedtext::timeText(line) << " - " << timedtext::timeText(line + .9) << "] Something said, and " << (line % 9 == 0 ? "<font style=\"bold\">something</font>" : "something") << " more of it\n"; }
            const auto plain = film.toUTF8();
            const auto took = [](const auto& work) {
                const auto start = juce::Time::getMillisecondCounterHiRes();
                work();
                return juce::Time::getMillisecondCounterHiRes() - start;
            };
            timedtext::Words words;
            const auto opening = took([&] { words = timedtext::wordsOf(plain); });
            const auto finding = took([&] { expectEquals(static_cast<int>(timedtext::timesIn(words.text).size()), lineCount); });
            const auto closing = took([&] { expect(timedtext::plainFrom(words) == plain); });
            const auto reading = took([&] { expect(timedtext::writePlain(timedtext::readPlain(plain).text) == plain); });
            ui::StyledTextBox box;
            box.setMultiLine(true);
            box.setSize(400, 300);
            box.findAside = timedtext::timesIn;
            TextSettings settings;
            settings.parts = words.parts;
            // JUCE shapes every row of letters once, whatever is done.
            juce::TextEditor plainBox;
            plainBox.setMultiLine(true);
            plainBox.setSize(400, 300);
            plainBox.applyFontToAllText(settings.font(21));
            const auto least = took([&] { plainBox.setText(words.text, false); });
            const auto showing = took([&] { box.setContent(words.text, settings); });
            box.setCaretPosition(box.getTotalNumChars());
            const auto typing = took([&] { box.insertTextAtCaret("s"); });
            logMessage("opening " + juce::String(opening, 1) + ", times " + juce::String(finding, 1) + ", closing " + juce::String(closing, 1) + ", reading " + juce::String(reading, 1) + ", showing " + juce::String(showing, 1) + " (a plain box " + juce::String(least, 1) + ")" + ", typing " + juce::String(typing, 1) + " ms");
            // Generous: this is a debug build.
            expect(opening < 1500 && finding < 800 && closing < 3000 && reading < 4000 && showing < 3 * least + 500 && typing < 3000, "slow");
            // A long song, every other line styled.
            juce::String song;
            StyledParts parts;
            for (int line = 0; line < 120; ++line) {
                song << "[" << timedtext::timeText(line) << " - " << timedtext::timeText(line + .9) << "] ";
                if (line % 2 == 0) { parts.push_back({song.length(), 9, heavy}); }
                song << "Something sung, and on it goes\n";
            }
            settings.parts = parts;
            const auto singing = took([&] { box.setContent(song, settings); });
            logMessage("a song " + juce::String(singing, 1) + " ms");
            expect(singing < 1500, "slow");
        }

        beginTest("What is read from the right keeps its order when a word of it is styled");
        {
            const auto text = juce::String::fromUTF8("\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d \xd7\xa2\xd7\x95\xd7\x9c\xd7\x9d");
            const auto glyphs = textlayout::row({}, 30, text, {{5, 4, heavy}});
            // The first word's letters are right of the second's.
            float first = 0, second = 0;
            int from = 0;
            const auto places = textlayout::placesOf(glyphs, text, text, from);
            std::vector<float> across;
            for (int index = 0; index < glyphs.getNumGlyphs(); ++index) {
                if (!glyphs.getGlyph(index).isWhitespace()) { across.push_back(glyphs.getGlyph(index).getLeft()); }
            }
            expectEquals(static_cast<int>(places.size()), static_cast<int>(across.size()));
            for (std::size_t index = 0; index < std::min(places.size(), across.size()); ++index) { (places[index].word == 0 ? first : second) += across[index] / 4; }
            expect(first > second, juce::String(first) + " and " + juce::String(second));
        }

        beginTest("Subtitle files' bold and italic come with them, and an .ass file's sizes");
        {
            const auto read = [](const juce::String& content, const char* kind) { return timedtext::read({content.toRawUTF8(), content.getNumBytesAsUTF8()}, kind); };
            const auto film = read("1\n00:00:01,000 --> 00:00:02,000\nIt was <i>you</i>, <b>all</b>\n<i>along</i>\n", ".srt");
            const auto& parts = film.text.lines[0].parts;
            expect(film.text.lines[0].text == "It was you, all\nalong" && parts.size() == 3 && parts[0].start == 7 && parts[0].look.style == LetterStyle::italic && parts[1].look.style == LetterStyle::bold && parts[2].start == 16);
            const auto song = read("[V4+ Styles]\nFormat: Name, Fontname, Fontsize, Bold, Italic\nStyle: Main,Arial,40,0,0\nStyle: Shout,Arial,60,-1,0\n\n[Events]\nFormat: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n"
                "Dialogue: 0,0:00:01.00,0:00:02.00,Main,,0,0,0,,Fold the {\\i1}paper{\\i0} twice\nDialogue: 0,0:00:03.00,0:00:04.00,Shout,,0,0,0,,Now\nDialogue: 0,0:00:05.00,0:00:06.00,Main,,0,0,0,,and {\\fs80}big{\\r} again\n", ".ass");
            const auto& lines = song.text.lines;
            expect(lines[0].parts.size() == 1 && lines[0].parts[0].start == 9 && lines[0].parts[0].length == 5 && lines[0].parts[0].look.style == LetterStyle::italic);
            expect(lines[1].parts.size() == 1 && lines[1].parts[0].look.size == 1.5 && lines[1].parts[0].look.style == LetterStyle::bold);
            expect(lines[2].parts.size() == 1 && lines[2].parts[0].start == 4 && lines[2].parts[0].length == 3 && lines[2].parts[0].look.size == 2);
        }

        beginTest("One bigger lyric leaves the size of every other as it was");
        {
            const auto prepared = [&](const juce::String& plain) {
                Asset asset;
                asset.id = 1;
                asset.name = "Song.lyrics";
                asset.extension = ".lyrics";
                asset.textSettings.alignment = 1;
                asset.textSettings.wrap = timedtext::usualWrap;
                asset.data.append(plain.toRawUTF8(), plain.getNumBytesAsUTF8());
                const auto done = decodeAsset(asset);
                expect(done.wasOk(), done.getErrorMessage());
                return asset;
            };
            const auto heightOf = [](const Asset& asset, std::size_t picture) {
                juce::Rectangle<float> all;
                for (const auto& letter : *asset.lyricPictures[picture].letters) { all = all.isEmpty() ? letter : all.getUnion(letter); }
                return all.getHeight();
            };
            const juce::String rest = "\n[0:03.000 - 0:04.000] Set it down on the water\n";
            const auto plain = prepared("[0:01.000 - 0:02.000] Fold" + rest), bigger = prepared("[0:01.000 - 0:02.000] <font size=\"200%\">Fold</font>" + rest);
            expectWithinAbsoluteError(heightOf(bigger, 1), heightOf(plain, 1), 1.0e-4f);
            expectWithinAbsoluteError(heightOf(bigger, 0) / heightOf(plain, 0), 2.0f, .02f);
        }

        beginTest("Saved, opened, and made from a recipe");
        {
            const auto json = juce::JSON::parse(R"({"objects": [{"name": "Title", "text": "Paper boats", "typography": {"align": "centre", "words": [{"text": "boats", "size": 160, "bold": true, "family": "Georgia"}]}}]})");
            Project project;
            const auto made = cli::Recipe::build(json, juce::File::getSpecialLocation(juce::File::tempDirectory), project);
            expect(made.wasOk(), made.getErrorMessage());
            const auto parts = project.assets[0]->textSettings.parts;
            expect(parts.size() == 1 && parts[0].start == 6 && parts[0].length == 5 && parts[0].look.size == 1.6);
            Project opened;
            expect(Document::prepareLoad(Document::save(project), opened).wasOk());
            expect(opened.assets[0]->textSettings == project.assets[0]->textSettings);
            Project other;
            const auto wrong = juce::JSON::parse(R"({"objects": [{"name": "Title", "text": "Paper boats", "typography": {"words": [{"text": "ships", "size": 160}]}}]})");
            expect(cli::Recipe::build(wrong, juce::File::getSpecialLocation(juce::File::tempDirectory), other).failed());
        }
    }
};

static MotionStyledTextTest motionStyledTextTest;
