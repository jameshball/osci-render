#include <JuceHeader.h>
#include "../Source/motion/import/SourceDecoding.h"
#include "../Source/motion/import/TextLayout.h"
#include "../Source/motion/import/TimedTextFiles.h"
#include "../Source/motion/render/CompositionRenderer.h"
#include "../Source/motion/render/HiddenLines.h"

// Lyric and subtitle files, tidy and untidy, and the plain form they're kept in.
class MotionTimedTextTest : public juce::UnitTest {
public:
    MotionTimedTextTest() : juce::UnitTest("Motion timed text", "Motion") {}

    void runTest() override {
        using namespace motion;
        const auto read = [](const juce::String& content, const char* kind) { return timedtext::read({content.toRawUTF8(), content.getNumBytesAsUTF8()}, kind); };
        const auto check = [&](const TimedLine& line, double start, double end, const juce::String& text) {
            expectWithinAbsoluteError(line.start, start, 1.0e-6);
            expectWithinAbsoluteError(line.end, end, 1.0e-6);
            expectEquals(line.text, text);
        };

        beginTest("Times are read however they are written");
        for (const auto& [text, seconds] : std::vector<std::pair<const char*, double>> {{"1:02.5", 62.5}, {"00:01:02,500", 62.5}, {"01:02.50", 62.5}, {"1:00:00", 3600}, {"0:00.004", .004}}) {
            const auto time = timedtext::parseTime(text);
            expect(time.has_value() && std::abs(*time - seconds) < 1.0e-9, text);
        }
        for (const auto* text : {"", "12", "1:2:3:4", "a:b", "1:", ":5", "1.5:2", "1:2.3.4", "-1:02"}) { expect(!timedtext::parseTime(text).has_value(), text); }
        expectEquals(timedtext::timeText(62.5), juce::String("1:02.500"));
        expectEquals(timedtext::timeText(3662.0046), juce::String("1:01:02.005"));

        beginTest(".lrc: lines end at the next, or eight seconds on; a time alone clears; an offset is sooner");
        {
            const auto song = read("[ti:Paper boats]\r\n[offset:500]\r\n[00:10.50]Fold the paper\r\n[00:14.00]Set it down\r\n[00:16.00]\r\n[00:40.00]Last\r\nno time here\r\n", ".lrc");
            expect(static_cast<bool>(song), song.error);
            expectEquals(static_cast<int>(song.text.lines.size()), 3);
            expectEquals(song.unread, 1);
            check(song.text.lines[0], 10, 13.5, "Fold the paper");
            check(song.text.lines[1], 13.5, 15.5, "Set it down");
            check(song.text.lines[2], 39.5, 47.5, "Last");
        }

        beginTest(".lrc: words with times, a chorus with several, and two languages at once");
        {
            // A time after a line's last word says when that word stops, and is no word of its own.
            const auto closed = read("[00:00.50]<00:00.50>Fold <00:01.20>paper<00:01.80>\n[00:03.00]Next\n", ".lrc");
            expect(closed.text.lines.size() == 2 && closed.text.lines[0].text == "Fold paper" && closed.text.lines[0].sung.size() == 2);
            const juce::String events = "[Events]\nFormat: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n";
            const auto rows = read(events + "Dialogue: 0,0:00:01.00,0:00:03.00,Default,,0,0,0,,{\\k50}Hello {\\k50}\\Nworld\n", ".ass");
            expect(rows.text.lines.size() == 1 && rows.text.lines[0].text == "Hello\nworld" && rows.text.lines[0].sung.size() == 2, "a time before a row's break is the next row's");
            if (rows.text.lines.size() == 1 && rows.text.lines[0].sung.size() == 2) { expect(rows.text.lines[0].sung[1].letter == 6 && std::abs(rows.text.lines[0].sung[1].time - 1.5) < 1.0e-6); }
            const auto sign = read(events + "Dialogue: 0,0:00:01.00,0:00:03.00,Default,,0,0,0,,Plain words\nDialogue: 0,0:00:01.00,0:00:03.00,Default,,0,0,0,,{\\p1}" + juce::String::repeatedString("m 0 0 l 10 20 ", 20000) + "\n", ".ass");
            expect(sign && sign.text.lines.size() == 1 && sign.text.lines[0].text == "Plain words", "however long, a drawing isn't words");
            const auto spelled = read("WEBVTT\n\n00:01.000 --> 00:03.000\n&#9834; l&#x27;&Eacute;t&eacute; &amp; co&hellip; &nothing; &#0;\n", ".vtt");
            expectEquals(spelled.text.lines.at(0).text, juce::String::fromUTF8("\xe2\x99\xaa l'\xc3\x89t\xc3\xa9 & co\xe2\x80\xa6 &nothing; &#0;"));
            const auto song = read("[00:30.00][00:10.00]<00:30.00>Oh <00:31.25>my\n[00:50.00]Hello\n[00:50.00]Bonjour\n", ".lrc");
            expectEquals(static_cast<int>(song.text.lines.size()), 3);
            check(song.text.lines[0], 10, 18, "Oh my");
            expect(song.text.lines[0].sung == std::vector<TimedLine::Sung> {{0, 10}, {3, 11.25}}, "the chorus's words move with it");
            expect(song.text.lines[1].sung == std::vector<TimedLine::Sung> {{0, 30}, {3, 31.25}});
            check(song.text.lines[2], 50, 58, "Hello\nBonjour");
        }

        beginTest(".srt: rows, tags, a comma or a dot, and a missing blank line");
        {
            const auto film = read("1\n00:00:01,000 --> 00:00:02,500\n<i>Two</i>\nrows &amp; more\n2\n00:00:03.000 --> 00:00:04.000 X1:10 Y1:20\n{\\an8}I <3 you\n\n3\nnonsense --> 00:00:09,000\nlost\n\n4\n00:00:00,500 --> 00:00:00,900\nfirst\n", ".srt");
            expect(static_cast<bool>(film), film.error);
            expectEquals(static_cast<int>(film.text.lines.size()), 3);
            expectEquals(film.unread, 1);
            check(film.text.lines[0], .5, .9, "first");
            check(film.text.lines[1], 1, 2.5, "Two\nrows & more");
            check(film.text.lines[2], 3, 4, "I <3 you");
        }

        beginTest(".vtt: notes and styles are left, hours are optional, words can have times");
        {
            const auto film = read("WEBVTT - made up\n\nNOTE a note\nover two rows\n\nSTYLE\n::cue { color: red }\n\nintro\n00:01.000 --> 00:03.000 align:start line:0\n<v Ann>Fold <00:02.000><c.loud>the</c> paper\n\n01:00:00.000 --> 01:00:01.000\nLate\n", ".vtt");
            expectEquals(static_cast<int>(film.text.lines.size()), 2);
            check(film.text.lines[0], 1, 3, "Fold the paper");
            expect(film.text.lines[0].sung == std::vector<TimedLine::Sung> {{5, 2}});
            check(film.text.lines[1], 3600, 3601, "Late");
        }

        beginTest(".ass: syllables, new rows, commas in the words, and no drawings or comments");
        {
            const auto song = read("[Script Info]\nTitle: x\n\n[Events]\nFormat: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n"
                "Comment: 0,0:00:00.00,0:00:09.00,Default,,0,0,0,,not this\n"
                "Dialogue: 0,0:00:01.00,0:00:03.00,Default,,0,0,0,,{\\an8\\k50}Fold {\\k25}the, {\\kf100}paper\\Ntoday\n"
                "Dialogue: 0,0:00:04.00,0:00:05.00,Default,,0,0,0,,{\\p1}m 0 0 l 10 10{\\p0}\n"
                "Dialogue: 0,later,0:00:05.00,Default,,0,0,0,,lost\n", ".ass");
            expectEquals(static_cast<int>(song.text.lines.size()), 1);
            expectEquals(song.unread, 1);
            check(song.text.lines[0], 1, 3, "Fold the, paper\ntoday");
            expect(song.text.lines[0].sung == std::vector<TimedLine::Sung> {{0, 1}, {5, 1.5}, {10, 1.75}});
        }

        beginTest("Files in other encodings, and files with nothing in them");
        {
            const juce::String russian = juce::String::fromUTF8("[0:01.00]\xd0\x9f\xd1\x80\xd0\xb8\xd0\xb2\xd0\xb5\xd1\x82");
            juce::MemoryBlock wide;
            wide.append("\xff\xfe", 2);
            for (const auto* at = russian.toUTF16().getAddress(); *at != 0; ++at) { wide.append(at, 2); }
            const auto song = timedtext::read(wide, ".lrc");
            expect(static_cast<bool>(song) && song.text.lines[0].text == russian.substring(9), "UTF-16");
            const char latin[] = "[0:01.00]caf\xe9";
            expectEquals(timedtext::read({latin, sizeof(latin) - 1}, ".lrc").text.lines[0].text, juce::String::fromUTF8("caf\xc3\xa9"), "Western, without saying so");
            for (const auto* kind : {".lrc", ".srt", ".vtt", ".ass", ".lyrics"}) {
                for (const auto* content : {"", "just words\nand more", "\n\n\n", "[[[]]]", "-->", "[0:01.00", "{\\k", "Dialogue:"}) { expect(!read(content, kind), juce::String(kind) + ": " + content); }
            }
        }

        beginTest("The plain form reads back as it was");
        {
            TimedText text;
            text.lines = {{1, 2.5, "Fold <3 & [so]\n[0:01 - 0:02] odd row\nlast", {{0, 1}, {5, 1.25}, {16, 2}}}, {2, 4, "\\ and <0:01.000> as words", {}}, {3700.125, 3701, juce::String::fromUTF8("\xe7\xb4\x99 late"), {}}};
            const auto again = timedtext::readPlain(timedtext::writePlain(text));
            expect(static_cast<bool>(again), again.error);
            expectEquals(timedtext::writePlain(again.text), timedtext::writePlain(text));
            for (std::size_t index = 0; index < std::min(text.lines.size(), again.text.lines.size()); ++index) {
                check(again.text.lines[index], text.lines[index].start, text.lines[index].end, text.lines[index].text);
                expect(again.text.lines[index].sung == text.lines[index].sung);
            }
        }

        beginTest("Rows wrap between words, or among letters written without spaces");
        {
            const auto wrap = [](const juce::String& text, int most) { return textlayout::wrapped(juce::StringArray::fromLines(text), most).joinIntoString("|"); };
            expectEquals(wrap("Fold the paper and set it down", 14), juce::String("Fold the paper|and set it|down"));
            expectEquals(wrap("one\ntwo words", 6), juce::String("one|two|words"));
            expectEquals(wrap("incomprehensibilities now", 8), juce::String("incomprehensibilities|now"));
            expectEquals(wrap(juce::String::fromUTF8("\xe7\xb4\x99\xe3\x81\xae\xe8\x88\x9f\xe3\x82\x92\xe6\x8a\x98\xe3\x82\x8b"), 4), juce::String::fromUTF8("\xe7\xb4\x99\xe3\x81\xae\xe8\x88\x9f\xe3\x82\x92|\xe6\x8a\x98\xe3\x82\x8b"));
            expectEquals(wrap("as it is", 0), juce::String("as it is"));
            expectEquals(textlayout::balanced("Fold the paper, fold it twice", 24).joinIntoString("|"), juce::String("Fold the paper,|fold it twice"));
            expectEquals(textlayout::balanced("short", 24).joinIntoString("|"), juce::String("short"));
        }

        beginTest("A lyric file becomes a source that shows each line at its time, all one size");
        {
            const juce::String song = "[0:02.00]Hi\n[0:04.00]A much longer line of words to sing\n[0:06.00]\n[0:08.00]Hi\n";
            motion::Asset asset;
            asset.id = 1;
            asset.name = "Paper boats.lrc";
            asset.extension = ".lrc";
            asset.data = {song.toRawUTF8(), song.getNumBytesAsUTF8()};
            expect(motion::lyricsFromFile(asset).wasOk() && asset.extension == ".lyrics");
            const auto decoded = motion::decodeAsset(asset);
            expect(decoded.wasOk(), decoded.getErrorMessage());
            if (decoded.failed()) { return; }
            const auto drawnAt = [&](double time) { return asset.source->drawingAt(asset.source->frameIndex(time)); };
            for (const auto time : {0.0, 1.99, 6.5, 7.99, 16.01, 500.0}) { expect(drawnAt(time)->empty(), "nothing at " + juce::String(time)); }
            for (const auto time : {2.0, 3.99, 4.0, 5.99, 8.0, 15.9}) { expect(!drawnAt(time)->empty(), "a line at " + juce::String(time)); }
            const auto size = [&](double time) {
                const auto* drawing = drawnAt(time);
                juce::Rectangle<float> bounds;
                for (std::size_t index = 0; index < drawing->shapeCount(); ++index) {
                    for (const auto t : {0.0f, .5f, 1.0f}) {
                        const auto point = drawing->shape(index)->nextVector(t);
                        const juce::Rectangle<float> at(point.x, point.y, 1.0e-6f, 1.0e-6f);
                        bounds = bounds.isEmpty() ? at : bounds.getUnion(at);
                    }
                }
                return bounds;
            };
            expectWithinAbsoluteError(size(5).getWidth(), 1.8f, .12f, "the longest row fills the frame");
            expect(size(2).getWidth() < size(5).getWidth() / 5, "a short line isn't blown up to match");
            expect(size(2) == size(8), "the same words, the same place");
            expect(std::abs(size(2).getCentreX()) < .05f);
            // Its clip lasts as long as the words do, and it is kept as it is.
            const auto clip = motion::Document::makeClip(2, asset, 1);
            expectWithinAbsoluteError(clip.duration, 16.0, 1.0e-9);
            expect(clip.properties.at("solid").evaluate(0) == 0, "words are flat, as other text is");
            juce::UndoManager undo;
            motion::Document document(undo);
            document.edit("Add", [&](motion::Project& project) {
                project.assets.push_back(std::make_shared<motion::Asset>(asset));
                motion::Track track;
                track.id = 3;
                track.clips.push_back(clip);
                project.tracks.push_back(track);
            });
            motion::Project reopened;
            expect(motion::Document::prepareLoad(document.save(), reopened).wasOk());
            expect(reopened.assets.size() == 1 && reopened.assets[0]->lyrics != nullptr && *reopened.assets[0]->lyrics == *asset.lyrics && reopened.assets[0]->textSettings == asset.textSettings);
        }

        beginTest("A line meant for a frame shows on that frame, though its time is written to a thousandth");
        {
            for (const auto rate : {24.0, 30.0, 60.0}) {
                for (const auto frame : {1, 7, 11, 38, 50}) {
                    const auto time = juce::String(frame / rate, 3), over = juce::String((frame + 60) / rate, 3);
                    motion::Asset asset;
                    asset.id = 1;
                    asset.name = "Frames.srt";
                    asset.extension = ".srt";
                    const auto file = "1\n00:00:0" + time.replaceCharacter('.', ',') + " --> 00:00:0" + over.replaceCharacter('.', ',') + "\nHi\n";
                    asset.data = {file.toRawUTF8(), file.getNumBytesAsUTF8()};
                    expect(motion::lyricsFromFile(asset).wasOk() && motion::decodeAsset(asset).wasOk());
                    const auto shows = [&](int at) { return !asset.source->drawingAt(asset.source->frameIndex(at / rate))->empty(); };
                    expect(!shows(frame - 1) && shows(frame) && shows(frame + 59) && !shows(frame + 60), juce::String(frame) + " at " + juce::String(rate));
                }
            }
        }

        beginTest("Lines at once stack, and what can't be used says why");
        {
            motion::Asset asset;
            asset.id = 1;
            asset.extension = ".lyrics";
            const auto decode = [&](const juce::String& plain) {
                asset.data.replaceAll(plain.toRawUTF8(), plain.getNumBytesAsUTF8());
                return motion::decodeAsset(asset);
            };
            expect(decode("[0:00.0 - 0:04.0] One\n[0:02.0 - 0:06.0] Two\n").wasOk());
            const auto shapes = [&](double time) { return asset.source->drawingAt(asset.source->frameIndex(time))->shapeCount(); };
            expectEquals(static_cast<int>(shapes(3)), static_cast<int>(shapes(1) + shapes(5)));
            expect(decode("no times").failed() && decode("[0:01.0 - 0:02.0] fine\n[nonsense] not").failed());
        }

        beginTest("A line moves and trims as far as the lines either side of it");
        {
            const auto text = timedtext::readPlain("[0:01.0 - 0:02.0] <0:01.0>one <0:01.5>word\n[0:03.0 - 0:05.0] two\n[0:05.0 - 0:07.0] three\n[0:06.0 - 0:08.0] over three\n").text;
            const auto times = [](const motion::ArrangedLines& arranged) { return std::pair {arranged.text.lines[arranged.index].start, arranged.text.lines[arranged.index].end}; };
            using Part = motion::LinePart;
            using Times = std::pair<double, double>;
            const auto moved = motion::shiftLine(text, 0, Part::whole, .75, 0, 20);
            expect(times(moved) == Times {1.75, 2.75} && moved.text.lines[0].sung[1].time == 2.25, "its words are sung later too");
            expect(times(motion::shiftLine(text, 0, Part::whole, 9, 0, 20)) == Times {2, 3}, "it stops where the next starts");
            expect(times(motion::shiftLine(text, 1, Part::whole, -9, 0, 20)) == Times {2, 4});
            expect(times(motion::shiftLine(text, 1, Part::end, 1, 0, 20)) == Times {3, 5}, "touching already");
            expect(times(motion::shiftLine(text, 1, Part::start, 9, 0, 20)) == Times {4.95, 5}, "never gone altogether");
            expect(times(motion::shiftLine(text, 0, Part::whole, -9, .5, 20)) == Times {.5, 1.5}, "no earlier than its clip");
            expect(times(motion::shiftLine(text, 3, Part::end, 9, 0, 9.5)) == Times {6, 9.5}, "nor past its end");
            // Two that share time may pass each other, and are put in order.
            const auto passed = motion::shiftLine(text, 3, Part::whole, -1, 0, 20);
            expect(times(passed) == Times {5, 7} && passed.index == 3);
            const auto before = motion::shiftLine(text, 2, Part::whole, 1.5, 0, 20);
            expect(times(before) == Times {6.5, 8.5} && before.index == 3 && before.from == std::vector<std::size_t> {0, 1, 3, 2});
        }

        beginTest("Lines given other times are the same as if they had been read so");
        {
            motion::Asset asset;
            asset.id = 1;
            asset.extension = ".lyrics";
            const juce::String plain("[0:01.000 - 0:02.000] One\n[0:03.000 - 0:05.000] Two & three\n[0:05.000 - 0:07.000] A far longer line than those\n");
            asset.data.replaceAll(plain.toRawUTF8(), plain.getNumBytesAsUTF8());
            expect(motion::decodeAsset(asset).wasOk());
            auto arranged = asset;
            expect(motion::arrangeLyrics(arranged, motion::shiftLine(*asset.lyrics, 0, motion::LinePart::end, .5, 0, 20)).wasOk());
            const auto drawing = [](const motion::Asset& of, double time) { return of.source->drawingAt(of.source->frameIndex(time)); };
            expect(drawing(arranged, 2.25) == drawing(asset, 1.5) && drawing(asset, 2.25)->shapeCount() == 0, "the same drawing, for longer");
            const auto same = [&](const motion::Asset& changed) {
                auto read = changed;
                expect(motion::decodeAsset(read).wasOk());
                expect(*read.lyrics == *changed.lyrics && read.source->frameCount() == changed.source->frameCount());
                for (const auto time : {.5, 1.5, 2.25, 4.0, 6.0, 9.0}) {
                    expectEquals(static_cast<int>(drawing(read, time)->shapeCount()), static_cast<int>(drawing(changed, time)->shapeCount()));
                    if (drawing(read, time)->shapeCount() > 0) { expectWithinAbsoluteError(drawing(read, time)->shape(0)->nextVector(0).x, drawing(changed, time)->shape(0)->nextVector(0).x, 1.0e-5f); }
                }
            };
            same(arranged);
            // Without the longest line the others grow to fill the frame.
            auto shorter = asset;
            expect(motion::arrangeLyrics(shorter, motion::withoutLine(*asset.lyrics, 2)).wasOk());
            expect(drawing(shorter, 1.5) != drawing(asset, 1.5) && shorter.lyrics->lines.size() == 2);
            same(shorter);
            expect(motion::arrangeLyrics(shorter, motion::withoutLine(*shorter.lyrics, 0)).wasOk());
            expect(motion::arrangeLyrics(shorter, motion::withoutLine(*shorter.lyrics, 0)).failed() && shorter.lyrics->lines.size() == 1, "the last stays");
            // As quick as a drag needs, with a film's worth.
            juce::String film;
            for (int line = 0; line < 1500; ++line) { film << "[" << timedtext::timeText(line * 2) << " - " << timedtext::timeText(line * 2 + 1) << "] Line " << line << "\n"; }
            motion::Asset many;
            many.extension = ".lyrics";
            many.data.replaceAll(film.toRawUTF8(), film.getNumBytesAsUTF8());
            expect(motion::decodeAsset(many).wasOk());
            const auto started = juce::Time::getMillisecondCounterHiRes();
            for (int times = 0; times < 10; ++times) { expect(motion::arrangeLyrics(many, motion::shiftLine(*many.lyrics, 700, motion::LinePart::whole, .01, 0, 5000)).wasOk()); }
            const auto each = (juce::Time::getMillisecondCounterHiRes() - started) / 10;
            logMessage("Moving one of 1500 lines: " + juce::String(each, 1) + " ms");
            expect(each < 150);
        }

        // Lines are drawn half a thousandth before their times (see the test of that).
        constexpr auto sooner = .0005;
        beginTest("Lines come and go: together where they are near, from nothing where they aren't");
        {
            motion::Asset asset;
            asset.id = 1;
            asset.extension = ".lyrics";
            const juce::String plain("[0:01.000 - 0:03.000] One two\n[0:03.000 - 0:05.000] Three\n[0:07.000 - 0:07.300] Quick\n");
            asset.data.replaceAll(plain.toRawUTF8(), plain.getNumBytesAsUTF8());
            expect(motion::decodeAsset(asset).wasOk() && asset.lyricPictures.size() == 3 && asset.lyricPictures[0].letters->size() == 6);
            const auto after = [](double value) { return [value](double) { return value; }; };
            const auto plan = motion::planLyrics(asset.lyricPictures, motion::LineChange::draw, after(.4), after(.2));
            expect(plan.parts.size() == 3 && plan.turns.size() == 5);
            expectWithinAbsoluteError(plan.parts[0].end, 3.4 - sooner, 1.0e-9, "the first goes as the second comes");
            expect(plan.turns[1].from == std::size_t {0} && plan.turns[1].to == std::size_t {1});
            expect(!plan.turns[0].from.has_value() && !plan.turns[2].to.has_value());
            expectWithinAbsoluteError(plan.turns[3].end, 7.2 - sooner, 1.0e-9, "a short line shares what time it has");
            const auto typed = motion::planLyrics(asset.lyricPictures, motion::LineChange::type, after(.4), after(.2));
            expect(typed.parts[0].end == 3 - sooner && !typed.turns[1].from.has_value(), "typed over, not rubbed out");
            // As it is drawn.
            motion::Project project;
            project.duration = 10;
            project.assets.push_back(std::make_shared<motion::Asset>(asset));
            motion::Track track;
            track.id = 3;
            track.clips.push_back(motion::Document::makeClip(2, asset, 0));
            project.tracks.push_back(track);
            expect(project.tracks[0].clips[0].lines == motion::LineChange::draw);
            const auto drawnAt = [&](motion::LineChange change, double time) {
                auto changed = project;
                changed.tracks.changeById(3)->clips[0].lines = change;
                const motion::PreparedComposition prepared(changed);
                motion::hidden::Workspace workspace;
                const auto frame = motion::hidden::cull(prepared, time, workspace, nullptr, nullptr);
                double length = 0;
                if (frame != nullptr) {
                    for (const auto& blend : frame->blends) {
                        for (std::size_t index = 0; index < blend.drawing->shapeCount(); ++index) { length += blend.drawing->shape(index)->length(); }
                    }
                }
                return length;
            };
            using motion::LineChange;
            const auto early = drawnAt(LineChange::draw, 1.1), late = drawnAt(LineChange::draw, 1.3);
            expect(early > 0 && late > early * 1.5, "drawn on from nothing");
            expect(drawnAt(LineChange::draw, 4.95) < drawnAt(LineChange::draw, 4.85), "and rubbed out");
            expect(drawnAt(LineChange::draw, 2) == 0, "whole between, with nothing to blend");
            const auto first = drawnAt(LineChange::type, 1.01), second = drawnAt(LineChange::type, 1.1);
            expect(first > 0 && drawnAt(LineChange::type, 1.05) == first && second > first, "a whole letter at a time");
            // Part of a line is as bright as the whole: as much of the beam, dimmed by how little there is.
            {
                const motion::PreparedComposition prepared(project);
                motion::hidden::Workspace workspace;
                const auto frame = motion::hidden::cull(prepared, 1.1, workspace, nullptr, nullptr);
                expect(frame != nullptr && frame->blends.size() == 1 && frame->blends[0].share == 1);
                const auto part = motion::easeBlend(.25);
                expectWithinAbsoluteError(static_cast<double>(frame->blends[0].drawing->shape(0)->nextVector(.5f).g), part, .01);
            }
            // Each letter's own box, the way up it is drawn.
            const auto* words = asset.lyricPictures[0].source->drawingAt(0);
            for (std::size_t index = 0; index < words->shapeCount(); ++index) {
                const auto point = words->shape(index)->nextVector(.5f);
                expect(std::any_of(asset.lyricPictures[0].letters->begin(), asset.lyricPictures[0].letters->end(), [&point](const auto& box) { return box.expanded(1.0e-3f).contains(point.x, point.y); }));
            }
            expect(drawnAt(LineChange::cut, 1.1) == 0 && motion::PreparedComposition(project).clips.size() == 3);
            // A piece split off part way through a line just carries on.
            auto split = project;
            auto& piece = split.tracks.changeById(3)->clips[0];
            piece.start = piece.offset = 2;
            piece.duration = 5;
            const motion::PreparedComposition prepared(split);
            expect(prepared.clips.size() == 2 && prepared.clips[0].start == 2 && std::none_of(prepared.blends.begin(), prepared.blends.end(), [](const auto& blend) { return blend.active(2.01); }));
            // Kept with the project.
            juce::UndoManager undo;
            motion::Document document(undo);
            document.edit("Add", [&](motion::Project& loaded) { loaded = project; loaded.tracks.changeById(3)->clips[0].properties["lyrics.in"] = motion::Curve(1.5); });
            motion::Project reopened;
            expect(motion::Document::prepareLoad(document.save(), reopened).wasOk());
            const auto& kept = reopened.tracks[0].clips[0];
            expect(kept.lines == LineChange::draw && kept.properties.at("lyrics.in").evaluate(0) == 1.5);
        }

        beginTest("Words light up as they are sung, by the file's times or by how long they are");
        {
            const auto made = [this](const juce::String& plain) {
                motion::Asset asset;
                asset.id = 1;
                asset.extension = ".lyrics";
                asset.data.replaceAll(plain.toRawUTF8(), plain.getNumBytesAsUTF8());
                expect(motion::decodeAsset(asset).wasOk());
                return asset;
            };
            // Four letters, a second each word: the second at 2.5 s by the file.
            const auto timed = made("[0:01.000 - 0:03.000] <0:01.000>Ab <0:02.500>cd\n"), plain = made("[0:01.000 - 0:03.000] Ab cd\n");
            using Times = std::vector<double>;
            expect(*timed.lyricPictures.at(0).sung == Times {1 - sooner, 1 - sooner, 2.5 - sooner, 2.5 - sooner});
            expect(*plain.lyricPictures.at(0).sung == Times {1 - sooner, 1 - sooner, 2.2 - sooner, 2.2 - sooner});
            // The rows it is broken into, one after the other.
            auto broken = plain;
            broken.textSettings.wrap = 3;
            expect(motion::decodeAsset(broken).wasOk() && *broken.lyricPictures.at(0).sung == Times {1 - sooner, 1 - sooner, 2.2 - sooner, 2.2 - sooner});
            // Right to left: the word on the right is sung first.
            const auto hebrew = made(juce::String::fromUTF8("[0:01.000 - 0:03.000] <0:01.000>\xd7\x90\xd7\x91 <0:02.500>\xd7\x92\xd7\x93\n"));
            if (hebrew.lyricPictures.at(0).letters->size() == 4) {
                const auto& picture = hebrew.lyricPictures[0];
                for (std::size_t index = 0; index < 4; ++index) { expectEquals((*picture.sung)[index], (*picture.letters)[index].getCentreX() > 0 ? 1 - sooner : 2.5 - sooner); }
            }

            const auto levels = [](const motion::PreparedSource& source, double time) {
                std::map<int, int> found;
                const auto* drawing = source.drawingAt(source.frameIndex(time));
                for (std::size_t index = 0; index < drawing->shapeCount(); ++index) { ++found[juce::roundToInt(100 * std::abs(drawing->shape(index)->nextVector(.5f).r))]; }
                return found;
            };
            const auto& picture = timed.lyricPictures[0];
            const auto quarter = motion::sungSource(picture, .25f, false);
            expect(levels(*quarter, 1.5).size() == 2 && levels(*quarter, 1.5).contains(25), "one word lit and one waiting");
            expect(levels(*quarter, 2.6).size() == 1 && levels(*quarter, 2.6).contains(100));
            expect(quarter->drawingAt(0)->beamLength() == picture.source->drawingAt(0)->beamLength(), "all of it drawn all along");
            expect(motion::sungSource(picture, .25f, false) == quarter, "made once");
            expect(motion::sungSource(picture, 1, false) == picture.source);
            const auto bare = motion::sungSource(picture, .25f, true);
            expect(bare->drawingAt(0)->shapeCount() < bare->drawingAt(1)->shapeCount() && bare->drawingAt(1)->shapeCount() == picture.source->drawingAt(0)->shapeCount(), "left out where nothing can dim");

            // Karaoke files start that way, others don't; and it works with any change.
            for (const auto& [asset, starts] : {std::pair {timed, 25.0}, std::pair {plain, 100.0}}) {
                motion::Project project;
                project.duration = 10;
                project.assets.push_back(std::make_shared<motion::Asset>(asset));
                motion::Track track;
                track.id = 3;
                track.clips.push_back(motion::Document::makeClip(2, asset, 0));
                const auto stored = track.clips[0].properties.find("lyrics.unsung");
                expectEquals(stored == track.clips[0].properties.end() ? 100.0 : stored->second.evaluate(0), starts);
                track.clips[0].lines = motion::LineChange::cut;
                project.tracks.push_back(track);
                const motion::PreparedComposition prepared(project);
                expectEquals(static_cast<int>(prepared.clips.size()), 1);
                expectEquals(static_cast<int>(prepared.clips[0].source->frameCount()), 2 + (starts < 100 ? 0 : 1));
            }
        }

        beginTest("A film's worth is read quickly, and too much is refused");
        {
            juce::String film;
            for (int line = 0; line < 5001; ++line) { film << (line + 1) << "\n" << timedtext::timeText(line * 2) << " --> " << timedtext::timeText(line * 2 + 1) << "\nLine " << line << "\n\n"; }
            const auto started = juce::Time::getMillisecondCounterHiRes();
            expect(read(film, ".srt").error.contains("5000"));
            film = film.upToFirstOccurrenceOf("5001\n", false, false);
            expectEquals(static_cast<int>(read(film, ".srt").text.lines.size()), 5000);
            expect(juce::Time::getMillisecondCounterHiRes() - started < 6000);
        }
    }
};

static MotionTimedTextTest motionTimedTextTest;
