#pragma once

#include <JuceHeader.h>
#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

// The computer's cameras: which there are, and one held open while it is
// drawn. What each system does is in Camera_mac.mm, Camera_windows.cpp and
// Camera_linux.cpp; tests put their own in its place.
namespace motion::camera {

// A camera, by the name people know it by and an id that stays the same.
struct Device {
    juce::String name, id;
    bool operator==(const Device&) const = default;
};

enum class State {
    starting,
    asking,    // The system is asking whether osci-motion may use it.
    running,
    refused,   // It may not, until the system's settings say otherwise.
    unplugged,
    busy,      // Another app has it.
    asleep,    // The lid is closed over it.
    failed
};

// One picture: four bytes a pixel, blue first (the fourth means nothing), rows
// top first and `stride` bytes apart. Good only during the call.
struct Picture {
    const std::uint8_t* pixels = nullptr;
    int width = 0, height = 0;
    std::size_t stride = 0;
};
// Called on the camera's own thread, never once its stream has gone.
using Receive = std::function<void(const Picture&)>;

class Stream {
public:
    virtual ~Stream() = default;
    virtual State state() const = 0;
};

class System {
public:
    virtual ~System() = default;
    // Whether osci-motion can use cameras here at all.
    virtual bool available() const { return true; }
    virtual std::vector<Device> devices() = 0;
    // Returns at once; the stream says how it gets on. Asks for permission
    // first where the system wants it.
    virtual std::unique_ptr<Stream> open(const juce::String& id, Receive receive) = 0;
    // Where people allow a camera they had refused.
    virtual void showPermissionSettings() {}

    static System& current() { return replacement() != nullptr ? *replacement() : native(); }
    // Tests' own, instead of the computer's.
    static std::unique_ptr<System>& replacement() {
        static std::unique_ptr<System> own;
        return own;
    }

private:
    static System& native();
};

// One camera open once, however many sources draw it. Message thread, but
// for the pictures.
class Shared {
public:
    explicit Shared(juce::String device) : id(std::move(device)) { reopen(); }
    ~Shared() { stream = nullptr; }

    const juce::String& device() const { return id; }
    // While one that couldn't be had is tried again, still why it couldn't:
    // it would say it was starting every time otherwise.
    State state() const {
        const auto now = stream != nullptr ? stream->state() : State::failed;
        return now == State::starting && retrying.has_value() ? *retrying : now;
    }
    // Still opening: whoever tries it again leaves it to finish.
    bool opening() const { return stream != nullptr && stream->state() == State::starting; }
    // Tried again: plugged back in, or let go by the app that had it.
    void reopen() {
        if (stream != nullptr) { retrying = state(); }
        stream = nullptr;
        stream = System::current().open(id, [this](const Picture& picture) {
            const juce::ScopedLock lock(listening);
            for (const auto& [who, receive] : listeners) { receive(picture); }
        });
    }
    void add(const void* who, Receive receive) {
        const juce::ScopedLock lock(listening);
        listeners.emplace_back(who, std::move(receive));
    }
    // Not called again once this returns.
    void remove(const void* who) {
        const juce::ScopedLock lock(listening);
        std::erase_if(listeners, [who](const auto& listener) { return listener.first == who; });
    }

private:
    const juce::String id;
    // Held while a picture is taken in, a few milliseconds: never by the
    // audio thread.
    juce::CriticalSection listening;
    std::vector<std::pair<const void*, Receive>> listeners;
    std::unique_ptr<Stream> stream;
    std::optional<State> retrying;
};
}
