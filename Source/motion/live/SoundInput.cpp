#include "AppSound.h"
#include "SoundSource.h"

namespace motion::soundinput {
namespace {
// Its kind of device and its name: what JUCE knows one by.
constexpr auto divider = "|";

using Types = juce::OwnedArray<juce::AudioIODeviceType>;
Types& types() {
    static Types all;
    if (all.isEmpty()) {
        juce::AudioDeviceManager().createAudioDeviceTypes(all);
        for (auto* type : all) { type->scanForDevices(); }
    }
    return all;
}
// Windows lists every device again for each way of opening it: only the one
// that shares it with other apps is offered.
bool offered(const juce::AudioIODeviceType& type) {
#if JUCE_WINDOWS
    return type.getTypeName() == "Windows Audio";
#elif JUCE_LINUX
    return type.getTypeName() == "ALSA";
#else
    juce::ignoreUnused(type);
    return true;
#endif
}

class DeviceStream final : public Stream, private juce::AudioIODeviceCallback {
public:
    DeviceStream(juce::String wanted, Receive receiver) : id(std::move(wanted)), receive(std::move(receiver)) {
        const auto allowed = mayListen([self = juce::WeakReference<DeviceStream>(this)](bool granted) {
            if (self == nullptr) { return; }
            if (granted) { self->start(); } else { self->now.store(State::refused); }
        });
        if (allowed == State::running) { start(); } else { now.store(allowed); }
    }
    ~DeviceStream() override { close(); }

    State state() const override {
        const auto is = now.load();
        // One that has gone doesn't always say so: its sound just stops.
        if (is == State::running && juce::Time::getMillisecondCounter() - heardAt.load() > 1500) { return State::unplugged; }
        return is;
    }

private:
    void start() {
        now.store(State::starting);
        const auto kind = id.upToFirstOccurrenceOf(divider, false, false);
        const auto name = id.fromFirstOccurrenceOf(divider, false, false);
        for (auto* type : types()) {
            if (type->getTypeName() != kind || !type->getDeviceNames(true).contains(name)) { continue; }
            device.reset(type->createDevice({}, name));
            break;
        }
        if (device == nullptr) {
            now.store(State::unplugged);
            return;
        }
        // As it is set already: another rate or size would interrupt what
        // else is using it, osci-motion's own sound too.
        const auto rates = device->getAvailableSampleRates();
        const auto rate = device->getCurrentSampleRate() > 0 ? device->getCurrentSampleRate() : rates.contains(48000.0) ? 48000.0 : rates.isEmpty() ? 48000.0 : rates[0];
        const auto size = device->getCurrentBufferSizeSamples() > 0 ? device->getCurrentBufferSizeSamples() : device->getDefaultBufferSize();
        juce::BigInteger channels;
        // All of them, for whichever each source listens to.
        channels.setRange(0, std::min(livesound::mostChannels, device->getInputChannelNames().size()), true);
        const auto error = device->open(channels, {}, rate, size);
        if (error.isNotEmpty() || !device->isOpen()) {
            close();
            now.store(State::busy);
            return;
        }
        heardAt.store(juce::Time::getMillisecondCounter());
        device->start(this);
    }
    void close() {
        if (device == nullptr) { return; }
        device->stop();
        device->close();
        device = nullptr;
    }

    void audioDeviceIOCallbackWithContext(const float* const* inputs, int inputCount, float* const* outputs, int outputCount, int frames, const juce::AudioIODeviceCallbackContext&) override {
        for (int channel = 0; channel < outputCount; ++channel) {
            if (outputs[channel] != nullptr) { juce::FloatVectorOperations::clear(outputs[channel], frames); }
        }
        heardAt.store(juce::Time::getMillisecondCounter(), std::memory_order_relaxed);
        now.store(State::running, std::memory_order_relaxed);
        if (inputCount > 0) { receive(inputs, inputCount, frames, opened.load(std::memory_order_relaxed)); }
    }
    void audioDeviceAboutToStart(juce::AudioIODevice* started) override { opened.store(started->getCurrentSampleRate()); }
    void audioDeviceStopped() override {}
    void audioDeviceError(const juce::String&) override { now.store(State::unplugged); }

    const juce::String id;
    const Receive receive;
    std::unique_ptr<juce::AudioIODevice> device;
    std::atomic<State> now {State::starting};
    std::atomic<juce::uint32> heardAt {0};
    std::atomic<double> opened {48000};
    JUCE_DECLARE_WEAK_REFERENCEABLE(DeviceStream)
};

class NativeSystem final : public System {
public:
    std::vector<Device> devices() override {
        std::vector<Device> result;
        for (auto* type : types()) {
            if (!offered(*type)) { continue; }
            type->scanForDevices();
            for (const auto& name : type->getDeviceNames(true)) { result.push_back({name, type->getTypeName() + divider + name}); }
        }
        return result;
    }
    juce::String usual() override {
        for (auto* type : types()) {
            if (!offered(*type)) { continue; }
            const auto names = type->getDeviceNames(true);
            const auto index = type->getDefaultDeviceIndex(true);
            if (juce::isPositiveAndBelow(index, names.size())) { return type->getTypeName() + divider + names[index]; }
        }
        return {};
    }
    bool hearsApps() override { return apps::available(); }
    std::vector<Device> apps() override { return apps::playing(); }
    std::unique_ptr<Stream> open(const juce::String& id, Receive receive) override {
        if (apps::isOne(id)) { return apps::open(id, std::move(receive)); }
        return std::make_unique<DeviceStream>(id, std::move(receive));
    }
    void showPermissionSettings(const juce::String& id) override {
        if (apps::isOne(id)) { apps::showPermissionSettings(); } else { showListeningSettings(); }
    }
};
}

System& System::native() {
    static NativeSystem system;
    return system;
}

#if !JUCE_MAC
State mayListen(std::function<void(bool)>) { return State::running; }
void showListeningSettings() {
#if JUCE_WINDOWS
    juce::URL("ms-settings:privacy-microphone").launchInDefaultBrowser();
#endif
}
#endif
}
