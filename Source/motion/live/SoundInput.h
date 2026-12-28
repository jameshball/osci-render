#pragma once

#include "Camera.h"

// The computer's sound inputs: which there are, and one held open while it is
// listened to. SoundInput.cpp opens them, and SoundInput_mac.mm asks macOS
// first; tests put their own in its place.
namespace motion::soundinput {
using Device = camera::Device;
using State = camera::State;

// So many channels of sound at once, on the input's own thread: it never
// waits, nor takes or gives back memory. Never called once its stream has gone.
using Receive = std::function<void(const float* const* channels, int count, int frames, double rate)>;

class Stream {
public:
    virtual ~Stream() = default;
    virtual State state() const = 0;
};

// All on the message thread.
class System {
public:
    virtual ~System() = default;
    virtual std::vector<Device> devices() = 0;
    // The one people have chosen for the whole computer, if it says.
    virtual juce::String usual() { return {}; }
    // Other apps that are playing something, and whether what they play can be
    // listened to here (see AppSound.h).
    virtual bool hearsApps() { return false; }
    virtual std::vector<Device> apps() { return {}; }
    // The stream says how it gets on. Asks for permission first where the
    // system wants it, and is only opened once that's given.
    virtual std::unique_ptr<Stream> open(const juce::String& id, Receive receive) = 0;
    // Where people allow what they had refused, for one of these.
    virtual void showPermissionSettings(const juce::String&) {}

    static System& current() { return replacement() != nullptr ? *replacement() : native(); }
    // Tests' own, instead of the computer's.
    static std::unique_ptr<System>& replacement() {
        static std::unique_ptr<System> own;
        return own;
    }

private:
    static System& native();
};

// Whether the system lets osci-motion listen: running if it does, refused, or
// asking, when `answered` is called later on the message thread.
State mayListen(std::function<void(bool)> answered);
void showListeningSettings();
}
