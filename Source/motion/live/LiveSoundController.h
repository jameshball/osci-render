#pragma once

#include "LiveListener.h"
#include "AppSound.h"
#include "SoundRecording.h"
#include "SoundSource.h"
#include "../model/Document.h"
#include "../model/LiveSoundSpans.h"
#include "../model/LiveSounds.h"
#include <map>

namespace motion {
// The modulators that listen to one live sound: asked for by whoever prepares
// a picture, on any thread, and worked out by the thread that listens.
class LiveEars {
public:
    using Followers = std::vector<std::shared_ptr<LiveListener::Follower>>;
    using Standing = std::vector<std::shared_ptr<LiveHeights>>;

    std::shared_ptr<const LiveLevels> levels(const Modulation& shape) {
        const auto wanted = LiveListener::heardAs(shape);
        const auto known = [&]() -> std::shared_ptr<const LiveLevels> {
            for (const auto& each : followers) {
                if (each->shape == wanted) { return each->levels; }
            }
            return nullptr;
        };
        std::shared_ptr<const LiveHistory> before;
        std::uint64_t earliest = 0;
        {
            const juce::SpinLock::ScopedLockType lock(guard);
            if (auto levels = known()) { return levels; }
            before = history;
            earliest = since;
        }
        // It goes through all that was heard before anyone has it, and without
        // holding up the listening.
        auto made = std::make_shared<LiveListener::Follower>(shape);
        if (before != nullptr) { made->follow(before, earliest); }
        const juce::SpinLock::ScopedLockType lock(guard);
        if (auto levels = known()) { return levels; }
        if (wanted.follows == MusicFollows::steps) {
            const auto last = std::find_if(followers.rbegin(), followers.rend(), [&](const auto& each) { return each->shape.follows == MusicFollows::steps && each->shape.band == wanted.band; });
            if (last != followers.rend() && (*last)->levels->heard()) { made->countFrom(**last); }
        }
        followers.push_back(std::move(made));
        return followers.back()->levels;
    }
    std::shared_ptr<const LiveHeights> heights(double fall) {
        const auto known = [&]() -> std::shared_ptr<const LiveHeights> {
            for (const auto& each : standing) {
                if (each->fall == fall) { return each; }
            }
            return nullptr;
        };
        std::shared_ptr<const LiveHistory> before;
        std::uint64_t earliest = 0;
        {
            const juce::SpinLock::ScopedLockType lock(guard);
            if (auto heights = known()) { return heights; }
            before = history;
            earliest = since / 2;
        }
        auto made = std::make_shared<LiveHeights>(fall);
        if (before != nullptr) { made->follow(before, earliest); }
        const juce::SpinLock::ScopedLockType lock(guard);
        if (auto heights = known()) { return heights; }
        standing.push_back(std::move(made));
        standingSince.push_back(0);
        return standing.back();
    }
    // The listening thread: those anyone still holds. One nobody has held for
    // a few seconds is let go of, not at once: a picture is prepared again
    // with every edit.
    void hear(Followers& into, Standing& heights, double now, const std::shared_ptr<LiveHistory>& all) {
        Followers gone;
        Standing fallen;
        const juce::SpinLock::ScopedLockType lock(guard);
        if (history != all) {
            history = all;
            since = 0;
        }
        std::erase_if(followers, [&](const auto& each) {
            if (each->levels.use_count() > 1) { each->heldAt = now; }
            if (each->heldAt == 0) { each->heldAt = now; }
            const auto idle = now - each->heldAt > 5;
            if (idle) { gone.push_back(each); }
            return idle;
        });
        into.insert(into.end(), followers.begin(), followers.end());
        for (std::size_t index = 0; index < standing.size();) {
            if (standing[index].use_count() > 1 || standingSince[index] == 0) { standingSince[index] = now; }
            if (now - standingSince[index] > 5) {
                fallen.push_back(std::move(standing[index]));
                standing.erase(standing.begin() + static_cast<std::ptrdiff_t>(index));
                standingSince.erase(standingSince.begin() + static_cast<std::ptrdiff_t>(index));
            } else {
                heights.push_back(standing[index++]);
            }
        }
    }
    // Once nothing is listening: they give nothing.
    void hush() {
        const juce::SpinLock::ScopedLockType lock(guard);
        for (const auto& each : followers) { each->levels->clear(); }
        for (const auto& each : standing) { each->clear(); }
        if (history != nullptr) { since = history->reached(); }
    }

private:
    juce::SpinLock guard;
    // What the sound has had in it lately, and the step since it was last off.
    std::shared_ptr<const LiveHistory> history;
    std::uint64_t since = 0;
    Followers followers;
    Standing standing;
    // When someone last had each.
    std::vector<double> standingSince;
};

class LiveSoundInput;

// One of the computer's inputs, open while any live sound that listens to it is
// on, each to the channels of it that it wants. All of its channels come in, so
// that others can be looked for while it is.
class LiveSoundDevice final {
public:
    explicit LiveSoundDevice(juce::String device) : id(std::move(device)) {
        for (auto& each : peaks) { each.store(0, std::memory_order_relaxed); }
        reopen();
    }
    ~LiveSoundDevice() { stream = nullptr; }

