#pragma once

#include "Camera.h"

// Two cameras that aren't there, for tests driving the app: a real one would
// ask someone at the computer for permission. Only in builds made for
// automation, and only once a test names the picture one of them sees.
#if JUCEWRIGHT_ENABLE_AUTOMATION
namespace motion::camera {
class AutomationCameras final : public System {
public:
    static void useIfAsked() {
        const auto picture = juce::SystemStats::getEnvironmentVariable("OSCI_MOTION_AUTOMATION_CAMERA", {});
        if (picture.isNotEmpty()) { replacement() = std::make_unique<AutomationCameras>(juce::File(picture)); }
    }
    explicit AutomationCameras(const juce::File& file) : seen(juce::ImageFileFormat::loadFrom(file).convertedToFormat(juce::Image::ARGB)) {}
    std::vector<Device> devices() override { return {{"Desk Camera", "desk"}, {"Side Camera", "side"}}; }
    std::unique_ptr<Stream> open(const juce::String& id, Receive receive) override { return std::make_unique<Still>(seen, id == "side", std::move(receive)); }

private:
    // The picture thirty times a second, swaying a little; the side camera's
    // permission is refused.
    class Still final : public Stream, private juce::Thread {
    public:
        Still(const juce::Image& picture, bool refused, Receive receiver) : juce::Thread("Made-up camera"), image(picture), denied(refused), receive(std::move(receiver)) {
            if (!denied) { startThread(); }
        }
        ~Still() override { stopThread(2000); }
        State state() const override { return denied ? State::refused : sent.load() ? State::running : State::starting; }

    private:
        void run() override {
            const juce::Image::BitmapData pixels(image, juce::Image::BitmapData::readOnly);
            const auto margin = image.getWidth() / 20;
            for (int frame = 0; !threadShouldExit(); ++frame) {
                const auto sway = margin + static_cast<int>(margin * std::sin(frame * .1));
                receive({pixels.getPixelPointer(sway, 0), image.getWidth() - 2 * margin, image.getHeight(), static_cast<std::size_t>(pixels.lineStride)});
                sent.store(true);
                wait(33);
            }
        }
        const juce::Image image;
        const bool denied;
        Receive receive;
        std::atomic<bool> sent {false};
    };
    juce::Image seen;
};
}
#endif
