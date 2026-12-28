#pragma once

#include "SoundInput.h"
#include <juce_audio_formats/juce_audio_formats.h>

// Three inputs that aren't there, for tests driving the app: a real one would
// ask someone at the computer for permission. Only in builds made for
// automation, and only once a test names the sound one of them hears.
#if JUCEWRIGHT_ENABLE_AUTOMATION
namespace motion::soundinput {
class AutomationInputs final : public System {
public:
    static void useIfAsked() {
        const auto sound = juce::SystemStats::getEnvironmentVariable("OSCI_MOTION_AUTOMATION_SOUND", {});
        if (sound.isNotEmpty()) { replacement() = std::make_unique<AutomationInputs>(juce::File(sound)); }
    }
    explicit AutomationInputs(const juce::File& file) {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        const std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
        if (reader == nullptr) { return; }
        heard.setSize(static_cast<int>(reader->numChannels), static_cast<int>(reader->lengthInSamples));
        reader->read(&heard, 0, heard.getNumSamples(), 0, true, true);
        rate = reader->sampleRate;
    }
    std::vector<Device> devices() override { return {{"Desk Microphone", "desk"}, {"Side Input", "side"}, {"Big Interface", "big"}}; }
    juce::String usual() override { return "desk"; }
    bool hearsApps() override { return true; }
    std::vector<Device> apps() override { return {{"Music Player", "app|player"}}; }
    std::unique_ptr<Stream> open(const juce::String& id, Receive receive) override { return std::make_unique<Played>(heard, rate, id == "side", id == "big", std::move(receive)); }

private:
    // The sound over and over as if someone played it; the other's permission
    // is refused.
    class Played final : public Stream, private juce::Thread {
    public:
        Played(const juce::AudioBuffer<float>& sound, double sampleRate, bool refused, bool sixteen, Receive receiver) : juce::Thread("Made-up input"), heard(sound), rate(sampleRate), denied(refused || sound.getNumSamples() == 0), many(sixteen), receive(std::move(receiver)) {
            if (!denied) { startThread(); }
        }
        ~Played() override { stopThread(2000); }
        State state() const override { return denied ? State::refused : sent.load() ? State::running : State::starting; }

    private:
        void run() override {
            const auto began = juce::Time::getMillisecondCounterHiRes();
            constexpr int block = 256;
            for (juce::int64 at = 0; !threadShouldExit(); at += block) {
                const auto from = static_cast<int>(at % std::max(1, heard.getNumSamples() - block));
                std::vector<const float*> channels;
                for (int channel = 0; channel < heard.getNumChannels(); ++channel) { channels.push_back(heard.getReadPointer(channel, from)); }
                if (many) {
                    // Something is plugged into its third and fourth only.
                    std::vector<const float*> all(16, silence.data());
                    all[2] = all[3] = channels.front();
                    channels = std::move(all);
                }
                receive(channels.data(), static_cast<int>(channels.size()), block, rate);
                sent.store(true);
                const auto ahead = static_cast<double>(at + block) * 1000 / rate - (juce::Time::getMillisecondCounterHiRes() - began);
                if (ahead >= 1) { wait(static_cast<int>(ahead)); }
            }
        }
        const juce::AudioBuffer<float> heard;
        const double rate;
        const bool denied, many;
        const std::array<float, 256> silence {};
        Receive receive;
        std::atomic<bool> sent {false};
    };
    juce::AudioBuffer<float> heard;
    double rate = 48000;
};
}
#endif