    const juce::String id;
    soundinput::State state() const {
        const auto now = stream != nullptr ? stream->state() : soundinput::State::failed;
        return now == soundinput::State::starting && retrying.has_value() ? *retrying : now;
    }
    void reopen() {
        if (stream != nullptr) { retrying = state(); }
        stream = nullptr;
        stream = soundinput::System::current().open(id, [this](const float* const* channels, int count, int frames, double rate) { receive(channels, count, frames, rate); });
    }
    void add(LiveSoundInput& input) {
        const juce::SpinLock::ScopedLockType lock(guard);
        inputs.push_back(&input);
    }
    void remove(LiveSoundInput& input) {
        const juce::SpinLock::ScopedLockType lock(guard);
        std::erase(inputs, &input);
    }
    // How many there are, once it has come in.
    int channels() const { return count.load(std::memory_order_relaxed); }
    // How loud one has been since this was last asked.
    float loudest(int channel) { return juce::isPositiveAndBelow(channel, livesound::mostChannels) ? peaks[static_cast<std::size_t>(channel)].exchange(0, std::memory_order_relaxed) : 0.0f; }

private:
    // The input's thread.
    void receive(const float* const* channels, int channelCount, int frames, double rate);

    juce::SpinLock guard;
    std::vector<LiveSoundInput*> inputs;
    std::array<std::atomic<float>, livesound::mostChannels> peaks;
    std::atomic<int> count {0};
    std::unique_ptr<soundinput::Stream> stream;
    std::optional<soundinput::State> retrying;
};

// What one live sound listens to of an input. The input's thread only leaves
// its samples here; a thread of its own works out what they give, a few
// thousandths of a second behind.
class LiveSoundInput final : private juce::Thread {
public:
    LiveSoundInput(std::shared_ptr<LiveSoundDevice> from, const std::vector<int>& channels) : juce::Thread("osci-motion live sound"), source(std::move(from)) {
        choose(channels);
        startThread(juce::Thread::Priority::high);
        source->add(*this);
    }
    ~LiveSoundInput() override {
        source->remove(*this);
        stopThread(2000);
        for (const auto& each : listening) { each->hush(); }
    }

