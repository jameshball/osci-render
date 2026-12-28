#pragma once

#include "Camera.h"
#include "CaptureEnding.h"
#include "LiveRecording.h"
#include "LiveSourceFrames.h"
#include "TextureSource.h"
#include "../import/RasterBeamBuilder.h"
#include "../model/Document.h"
#include <osci_texture_interop/osci_texture_interop.h>
#include <functional>
#include <map>

namespace motion {

// One live picture: received on its own thread (GL's, or the camera's) and
// fitted small at once, then traced on a thread of its own, the newest frame only, so it
// never falls behind.
class LiveTextureInput final : private juce::Thread {
public:
    LiveTextureInput() : juce::Thread("osci-motion live picture") { startThread(juce::Thread::Priority::normal); }
    ~LiveTextureInput() override {
        disconnect();
        stopping.store(true);
        signalThreadShouldExit();
        wake.signal();
        stopThread(4000);
    }

    // Message thread.
    void setSettings(const RasterSettings& value) {
        const juce::SpinLock::ScopedLockType lock(settingsLock);
        settings = value;
        dimension.store(value.resolution);
    }
    void connect(const osci::texture::SourceInfo& source) {
        disconnect();
        sourceId = source.opaqueId;
        // Its own flag: the grabber may post that it stopped or failed after
        // it (or this) is gone, and only to this connection.
        stopped = std::make_shared<std::atomic<bool>>(false);
        grabber = std::make_unique<osci::texture::OpenGLTextureFrameGrabber>(source);
        // Frames flow once it has started (it says so with its first).
        grabber->inputStarted = [](juce::String, int, int) {};
        grabber->frameReady = [this](const std::vector<std::uint8_t>& rgba, int width, int height, bool bottomUp) {
            received({rgba.data(), width, height, static_cast<std::size_t>(width) * 4, bottomUp}, false);
        };
        grabber->inputStopped = [flag = stopped] { flag->store(true); };
        grabber->inputFailed = [flag = stopped](juce::String) { flag->store(true); };
        grabber->start();
    }
    void connect(std::shared_ptr<camera::Shared> shared) {
        disconnect();
        lens = std::move(shared);
        lens->add(this, [this](const camera::Picture& picture) { received({picture.pixels, picture.width, picture.height, picture.stride, false, true}, true); });
    }
    void disconnect() {
        grabber = nullptr;
        if (lens != nullptr) { lens->remove(this); }
        lens = nullptr;
        {
            const juce::SpinLock::ScopedLockType lock(pendingLock);
            hasPending = false;
        }
        // One still being traced is from before: it isn't shown.
        const juce::SpinLock::ScopedLockType lock(latestLock);
        ++connection;
        latest = nullptr;
    }
    // Stops receiving but keeps the last picture, until a sender is found again.
    void letGo() { grabber = nullptr; }
    // Which sender it receives from: one instance of it, while it lasts.
    const juce::String& connectedTo() const { return sourceId; }
    bool connected() const { return (grabber != nullptr && !stopped->load()) || (lens != nullptr && lens->state() == camera::State::running); }
    // The camera it draws, while one is on.
    const std::shared_ptr<camera::Shared>& shared() const { return lens; }
    bool stoppedSending() const { return grabber != nullptr && stopped->load(); }
    std::uint64_t tracedFrames() const { return traced.load(); }
    std::shared_ptr<const PreparedSource> frame() const {
        const juce::SpinLock::ScopedLockType lock(latestLock);
        return latest;
    }

    void beginCapture(const juce::File& encoder, LiveRecording::Place place) {
        auto made = std::make_shared<LiveRecording>(encoder, place);
        const juce::SpinLock::ScopedLockType lock(captureLock);
        std::swap(recording, made);
    }
    // The recording, stopped now, for its caller to save or let go.
    std::shared_ptr<LiveRecording> finishCapture() {
        std::shared_ptr<LiveRecording> finished;
        {
            const juce::SpinLock::ScopedLockType lock(captureLock);
            std::swap(finished, recording);
        }
        if (finished != nullptr) { finished->stop(); }
        return finished;
    }
    // Stops recording at the last picture, keeping what came before.
    void endCapture() {
        const auto current = capture();
        if (current != nullptr) { current->end(CaptureEnding::disconnected); }
    }
    bool capturing() const { return capture() != nullptr; }
    // A recording still waiting to be saved, which ended by itself.
    bool captureEnded() const {
        const auto current = capture();
        return current != nullptr && current->ending() != CaptureEnding::none;
    }
    double captureSeconds() const {
        const auto current = capture();
        return current != nullptr ? current->seconds() : 0;
    }

private:
    std::shared_ptr<LiveRecording> capture() const {
        const juce::SpinLock::ScopedLockType lock(captureLock);
        return recording;
    }

