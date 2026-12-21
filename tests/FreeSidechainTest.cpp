#include <JuceHeader.h>
#include "TestCleanup.h"
#include "../Source/audio/modulation/SidechainState.h"

using namespace osci;

namespace {

class OneParameterEffect : public Effect {
public:
    OneParameterEffect() {
        auto* parameter = new EffectParameter("Scale X", "test", "scaleX", 1, 1.2f, -3.0f, 3.0f);
        parameter->lfo->setUnnormalisedValueNotifyingHost((int)LfoType::Static);
        parameter->sidechain->setBoolValueNotifyingHost(true);
        parameter->smoothValueChange = 1.0;
        parameters.push_back(parameter);
        actualValues = std::vector<std::atomic<float>>(parameters.size());
    }

    ~OneParameterEffect() override {
        testutil::cleanupEffectParams(*this);
    }

    const juce::String getName() const override { return "OneParameterEffect"; }
    std::vector<EffectParameter*> initialiseParameters() const override { return {}; }
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override {}

    void animate(int numSamples, juce::AudioBuffer<float>& volume) { animateValues(numSamples, &volume); }
};

// What the free version does with a slider's mic toggle on: the input level goes through the
// processor's envelope follower and transfer curve, then the slider follows the result.
float sliderValueFor(float inputLevel, const std::vector<GraphNode>& curve) {
    constexpr int blockSize = 512;
    constexpr float sampleRate = 48000.0f;
    SidechainAudioState follower;
    OneParameterEffect effect;
    effect.prepareToPlay(sampleRate, blockSize);
    juce::AudioBuffer<float> rectified(1, blockSize), volume(1, blockSize);
    for (int block = 0; block < 200; ++block) {
        juce::FloatVectorOperations::fill(rectified.getWritePointer(0), inputLevel, blockSize);
        follower.advanceBlock(volume.getWritePointer(0), rectified.getReadPointer(0), blockSize, 0.1f, 0.1f, sampleRate, curve);
        effect.animate(blockSize, volume);
    }
    return effect.getActualValue(0);
}

} // namespace

class FreeSidechainTest : public juce::UnitTest {
public:
    FreeSidechainTest() : juce::UnitTest("Free version mic toggle follows the input level", "FreeSidechain") {}

    void runTest() override {
        const auto curve = sidechain::defaultTransferCurve();

        beginTest("Silence keeps the slider at its minimum");
        expectWithinAbsoluteError(sliderValueFor(0.0f, curve), -3.0f, 0.01f);

        beginTest("A full-scale input takes the slider to its maximum");
        expectWithinAbsoluteError(sliderValueFor(1.0f, curve), 3.0f, 0.05f);

        beginTest("A quieter input lands in between, and louder moves it further");
        const float quiet = sliderValueFor(0.01f, curve);
        const float medium = sliderValueFor(0.1f, curve);
        expect(quiet > -3.0f + 0.5f, "-40 dB moves the slider off its minimum (" + juce::String(quiet) + ")");
        expect(medium > quiet + 0.5f, "-20 dB moves it further than -40 dB (" + juce::String(medium) + " against " + juce::String(quiet) + ")");
        expect(medium < 3.0f - 0.5f, "-20 dB stays below the maximum (" + juce::String(medium) + ")");

        beginTest("The old linear curve never moved the slider, whatever the level");
        const std::vector<GraphNode> linear = { { 0.0, 0.0, 0.0f }, { 1.0, 1.0, 0.0f } };
        expectWithinAbsoluteError(sliderValueFor(1.0f, linear), -3.0f, 0.01f);
    }
};

static FreeSidechainTest freeSidechainTest;