    const std::shared_ptr<LiveSoundDevice>& device() const { return source; }
    soundinput::State state() const { return source->state(); }
    // Other channels of it, from now on. None: the first two.
    void choose(const std::vector<int>& channels) {
        std::uint64_t next = 0;
        for (const auto channel : channels) { next |= juce::isPositiveAndBelow(channel, livesound::mostChannels) ? std::uint64_t {1} << channel : 0; }
        chosen.store(next, std::memory_order_relaxed);
    }
    void add(const std::shared_ptr<LiveEars>& ears) {
        const juce::SpinLock::ScopedLockType lock(guard);
        if (std::find(listening.begin(), listening.end(), ears) == listening.end()) { listening.push_back(ears); }
    }
    void remove(const std::shared_ptr<LiveEars>& ears) {
        {
            // Held through each step of the listening, so none comes after.
            const juce::ScopedLock lock(stepping);
            const juce::SpinLock::ScopedLockType quick(guard);
            std::erase(listening, ears);
        }
        ears->hush();
    }
    // One that has stopped coming in gives nothing, rather than hold what it
    // moves where it was, or the others back at when it stopped.
    void hushIfStopped() {
        const auto now = state();
        if (now == soundinput::State::running || now == soundinput::State::starting) { return; }
        const juce::ScopedLock lock(stepping);
        const juce::SpinLock::ScopedLockType quick(guard);
        for (const auto& each : listening) { each->hush(); }
    }
    // How loud it has been, at its loudest, since this was last asked: 1 is
    // as loud as it can be.
    float loudest() { return peak.exchange(0); }
    // Whether nothing at all has come in for a few seconds, on an input that is
    // running: one that is muted, or an app that has paused.
    bool silent() const { return state() == soundinput::State::running && juce::Time::getMillisecondCounterHiRes() - soundAt.load(std::memory_order_relaxed) > 3000; }
    // The last few seconds of it.
    const std::shared_ptr<LiveBands>& bands() const { return heard; }
    // Records what comes in from now on, or no longer does.
    void record(std::shared_ptr<SoundRecording> next) {
        const juce::SpinLock::ScopedLockType lock(recordingLock);
        std::swap(recording, next);
    }

    // The input's thread, with all of its channels.
    void receive(const float* const* all, int allCount, int frames, double rate) {
        std::array<const float*, livesound::mostChannels> channels;
        auto wanted = chosen.load(std::memory_order_relaxed);
        // One that had more when they were chosen: the first two instead.
        if (allCount < livesound::mostChannels) { wanted &= (std::uint64_t {1} << allCount) - 1; }
        if (wanted == 0) { wanted = 3; }
        int count = 0;
        for (int channel = 0; channel < std::min(allCount, livesound::mostChannels); ++channel) {
            if ((wanted >> channel & 1) != 0) { channels[static_cast<std::size_t>(count++)] = all[channel]; }
        }
        sampleRate.store(rate, std::memory_order_relaxed);
        {
            // Held elsewhere only to be changed: then this block goes without,
            // rather than wait.
            const juce::SpinLock::ScopedTryLockType lock(recordingLock);
            if (lock.isLocked() && recording != nullptr) {
                if (count <= 2) {
                    recording->take(channels.data(), count, frames, rate);
                } else {
                    // One is on both sides, two are left and right, and more are
                    // together in the middle.
                    for (int from = 0; from < frames; from += static_cast<int>(together.size())) {
                        const auto size = std::min(frames - from, static_cast<int>(together.size()));
                        juce::FloatVectorOperations::clear(together.data(), size);
                        for (int channel = 0; channel < count; ++channel) {
                            const auto* one = channels[static_cast<std::size_t>(channel)];
                            if (one != nullptr) { juce::FloatVectorOperations::addWithMultiply(together.data(), one + from, 1.0f / static_cast<float>(count), size); }
                        }
                        const std::array<const float*, 1> middle {together.data()};
                        recording->take(middle.data(), 1, size, rate);
                    }
                }
            }
        }
        const auto space = queue.write(std::min(frames, queue.getFreeSpace()));
        auto most = 0.0f;
        const auto fill = [&](int start, int size, int from) {
            for (int index = 0; index < size; ++index) {
                auto sum = 0.0f;
                auto heard = 0;
                for (int channel = 0; channel < count; ++channel) {
                    const auto* samplesOf = channels[static_cast<std::size_t>(channel)];
                    if (samplesOf == nullptr) { continue; }
                    sum += samplesOf[from + index];
                    ++heard;
                }
                const auto value = heard > 0 ? sum / static_cast<float>(heard) : 0.0f;
                samples[static_cast<std::size_t>(start + index)] = std::isfinite(value) ? value : 0.0f;
                most = std::max(most, std::abs(samples[static_cast<std::size_t>(start + index)]));
            }
        };
        fill(space.startIndex1, space.blockSize1, 0);
        fill(space.startIndex2, space.blockSize2, space.blockSize1);
        if (most > peak.load(std::memory_order_relaxed)) { peak.store(most, std::memory_order_relaxed); }
        // Under -90 dB, not even a quiet room's hiss.
        if (most > 3.0e-5f) { soundAt.store(juce::Time::getMillisecondCounterHiRes(), std::memory_order_relaxed); }
    }

private:
    static constexpr int room = 1 << 16;

