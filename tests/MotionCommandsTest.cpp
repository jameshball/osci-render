#include <JuceHeader.h>
#include "../Source/motion/cli/CommandNames.h"
#include "../Source/motion/cli/PropertyReference.h"
#include "../Source/motion/cli/Recipe.h"

// osci-motion in a terminal: what counts as a command, and what a recipe is
// told about its mistakes and what it can use.
class MotionCommandsTest : public juce::UnitTest {
public:
    MotionCommandsTest() : juce::UnitTest("Motion commands", "Motion") {}

    void runTest() override {
        beginTest("A plain word is a command, known or mistyped, and a file isn't");
        for (const auto* command : {"help", "--help", "-h", "--version", "make", "rendr", "Render"}) { expect(motion::cli::meansCommand(command), command); }
        for (const auto* other : {"", "--render-video", "-psn_0_123", "cube.osci-motion", "/tmp/cube.osci-motion", "C:\\cube.osci-motion", "logo.svg"}) { expect(!motion::cli::meansCommand(other), other); }

        beginTest("A field that doesn't exist is a mistake, wherever it is");
        expect(build(R"({"objects": [{"name": "Cube", "generator": "box"}]})").wasOk());
        expectNamed(R"({"objets": []})", "objets");
        expectNamed(R"({"objects": [{"name": "Cube", "generator": "box", "propertes": {}}]})", "propertes");
        expectNamed(R"({"objects": [{"name": "Cube", "generator": "box"}], "camera": {"lookat": "Cube"}})", "lookat");
        expectNamed(R"({"objects": [{"name": "Cube", "generator": "box"}], "modulators": [{"name": "Spin", "routes": [{"to": "Cube", "property": "rotation.y", "amout": 1}]}]})", "amout");
        expectNamed(R"({"objects": [{"name": "Cube", "generator": "box", "effects": [{"type": "swirl", "key": {}}]}]})", "key");

        beginTest("What something starts at is what a new one has");
        for (const auto& generator : motion::generatorDefinitions) { expect(motion::cli::PropertyReference::of(juce::String(generator.id.data(), generator.id.size())).isNotEmpty()); }
        const auto box = juce::StringArray::fromLines(motion::cli::PropertyReference::of("box"));
        const auto turned = std::find_if(box.begin(), box.end(), [](const auto& line) { return line.contains("rotation.x"); });
        expect(turned != box.end() && turned->contains("starts at 25"));
        expect(motion::cli::PropertyReference::of("polygon").contains("an object") && motion::cli::PropertyReference::of("polygon").contains("an effect"));
        expect(motion::cli::PropertyReference::of("nonsuch").isEmpty());
    }

private:
    static juce::Result build(const char* json) {
        motion::Project project;
        return motion::cli::Recipe::build(juce::JSON::parse(juce::String::fromUTF8(json)), juce::File::getSpecialLocation(juce::File::tempDirectory), project);
    }
    void expectNamed(const char* json, const char* field) {
        const auto result = build(json);
        expect(result.failed() && result.getErrorMessage().contains(juce::String("\"") + field + "\""), result.getErrorMessage());
    }
};

static MotionCommandsTest motionCommandsTest;