    // The GL thread (the first frame, the message thread) or the camera's:
    // the picture fitted small, for the tracer to take.
    void received(const texture::Frame& frame, bool webcam) {
        const auto current = capture();
        if (current != nullptr) { current->take(frame, webcam); }
        const juce::SpinLock::ScopedLockType fitting(fitLock);
        const auto size = dimension.load();
        texture::fit(frame, webcam, size, scratch);
        std::uint64_t from = 0;
        {
            const juce::SpinLock::ScopedLockType lock(latestLock);
            from = connection;
        }
        {
            const juce::SpinLock::ScopedLockType lock(pendingLock);
            std::swap(pending, scratch);
            pendingSize = size;
            pendingFrom = from;
            hasPending = true;
        }
        wake.signal();
    }

    void run() override {
        std::vector<std::uint8_t> picture;
        while (!threadShouldExit()) {
            wake.wait(250);
            int size = 0;
            std::uint64_t from = 0;
            {
                const juce::SpinLock::ScopedLockType lock(pendingLock);
                if (!hasPending) { continue; }
                std::swap(picture, pending);
                size = pendingSize;
                from = pendingFrom;
                hasPending = false;
            }
            RasterSettings chosen;
            {
                const juce::SpinLock::ScopedLockType lock(settingsLock);
                chosen = settings;
            }
            if (size != chosen.resolution) { continue; }
            auto beam = RasterBeamBuilder::build(picture.data(), picture.size(), size, size, chosen, &stopping);
            std::shared_ptr<const PreparedSource> source;
            if (beam) {
                auto points = PreparedPointFrames::create(LiveRecording::frameRate, 1, chosen.pointsPerFrame, std::move(beam.points));
                if (points) { source = std::make_shared<const PreparedSource>(points.source); }
            }
            {
                const juce::SpinLock::ScopedLockType lock(latestLock);
                if (from != connection) { continue; }
                latest = source;
            }
            traced.fetch_add(1);
        }
    }

    std::unique_ptr<osci::texture::OpenGLTextureFrameGrabber> grabber;
    std::shared_ptr<camera::Shared> lens;
    // Goes up as each picture source is let go of; with `latest`, under its lock.
    std::uint64_t connection = 0;
    std::shared_ptr<std::atomic<bool>> stopped = std::make_shared<std::atomic<bool>>(false);
    juce::String sourceId;
    std::atomic<bool> stopping {false};
    std::atomic<int> dimension {RasterSettings().resolution};
    mutable juce::SpinLock settingsLock, fitLock, pendingLock, latestLock, captureLock;
    RasterSettings settings;
    std::vector<std::uint8_t> scratch, pending;
    int pendingSize = 0;
    bool hasPending = false;
    std::uint64_t pendingFrom = 0;
    juce::WaitableEvent wake;
    std::shared_ptr<const PreparedSource> latest;
    std::atomic<std::uint64_t> traced {0};
    std::shared_ptr<LiveRecording> recording;
};

// All methods and timer callbacks belong to the message thread. A shared
// picture connects whenever its app is sharing it, and again when it comes
// back. A webcam is only ever on because someone turned it on: never by
// opening a project, and never once nothing draws it.
class LiveTextureController final : private juce::Timer {
public:
    LiveTextureController(Document& document, std::function<void(std::vector<LiveSourceFrames::Entry>)> publish)
        : document(document), publish(std::move(publish)) { startTimerHz(60); }
    ~LiveTextureController() override { stopTimer(); }

    static bool available() { return osci::texture::getOpenGLBackendStatus().isAvailable(); }
    // The pictures apps are sharing now.
    static std::vector<texture::Sender> senders() {
        std::vector<texture::Sender> result;
        if (!available()) { return result; }
        for (const auto& source : osci::texture::listOpenGLSources()) { result.push_back({source.displayName, source.applicationName}); }
        return result;
    }

