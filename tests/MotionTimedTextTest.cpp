#include <JuceHeader.h>
#include "../Source/motion/import/SourceDecoding.h"
#include "../Source/motion/import/TextLayout.h"
#include "../Source/motion/import/TimedTextFiles.h"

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
