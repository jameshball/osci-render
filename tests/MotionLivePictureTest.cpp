#include <JuceHeader.h>
#include "../Source/motion/live/LiveTextureController.h"

// A picture another app shares: who shares it, fitted as video frames are,
// and a capture of it at a steady rate.
class MotionLivePictureTest : public juce::UnitTest {
public:
    MotionLivePictureTest() : juce::UnitTest("Motion live picture", "Motion") {}

    void runTest() override {
        beginTest("A source remembers the app and picture it follows");
        {
            const motion::texture::Sender sender {"Composition", "Resolume Arena"};
            const auto decoded = motion::texture::decode(motion::texture::encode(sender));
            expect(decoded.has_value() && *decoded == sender);
            expectEquals(sender.describe(), juce::String("Composition (Resolume Arena)"));
            expect(!motion::texture::decode(juce::MemoryBlock("<x/>", 4)).has_value());
        }

        beginTest("A wide frame is fitted and centred in the square, its alpha made opaque");
        {
            // 4 by 2, white on the left half, rows bottom first.
            std::vector<std::uint8_t> frame(4 * 2 * 4, 0);
            for (int y = 0; y < 2; ++y) {
                for (int x = 0; x < 2; ++x) {
                    auto* pixel = frame.data() + (y * 4 + x) * 4;
                    pixel[0] = pixel[1] = pixel[2] = 255;
                }
            }
            std::vector<std::uint8_t> fitted;
            motion::texture::fit({frame.data(), 4, 2, 16, true}, false, 4, fitted);
            const auto at = [&](int x, int y, int channel) { return fitted[static_cast<std::size_t>((y * 4 + x) * 4 + channel)]; };
            expectEquals(static_cast<int>(at(0, 0, 3)), 0, "above the picture stays transparent");
            expectEquals(static_cast<int>(at(0, 1, 3)), 255, "the picture is opaque");
            expectEquals(static_cast<int>(at(0, 1, 0)), 255, "its left half is white");
            expectEquals(static_cast<int>(at(3, 1, 0)), 0, "its right half is black");
        }

        beginTest("A wide picture is recorded in its own shape");
        {
            std::vector<std::uint8_t> frame(8 * 4 * 4, 200), out;
            motion::texture::fitInto({frame.data(), 8, 4, 32}, false, 4, 2, out);
            expectEquals(static_cast<int>(out.size()), 4 * 2 * 4);
            expect(std::all_of(out.begin(), out.end(), [](std::uint8_t value) { return value == 200 || value == 255; }), "no bands round it");
        }

        beginTest("A recording with nothing in it says so");
        {
            motion::LiveRecording nothing(juce::File(), {});
            expect(nothing.empty() && nothing.ending() == motion::CaptureEnding::none);
            juce::MemoryBlock data;
            expect(nothing.finish(data).failed() && data.isEmpty());
        }
    }
};

static MotionLivePictureTest motionLivePictureTest;