    // A webcam as it is now.
    struct Webcam {
        juce::String name;
        bool on = false;
        // Whether the computer has it.
        bool connected = false;
        camera::State state = camera::State::starting;
    };
    // As a live sound's.
    std::function<void(const Webcam&)> onLost, onBack;
    std::optional<Webcam> webcam(Id id) {
        const auto* asset = liveAsset(id);
        const auto sender = asset != nullptr ? texture::decode(asset->data) : std::nullopt;
        if (!sender.has_value() || sender->camera.isEmpty()) { return std::nullopt; }
        const auto& known = cameras();
        Webcam result {sender->name, false, std::any_of(known.begin(), known.end(), [&](const auto& device) { return device.id == sender->camera; })};
        const auto* session = findSession(asset->liveIdentity);
        if (session != nullptr && session->on) {
            result.on = true;
            if (session->input->shared() != nullptr) { result.state = session->input->shared()->state(); }
        }
        return result;
    }
    // The computer's cameras, looked for again at most once a second.
    const std::vector<camera::Device>& cameras() {
        const auto time = juce::Time::getMillisecondCounterHiRes() / 1000.0;
        if (time - camerasListed > 1) {
            known = camera::System::current().devices();
            camerasListed = time;
        }
        return known;
    }
    void turn(Id id, bool on) {
        reconcile();
        const auto* asset = liveAsset(id);
        for (auto& session : sessions) {
            if (asset != nullptr && session.identity == asset->liveIdentity && session.sender.camera.isNotEmpty()) { turn(session, on); }
        }
        poll();
    }
    // The webcams whose cameras are running: not one that is blocked,
    // unplugged or another app's.
    std::vector<Id> webcamsOn() const {
        std::vector<Id> result;
        for (const auto& asset : document.mainProject().assets) {
            const auto* session = findSession(asset->liveIdentity);
            if (session == nullptr || !session->on || session->input->shared() == nullptr) { continue; }
            const auto state = session->input->shared()->state();
            if (state == camera::State::running || state == camera::State::starting) { result.push_back(asset->id); }
        }
        return result;
    }

    juce::String statusText(Id id) const {
        const auto* asset = liveAsset(id);
        if (asset == nullptr) { return "Source unavailable"; }
        const auto isCamera = texture::isWebcam(asset->extension);
        if (!isCamera && !available()) { return texture::technology() + " isn't available on this computer"; }
        const auto sender = texture::decode(asset->data);
        const auto* session = findSession(asset->liveIdentity);
        const auto dot = juce::String::fromUTF8(" \xc2\xb7 ");
        if (session != nullptr && session->input->capturing()) { return "Recording" + dot + juce::String(recordedFor(session->input->captureSeconds())); }
        if (isCamera) { return session != nullptr && session->on ? juce::String() : juce::String("Off. Turn it on in Properties"); }
        if (session == nullptr && sessions.size() >= maximumInputs) { return "osci-motion receives at most 16 live pictures at once. Remove one to receive this one."; }
        if (session == nullptr || !session->input->connected()) {
            return "Waiting for " + (sender.has_value() ? sender->describe() : juce::String("the app")) + " to share its picture";
        }
        return session->rate > 0 ? "Live" + dot + juce::String(juce::roundToInt(session->rate)) + " fps" : juce::String("Connecting...");
    }
    bool live(Id id) const {
        const auto* session = sessionFor(id);
        return session != nullptr && session->input->connected() && session->rate > 0;
    }
    std::shared_ptr<const PreparedSource> frame(Id id) const {
        const auto* session = sessionFor(id);
        return session != nullptr ? session->input->frame() : nullptr;
    }