    void run() override {
        std::array<float, sound::hop> step {};
        std::size_t filled = 0;
        std::vector<float> block(4096);
        LiveEars::Followers followers;
        LiveEars::Standing standing;
        double rate = 0, position = 0;
        float before = 0;
        std::array<juce::IIRFilter, 2> lowPass;
        while (!threadShouldExit()) {
            const auto ready = std::min(queue.getNumReady(), static_cast<int>(block.size()));
            if (ready == 0) {
                wait(2);
                continue;
            }
            {
                const auto space = queue.read(ready);
                std::copy_n(samples.begin() + space.startIndex1, space.blockSize1, block.begin());
                std::copy_n(samples.begin() + space.startIndex2, space.blockSize2, block.begin() + space.blockSize1);
            }
            if (const auto now = sampleRate.load(); now != rate) {
                rate = now;
                position = 0;
                // Nothing the listening's own rate can't hold.
                for (std::size_t index = 0; index < lowPass.size(); ++index) {
                    lowPass[index].reset();
                    lowPass[index].setCoefficients(juce::IIRCoefficients::makeLowPass(rate, std::min(10500.0, rate * .45), index == 0 ? .5412 : 1.3066));
                }
            }
            const auto stride = rate / sound::analysisRate;
            for (int index = 0; index < ready; ++index) {
                auto value = block[static_cast<std::size_t>(index)];
                for (auto& filter : lowPass) { value = filter.processSingleSampleRaw(value); }
                // Each of the listening's samples that falls between the last and this.
                for (; position < 1; position += stride) {
                    step[filled++] = before + (value - before) * static_cast<float>(position);
                    if (filled < step.size()) { continue; }
                    filled = 0;
                    const juce::ScopedLock lock(stepping);
                    followers.clear();
                    standing.clear();
                    {
                        const juce::SpinLock::ScopedLockType quick(guard);
                        const auto now = juce::Time::getMillisecondCounterHiRes() / 1000;
                        for (const auto& each : listening) { each->hear(followers, standing, now, listener.all()); }
                    }
                    listener.take(step.data(), followers, juce::Time::getMillisecondCounterHiRes() / 1000, standing);
                    heard->add(listener.heard());
                }
                position -= 1;
                before = value;
            }
        }
    }

    const std::shared_ptr<LiveSoundDevice> source;
    std::atomic<std::uint64_t> chosen {0};
    std::array<float, 1024> together {};
    std::vector<float> samples = std::vector<float>(room);
    juce::AbstractFifo queue {room};
    std::atomic<double> sampleRate {48000};
    std::atomic<float> peak {0};
    std::atomic<double> soundAt {juce::Time::getMillisecondCounterHiRes()};
    LiveListener listener;
    const std::shared_ptr<LiveBands> heard = std::make_shared<LiveBands>();
    juce::CriticalSection stepping;
    juce::SpinLock guard, recordingLock;
    std::shared_ptr<SoundRecording> recording;
    std::vector<std::shared_ptr<LiveEars>> listening;
};

inline void LiveSoundDevice::receive(const float* const* channels, int channelCount, int frames, double rate) {
    const auto there = std::min(channelCount, livesound::mostChannels);
    count.store(there, std::memory_order_relaxed);
    for (int channel = 0; channel < there; ++channel) {
        if (channels[channel] == nullptr) { continue; }
        const auto range = juce::FloatVectorOperations::findMinAndMax(channels[channel], frames);
        const auto most = std::max(std::abs(range.getStart()), std::abs(range.getEnd()));
        auto& peak = peaks[static_cast<std::size_t>(channel)];
        if (std::isfinite(most) && most > peak.load(std::memory_order_relaxed)) { peak.store(most, std::memory_order_relaxed); }
    }
    // Held elsewhere only to be changed: then this block goes without, rather
    // than wait.
    const juce::SpinLock::ScopedTryLockType lock(guard);
    if (!lock.isLocked()) { return; }
    for (auto* input : inputs) { input->receive(channels, channelCount, frames, rate); }
}

// The project's live sounds. As a webcam, one is only ever on because someone
// turned it on: never by opening a project, and never once no clip has it.
// Message thread, but for levels().
class LiveSoundController final : public LiveSounds, private juce::Timer {
public:
    explicit LiveSoundController(Document& document) : document(document) { startTimerHz(10); }
    ~LiveSoundController() override { stopTimer(); }

