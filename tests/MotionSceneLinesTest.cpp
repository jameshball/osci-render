#include <JuceHeader.h>
#include "../Source/motion/ui/SceneLines.h"

// A dense wireframe draws quickly in the Scene, and looks as it would in one
// path.
class MotionSceneLinesTest final : public juce::UnitTest {
public:
    MotionSceneLinesTest() : juce::UnitTest("Motion scene lines", "Motion") {}

    // A sheet of squares seen at a slant, `side` of them each way.
    template <typename Lines>
    static juce::Image sheet(int side, float thickness) {
        juce::Image image(juce::Image::ARGB, 600, 500, true, juce::SoftwareImageType());
        juce::Graphics g(image);
        g.fillAll(juce::Colours::black);
        Lines lines;
        const auto at = [side](int row, int column) {
            const auto x = static_cast<float>(column) / static_cast<float>(side), y = static_cast<float>(row) / static_cast<float>(side);
            return juce::Point<float>(50.0f + 420.0f * x + 60.0f * y, 90.0f + 300.0f * y + 14.0f * std::sin(static_cast<float>(row) * .3f) * std::cos(static_cast<float>(column) * .2f));
        };
        for (auto row = 0; row < side; ++row) {
            for (auto column = 0; column < side; ++column) {
                const std::array corners {at(row, column), at(row, column + 1), at(row + 1, column + 1), at(row + 1, column)};
                for (std::size_t i = 0; i < corners.size(); ++i) { lines.add({corners[i], corners[(i + 1) % corners.size()]}, juce::Colour(0xff50ff70).withAlpha(.3f)); }
            }
        }
        lines.stroke(g, thickness);
        return image;
    }

    void runTest() override {
        beginTest("Many lines in pieces look as they do in one path");
        {
            // Four lines to a square: just within one path, and well past it.
            for (const auto side : {16, 40}) {
                for (const auto thickness : {1.0f, 4.0f}) {
                    const auto pieces = sheet<motion::ui::SceneLines>(side, thickness), one = sheet<osci::LineBatch>(side, thickness);
                    auto total = 0.0;
                    auto brightest = 0, expected = 0;
                    for (auto y = 0; y < one.getHeight(); ++y) {
                        for (auto x = 0; x < one.getWidth(); ++x) {
                            const int a = pieces.getPixelAt(x, y).getGreen(), b = one.getPixelAt(x, y).getGreen();
                            total += std::abs(a - b);
                            brightest = std::max(brightest, a);
                            expected = std::max(expected, b);
                        }
                    }
                    expectLessThan(total / (one.getWidth() * one.getHeight()), side * side * 4 <= motion::ui::SceneLines::whole ? .001 : 1.5);
                    expectWithinAbsoluteError(brightest, expected, 2);
                }
            }
        }
    }
};

static MotionSceneLinesTest motionSceneLinesTest;