    juce::Result beginCapture(Id id, const juce::File& encoder, LiveRecording::Place place) {
        for (const auto& session : sessions) {
            if (session.input->capturing()) { return juce::Result::fail("Finish or discard the recording under way first."); }
        }
        const auto* session = sessionFor(id);
        if (session == nullptr || !session->input->connected()) { return juce::Result::fail("The picture isn't arriving yet, so there's nothing to record."); }
        session->input->beginCapture(encoder, place);
        return juce::Result::ok();
    }
    std::shared_ptr<LiveRecording> finishCapture(Id id) {
        const auto* session = sessionFor(id);
        return session != nullptr ? session->input->finishCapture() : nullptr;
    }
    void cancelCapture(Id id) { finishCapture(id); }
    void cancelAllCaptures() { for (const auto& session : sessions) { session.input->finishCapture(); } }
    bool capturing(Id id) const {
        const auto* session = sessionFor(id);
        return session != nullptr && session->input->capturing();
    }
    bool captureEnded(Id id) const {
        const auto* session = sessionFor(id);
        return session != nullptr && session->input->captureEnded();
    }

    void poll() {
        reconcile();
        std::vector<LiveSourceFrames::Entry> entries;
        for (const auto& session : sessions) { entries.push_back({session.identity, session.input->frame()}); }
        bool changed = entries.size() != previous.size();
        for (std::size_t index = 0; !changed && index < entries.size(); ++index) {
            changed = entries[index].identity != previous[index].identity || entries[index].source != previous[index].source;
        }
        if (changed) {
            previous = entries;
            publish(std::move(entries));
        }
    }

private:
    struct Session {
        std::shared_ptr<const LiveSourceIdentity> identity;
        texture::Sender sender;
        RasterSettings settings;
        std::unique_ptr<LiveTextureInput> input;
        // A webcam someone turned on.
        bool on = false;
        std::uint64_t counted = 0;
        double countedAt = 0, rate = 0;
        // When a camera that couldn't be had was last tried again.
        double retriedAt = 0;
        bool ran = false, lost = false;
    };
    static constexpr std::size_t maximumInputs = 16;

    void turn(Session& session, bool on) {
        session.on = on;
        session.ran = session.lost = false;
        if (!on) {
            session.input->endCapture();
            session.input->disconnect();
        } else {
            session.input->connect(shared(session.sender.camera));
        }
    }
    // The camera, open already if another source draws it.
    std::shared_ptr<camera::Shared> shared(const juce::String& device) {
        auto found = open[device].lock();
        if (found == nullptr) {
            found = std::make_shared<camera::Shared>(device);
            open[device] = found;
        }
        return found;
    }
    // A webcam's session as its source now is: another camera chosen carries
    // on if it was on; nothing drawing it turns it off; and one that went away
    // is tried again once it is back.
    void follow(Session& session, const Asset& asset, const texture::Sender& sender, bool look, double time) {
        if (session.sender != sender) {
            session.sender = sender;
            if (session.on) { turn(session, true); }
        }
        if (!session.on) { return; }
        if (document.assetUses(asset.id) == 0) {
            turn(session, false);
            return;
        }
        const auto& lens = session.input->shared();
        if (!look || lens == nullptr || lens->opening()) { return; }
        const auto state = lens->state();
        const auto tell = [&](const auto& told) {
            const auto now = webcam(asset.id);
            if (now.has_value() && told) { told(*now); }
        };
        if (state == camera::State::running) {
            session.ran = true;
            if (std::exchange(session.lost, false)) { tell(onBack); }
        } else if (session.ran && !session.lost && (state == camera::State::unplugged || state == camera::State::busy || state == camera::State::failed)) {
            session.lost = true;
            tell(onLost);
        }
        if (state == camera::State::unplugged || state == camera::State::failed) {
            const auto& devices = cameras();
            if (std::any_of(devices.begin(), devices.end(), [&](const auto& device) { return device.id == sender.camera; })) { lens->reopen(); }
        } else if ((state == camera::State::busy || state == camera::State::refused) && time - session.retriedAt > 2) {
            session.retriedAt = time;
            lens->reopen();
        }
    }

    const Asset* liveAsset(Id id) const {
        const auto asset = findAsset(document.mainProject().assets, id);
        return asset != nullptr && asset->liveIdentity != nullptr && texture::isSource(asset->extension) ? asset.get() : nullptr;
    }
    const Session* findSession(const std::shared_ptr<const LiveSourceIdentity>& identity) const {
        for (const auto& session : sessions) {
            if (identity != nullptr && session.identity == identity) { return &session; }
        }
        return nullptr;
    }
    const Session* sessionFor(Id id) const {
        const auto* asset = liveAsset(id);
        return asset != nullptr ? findSession(asset->liveIdentity) : nullptr;
    }