    std::shared_ptr<const LiveLevels> levels(const std::shared_ptr<const LiveSourceIdentity>& sound, const Modulation& shape) override { return earsOf(sound)->levels(shape); }
    std::shared_ptr<const LiveHeights> heights(const std::shared_ptr<const LiveSourceIdentity>& sound, double fall) override { return earsOf(sound)->heights(fall); }

    // One as it is now.
    struct Sound {
        juce::String name;
        // Another app's, not an input's.
        bool on = false, connected = false, app = false;
        soundinput::State state = soundinput::State::starting;
        // On, and nothing at all is coming in.
        bool silent = false;
        // How many channels its input has, once it has come in, and those
        // listened to.
        int channels = 0;
        std::vector<int> listenedTo {};
    };
    // One that was coming in and stopped without being turned off, and once it
    // is back.
    std::function<void(Id, const Sound&)> onLost, onBack;
    // One that was on when the last clip of it went is on the timeline again
    // (undone, or pasted), and off.
    std::function<void()> onReturned;
    std::optional<Sound> sound(Id id) {
        const auto asset = liveAsset(id);
        const auto input = asset != nullptr ? livesound::decode(asset->data) : std::nullopt;
        if (!input.has_value()) { return std::nullopt; }
        const auto& devices = inputs();
        Sound result {input->name, false, std::any_of(devices.begin(), devices.end(), [&](const auto& device) { return device.id == input->id; })};
        // One that isn't playing now may yet.
        result.app = soundinput::apps::isOne(input->id);
        result.connected = result.connected || (result.app && soundinput::System::current().hearsApps());
        const auto found = sessions.find(asset->liveIdentity);
        if (found != sessions.end() && found->second.input != nullptr) {
            result.on = true;
            result.state = found->second.input->state();
            result.silent = found->second.input->silent();
            result.channels = result.app ? 0 : found->second.input->device()->channels();
            result.listenedTo = livesound::listenedTo(input->channels, result.channels);
        }
        return result;
    }
    // The computer's inputs, looked for again at most every two seconds.
    const std::vector<soundinput::Device>& inputs() {
        const auto now = juce::Time::getMillisecondCounterHiRes() / 1000;
        if (now - listed > 2) {
            known = soundinput::System::current().devices();
            listed = now;
        }
        return known;
    }
    void showPermissionSettings(Id id) {
        const auto asset = liveAsset(id);
        const auto input = asset != nullptr ? livesound::decode(asset->data) : std::nullopt;
        if (input.has_value()) { soundinput::System::current().showPermissionSettings(input->id); }
    }
    void turn(Id id, bool on) {
        const auto asset = liveAsset(id);
        const auto input = asset != nullptr ? livesound::decode(asset->data) : std::nullopt;
        if (!input.has_value()) { return; }
        auto& session = sessions[asset->liveIdentity];
        session.device = input->id;
        session.channels = input->channels;
        if (on) { connect(asset->liveIdentity, session); } else { disconnect(asset->liveIdentity, session); }
    }
    // `blank` and `skip`: where on the timeline it starts (see SoundRecording).
    juce::Result beginCapture(Id id, double blank, double skip) {
        auto* session = sessionOf(id);
        if (session == nullptr || session->input == nullptr || session->input->state() != soundinput::State::running) { return juce::Result::fail("No sound is arriving yet, so there's nothing to record."); }
        for (const auto& [identity, each] : sessions) {
            if (each.recording != nullptr) { return juce::Result::fail("Finish or discard the recording under way first."); }
        }
        session->recording = std::make_shared<SoundRecording>(blank, skip);
        session->input->record(session->recording);
        return juce::Result::ok();
    }
    // The recording, stopped now, for its caller to save or let go.
    std::shared_ptr<SoundRecording> finishCapture(Id id) {
        auto* session = sessionOf(id);
        if (session == nullptr || session->recording == nullptr) { return nullptr; }
        session->recording->stop();
        if (session->input != nullptr) { session->input->record(nullptr); }
        return std::exchange(session->recording, nullptr);
    }
    void cancelCapture(Id id) { finishCapture(id); }
    void cancelAllCaptures() {
        for (const auto& asset : document.mainProject().assets) { finishCapture(asset->id); }
    }
    bool capturing(Id id) { return captureOf(id) != nullptr; }
    bool captureEnded(Id id) {
        const auto* recording = captureOf(id);
        return recording != nullptr && recording->ending() != CaptureEnding::none;
    }
    // For the library: only where it says more than that it is one.
    juce::String statusText(Id id) {
        const auto* recording = captureOf(id);
        if (recording != nullptr) { return "Recording" + juce::String::fromUTF8(" \xc2\xb7 ") + juce::String(recordedFor(recording->seconds())); }
        const auto now = sound(id);
        return !now.has_value() ? juce::String("Source unavailable") : !now->on ? juce::String("Off. Turn it on in Properties") : juce::String();
    }
    // Those that are listening, or about to.
    std::vector<Id> on() const {
        std::vector<Id> result;
        for (const auto& asset : document.mainProject().assets) {
            const auto found = sessions.find(asset->liveIdentity);
            if (asset->liveIdentity == nullptr || found == sessions.end() || found->second.input == nullptr) { continue; }
            const auto state = found->second.input->state();
            if (state == soundinput::State::running || state == soundinput::State::starting) { result.push_back(asset->id); }
        }
        return result;
    }
    // How loud one channel of its input has been, listened to or not.
    float loudest(Id id, int channel) {
        const auto* session = sessionOf(id);
        return session != nullptr && session->input != nullptr ? session->input->device()->loudest(channel) : 0;
    }
    float loudest(Id id) {
        const auto asset = liveAsset(id);
        const auto found = asset != nullptr ? sessions.find(asset->liveIdentity) : sessions.end();
        return found != sessions.end() && found->second.input != nullptr ? found->second.input->loudest() : 0;
    }
    // One that is coming in on what a modulator listens to (one track, or all
    // of them at 0) at a time in the project: its last few seconds, and what a
    // modulator gives from it.
    struct Heard {
        std::shared_ptr<const LiveBands> bands;
        std::shared_ptr<LiveEars> ears;
    };
    std::optional<Heard> heardAt(double time, Id track) {
        for (const auto& each : placed(track)) {
            const auto& asset = each.sound;
            const auto found = sessions.find(asset->liveIdentity);
            if (!each.on(time) || found == sessions.end() || found->second.input == nullptr || found->second.input->state() != soundinput::State::running) { continue; }
            return Heard {found->second.input->bands(), earsOf(asset->liveIdentity)};
        }
        return std::nullopt;
    }
    // Whether there is any on it, coming in or not.
    bool anyOn(Id track) const { return !placed(track).empty(); }
    // When one is there to be heard, where the project is being edited.
    std::vector<std::pair<double, double>> spansOf(Id id) const {
        const auto asset = liveAsset(id);
        for (const auto& each : placed(0)) {
            if (asset != nullptr && each.sound->liveIdentity == asset->liveIdentity) { return each.spans; }
        }
        return {};
    }
    // As the project is now: also on a timer.
    void follow() {
        const auto& project = document.mainProject();
        for (auto each = sessions.begin(); each != sessions.end();) {
            const auto found = std::find_if(project.assets.begin(), project.assets.end(), [&](const auto& asset) { return asset->liveIdentity == each->first; });
            const auto input = found != project.assets.end() ? livesound::decode((*found)->data) : std::nullopt;
            auto& session = each->second;
            if (!input.has_value() || (document.assetUses((*found)->id) == 0 && session.recording == nullptr)) {
                if (session.input != nullptr) { left.push_back(each->first); }
                disconnect(each->first, session);
                each = sessions.erase(each);
                continue;
            }
            // Gone, its recording ends with what it had.
            if (session.recording != nullptr && (session.input == nullptr || session.input->state() == soundinput::State::unplugged || session.device != input->id)) { session.recording->end(CaptureEnding::disconnected); }
            // Another input chosen carries on, if it was on.
            if (session.device != input->id) {
                session.device = input->id;
                session.ran = session.lost = false;
                session.channels = input->channels;
                if (session.input != nullptr) { connect(each->first, session); }
            }
            if (session.channels != input->channels) {
                session.channels = input->channels;
                if (session.input != nullptr) { session.input->choose(session.channels); }
            }
            ++each;
        }
        retry();
        watch();
        welcomeBack();
        const juce::SpinLock::ScopedLockType lock(earsGuard);
        std::erase_if(ears, [](const auto& each) { return each.first.expired(); });
    }

private:
    struct Session {
        juce::String device;
        std::vector<int> channels {};
        std::shared_ptr<LiveSoundInput> input;
        std::shared_ptr<SoundRecording> recording;
        // Whether it has come in since it was turned on, and has stopped since.
        bool ran = false, lost = false;
    };
    Session* sessionOf(Id id) {
        const auto asset = liveAsset(id);
        const auto found = asset != nullptr ? sessions.find(asset->liveIdentity) : sessions.end();
        return found != sessions.end() ? &found->second : nullptr;
    }
    SoundRecording* captureOf(Id id) {
        const auto* session = sessionOf(id);
        return session != nullptr ? session->recording.get() : nullptr;
    }

