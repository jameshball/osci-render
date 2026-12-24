#include <JuceHeader.h>
#include "../Source/motion/import/SourceDecoding.h"
#include "../Source/motion/import/TextLayout.h"

// Letters set as lines: every one of them drawn, in whichever font can, or
// said to be left out. Never neither.
class MotionTextLayoutTest : public juce::UnitTest {
public:
    MotionTextLayoutTest() : juce::UnitTest("Motion text layout", "Motion") {}

    void runTest() override {
        const auto font = motion::TextSettings().font(30);
        const auto drawnWidth = [](const juce::GlyphArrangement& glyphs) {
            juce::Path path;
            glyphs.createPath(path);
            return path.getBounds().getWidth();
        };

        // Something with length to draw: a colour emoji's outline is two dots.
        const auto inked = [](const juce::GlyphArrangement& glyphs) {
            juce::Path path;
            glyphs.createPath(path);
            return path.getLength() > 1;
        };

        beginTest("Each letter is drawn or named as missing");
        for (const auto* text : {"A", "\xc3\xa9", "\xd0\x96", "\xce\xa9", "\xe3\x81\xae", "\xe7\xb4\x99", "\xe8\x88\x9f", "\xed\x95\x9c", "\xe2\x98\x85", "\xe2\x98\x95", "\xf0\x9f\x98\x80"}) {
            juce::String missing;
            const auto letter = juce::String::fromUTF8(text);
            const auto drawn = inked(motion::textlayout::row(font, letter, &missing));
            expect(drawn != missing.isNotEmpty(), letter + (drawn ? " is drawn and said to be missing" : " vanishes without a word"));
        }

        beginTest("A missing letter leaves no gap, and is said once");
        {
            // Private use: no font has it.
            const auto unknown = juce::String::charToString(static_cast<juce::juce_wchar>(0xf8f0));
            juce::String missing;
            const auto with = motion::textlayout::row(font, "AB" + unknown + "CD" + unknown, &missing), without = motion::textlayout::row(font, "ABCD");
            if (missing.isNotEmpty()) {
                expectEquals(missing, unknown);
                expectWithinAbsoluteError(drawnWidth(with), drawnWidth(without), 1.5f);
            }
            expectEquals(motion::textlayout::missingMessage("x"), juce::String("x can't be drawn as lines, so it's left out."));
            expectEquals(motion::textlayout::missingMessage("xyz"), juce::String("x, y and z can't be drawn as lines, so they're left out."));
            expect(motion::textlayout::missingMessage("abcdefgh").startsWith("a b c d e and 3 more"));
        }

        beginTest("Rows are spaced and aligned as they are set");
        {
            motion::TextSettings settings;
            const juce::StringArray lines {"Wide row of words", "i"};
            for (const auto alignment : {0, 1, 2}) {
                settings.alignment = alignment;
                const auto all = motion::textlayout::rows(settings, lines, 30);
                const auto first = all.getBoundingBox(0, 17, true), second = all.getBoundingBox(all.getNumGlyphs() - 1, 1, true);
                expectWithinAbsoluteError(second.getY() - first.getY(), settings.font(30).getHeight() * 1.2f, .01f);
                const auto edge = alignment == 0 ? first.getX() - second.getX() : alignment == 1 ? first.getCentreX() - second.getCentreX() : first.getRight() - second.getRight();
                expectWithinAbsoluteError(edge, 0.0f, .1f);
            }
        }

        beginTest("A text source keeps what it couldn't draw");
        {
            motion::Asset asset;
            asset.id = 1;
            asset.name = "Title.txt";
            asset.extension = ".txt";
            const auto text = juce::String("Hi ") + juce::String::charToString(static_cast<juce::juce_wchar>(0xf8f0));
            asset.data.append(text.toRawUTF8(), text.getNumBytesAsUTF8());
            expect(motion::decodeAsset(asset).wasOk() && asset.source != nullptr);
            juce::String missing;
            motion::textlayout::row(font, text, &missing);
            expectEquals(asset.missingLetters, missing);
        }
    }
};

static MotionTextLayoutTest motionTextLayoutTest;