    // A session for each source the project has, settings kept current, and
    // (now and then) connected when its app is sharing.
    void reconcile() {
        // Listing or connecting to senders can run the message loop, and so
        // this timer: run again inside itself, it would change the sessions
        // this is walking.
        if (reconciling) { return; }
        const juce::ScopedValueSetter<bool> guard(reconciling, true);
        // Its own copy: an edit made while the loop runs replaces the project's.
        const auto assets = document.mainProject().assets;
        std::erase_if(sessions, [&](const auto& session) {
            return std::none_of(assets.begin(), assets.end(), [&](const auto& asset) { return asset->liveIdentity == session.identity; });
        });
        const auto time = juce::Time::getMillisecondCounterHiRes() / 1000.0;
        const auto look = time - lastLook > .5;
        std::optional<std::vector<osci::texture::SourceInfo>> sharing;
        for (const auto& asset : assets) {
            if (asset->liveIdentity == nullptr || !texture::isSource(asset->extension)) { continue; }
            const auto sender = texture::decode(asset->data);
            if (!sender.has_value()) { continue; }
            auto found = std::find_if(sessions.begin(), sessions.end(), [&](const auto& session) { return session.identity == asset->liveIdentity; });
            if (found == sessions.end()) {
                if (sessions.size() >= maximumInputs) { continue; }
                sessions.push_back({.identity = asset->liveIdentity, .sender = *sender, .settings = asset->rasterSettings, .input = std::make_unique<LiveTextureInput>()});
                found = std::prev(sessions.end());
                found->input->setSettings(asset->rasterSettings);
            }
            if (found->settings != asset->rasterSettings) {
                found->settings = asset->rasterSettings;
                found->input->setSettings(asset->rasterSettings);
            }
            // Frames a second, over the last second or so.
            if (time - found->countedAt >= 1) {
                const auto traced = found->input->tracedFrames();
                found->rate = found->countedAt > 0 && found->input->connected() ? static_cast<double>(traced - found->counted) / (time - found->countedAt) : 0;
                found->counted = traced;
                found->countedAt = time;
            }
            if (sender->camera.isNotEmpty()) {
                follow(*found, *asset, *sender, look, time);
                if (!found->input->connected()) { found->input->endCapture(); }
                continue;
            }
            // Another app's picture chosen for it.
            if (found->sender != *sender) {
                found->sender = *sender;
                found->input->disconnect();
            }
            // A sender gone (its app quit or restarted) doesn't always say so:
            // let go of it once it's no longer listed, keeping its last
            // picture, so the one that takes its name is found.
            // Only once its frames have stopped: listing senders spins the
            // message loop, and costs nothing while pictures still arrive.
            if (look && found->input->connected() && found->rate == 0 && found->countedAt > 0 && found->input->connectedTo().isNotEmpty() && available()) {
                if (!sharing.has_value()) { sharing = osci::texture::listOpenGLSources(); }
                const auto listed = std::any_of(sharing->begin(), sharing->end(), [&](const auto& source) { return source.opaqueId == found->input->connectedTo(); });
                if (!listed) { found->input->letGo(); }
            }
            // Its sender gone (stopped, or let go above): a capture ends there.
            if (!found->input->connected()) { found->input->endCapture(); }
            if (!look || found->input->connected() || !available()) { continue; }
            if (!sharing.has_value()) { sharing = osci::texture::listOpenGLSources(); }
            const auto match = std::find_if(sharing->begin(), sharing->end(), [&](const auto& source) {
                return source.displayName == sender->name && (sender->application.isEmpty() || source.applicationName == sender->application);
            });
            if (match != sharing->end()) {
                found->input->connect(*match);
                found->rate = 0;
            } else if (found->input->stoppedSending()) {
                found->input->disconnect();
            }
        }
        if (look) { lastLook = time; }
    }
    void timerCallback() override { poll(); }

    Document& document;
    std::function<void(std::vector<LiveSourceFrames::Entry>)> publish;
    std::vector<Session> sessions;
    std::map<juce::String, std::weak_ptr<camera::Shared>> open;
    std::vector<camera::Device> known;
    double camerasListed = -10;
    std::vector<LiveSourceFrames::Entry> previous;
    double lastLook = 0;
    bool reconciling = false;
};
}