    // The live sounds on a track, or on all of them, and when each is, as what
    // follows them has it.
    const std::vector<LiveSoundSpans>& placed(Id track) const {
        const std::pair version {document.generation(), document.revision()};
        if (placesOf != version || placesScope != document.scopeGeneration()) {
            places.clear();
            placesOf = version;
            placesScope = document.scopeGeneration();
        }
        const auto found = places.find(track);
        return found != places.end() ? found->second : places.emplace(track, liveSoundsOn(document.project(), track)).first->second;
    }
    std::shared_ptr<const Asset> liveAsset(Id id) const {
        const auto asset = findAsset(document.mainProject().assets, id);
        return asset != nullptr && asset->liveIdentity != nullptr && livesound::isSource(asset->extension) ? asset : nullptr;
    }
    std::shared_ptr<LiveEars> earsOf(const std::shared_ptr<const LiveSourceIdentity>& sound) {
        const juce::SpinLock::ScopedLockType lock(earsGuard);
        for (const auto& [whose, each] : ears) {
            if (whose.lock() == sound) { return each; }
        }
        ears.emplace_back(sound, std::make_shared<LiveEars>());
        return ears.back().second;
    }
    void connect(const std::shared_ptr<const LiveSourceIdentity>& sound, Session& session) {
        disconnect(sound, session);
        // Open already, if another source listens to it.
        std::shared_ptr<LiveSoundDevice> device;
        for (const auto& [other, each] : sessions) {
            if (each.input != nullptr && each.input->device()->id == session.device) { device = each.input->device(); }
        }
        if (device == nullptr) { device = std::make_shared<LiveSoundDevice>(session.device); }
        session.input = std::make_shared<LiveSoundInput>(std::move(device), session.channels);
        session.input->add(earsOf(sound));
    }
    void disconnect(const std::shared_ptr<const LiveSourceIdentity>& sound, Session& session) {
        if (session.input == nullptr) { return; }
        if (session.recording != nullptr) {
            session.input->record(nullptr);
            session.recording->end(CaptureEnding::disconnected);
        }
        session.input->remove(earsOf(sound));
        session.input = nullptr;
    }
    void welcomeBack() {
        auto back = false;
        std::erase_if(left, [&](const auto& identity) {
            const auto& assets = document.mainProject().assets;
            const auto found = std::find_if(assets.begin(), assets.end(), [&](const auto& asset) { return asset->liveIdentity == identity; });
            // Turned on again by hand, there is nothing to say.
            const auto on = sessions.find(identity);
            if (on != sessions.end() && on->second.input != nullptr) { return true; }
            const auto here = found != assets.end() && document.assetUses((*found)->id) > 0;
            back = back || here;
            return here;
        });
        if (back && onReturned) { onReturned(); }
    }
    void watch() {
        for (const auto& [sound, session] : sessions) {
            if (session.input != nullptr) { session.input->hushIfStopped(); }
        }
        std::vector<std::pair<Id, bool>> news;
        for (const auto& asset : document.mainProject().assets) {
            const auto found = asset->liveIdentity != nullptr ? sessions.find(asset->liveIdentity) : sessions.end();
            if (found == sessions.end()) { continue; }
            auto& session = found->second;
            if (session.input == nullptr) {
                session.ran = session.lost = false;
                continue;
            }
            const auto state = session.input->state();
            if (state == soundinput::State::running) {
                session.ran = true;
                if (std::exchange(session.lost, false)) { news.emplace_back(asset->id, false); }
            } else if (session.ran && !session.lost && (state == soundinput::State::unplugged || state == soundinput::State::busy || state == soundinput::State::failed)) {
                session.lost = true;
                news.emplace_back(asset->id, true);
            }
        }
        for (const auto& [id, gone] : news) {
            const auto now = sound(id);
            const auto& tell = gone ? onLost : onBack;
            if (now.has_value() && tell) { tell(id, *now); }
        }
    }
    // One that went away, or that another app had, is tried again: an app, once
    // it plays again.
    void retry() {
        const auto now = juce::Time::getMillisecondCounterHiRes() / 1000;
        if (now - retried < 2) { return; }
        retried = now;
        std::vector<LiveSoundDevice*> tried;
        // Only looked for while one is waited for.
        std::optional<std::vector<soundinput::Device>> playing;
        const auto isThere = [&](const juce::String& id) {
            if (id == soundinput::apps::everything) { return true; }
            const auto app = soundinput::apps::isOne(id);
            if (app && !playing.has_value()) { playing = soundinput::System::current().apps(); }
            const auto& devices = app ? *playing : inputs();
            return std::any_of(devices.begin(), devices.end(), [&](const auto& device) { return device.id == id; });
        };
        for (const auto& [sound, session] : sessions) {
            auto* input = session.input != nullptr ? session.input->device().get() : nullptr;
            if (input == nullptr || std::find(tried.begin(), tried.end(), input) != tried.end()) { continue; }
            const auto state = input->state();
            if (state == soundinput::State::running || state == soundinput::State::starting || state == soundinput::State::asking) { continue; }
            tried.push_back(input);
            if (state != soundinput::State::unplugged || isThere(input->id)) { input->reopen(); }
        }
    }
    void timerCallback() override { follow(); }

    Document& document;
    std::map<std::shared_ptr<const LiveSourceIdentity>, Session> sessions;
    // Those that went off with the last clip of them. Another project's are
    // other sources.
    std::vector<std::shared_ptr<const LiveSourceIdentity>> left;
    // Where they are, worked out once for each version of the project.
    mutable std::map<Id, std::vector<LiveSoundSpans>> places;
    mutable std::pair<std::uint64_t, std::uint64_t> placesOf {0, 0};
    mutable std::uint64_t placesScope = 0;
    juce::SpinLock earsGuard;
    std::vector<std::pair<std::weak_ptr<const LiveSourceIdentity>, std::shared_ptr<LiveEars>>> ears;
    std::vector<soundinput::Device> known;
    double listed = -10, retried = 0;
};
}
