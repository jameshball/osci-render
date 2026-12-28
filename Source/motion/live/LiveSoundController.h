#pragma once

#include "LiveListener.h"
#include "SoundInput.h"
#include "SoundSource.h"
#include "../model/Document.h"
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
        const juce::SpinLock::ScopedLockType lock(guard);
        for (const auto& each : followers) {
            if (each->shape == wanted) { return each->levels; }
        }
        // Its filters take a moment to make, but this is asked rarely: once
        // for each new shape of modulator.
        followers.push_back(std::make_shared<LiveListener::Follower>(shape));
        return followers.back()->levels;
    }
    std::shared_ptr<const LiveHeights> heights(double fall) {
        const juce::SpinLock::ScopedLockType lock(guard);
        for (const auto& each : standing) {
            if (each->fall == fall) { return each; }
        }
        standing.push_back(std::make_shared<LiveHeights>(fall));
        standingSince.push_back(0);
        return standing.back();
    }
    // The listening thread: those anyone still holds. One nobody has held for
    // a few seconds is let go of, not at once: a picture is prepared again
    // with every edit.
    void hear(Followers& into, Standing& heights, double now) {
        Followers gone;
        Standing fallen;
        const juce::SpinLock::ScopedLockType lock(guard);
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
    }

private:
    juce::SpinLock guard;
    Followers followers;
    Standing standing;
    // When someone last had each.
    std::vector<double> standingSince;
};

// One input, open while any live sound that listens to it is on. The input's
// thread only leaves its samples here; a thread of its own works out what they
// give, a few thousandths of a second behind.
class LiveSoundInput final : private juce::Thread {
public:
    explicit LiveSoundInput(juce::String device) : juce::Thread("osci-motion live sound"), id(std::move(device)) {
        reopen();
        startThread(juce::Thread::Priority::high);
    }
    ~LiveSoundInput() override {
        stream = nullptr;
        stopThread(2000);
        for (const auto& each : listening) { each->hush(); }
    }

    const juce::String& device() const { return id; }
    soundinput::State state() const {
        const auto now = stream != nullptr ? stream->state() : soundinput::State::failed;
        return now == soundinput::State::starting && retrying.has_value() ? *retrying : now;
    }
    void reopen() {
        if (stream != nullptr) { retrying = state(); }
        stream = nullptr;
        stream = soundinput::System::current().open(id, [this](const float* const* channels, int count, int frames, double rate) { receive(channels, count, frames, rate); });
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
    // How loud it has been, at its loudest, since this was last asked: 1 is
    // as loud as it can be.
    float loudest() { return peak.exchange(0); }
    // The last few seconds of it.
    const std::shared_ptr<LiveBands>& bands() const { return heard; }

private:
    static constexpr int room = 1 << 16;

    // The input's thread.
    void receive(const float* const* channels, int count, int frames, double rate) {
        sampleRate.store(rate, std::memory_order_relaxed);
        const auto space = queue.write(std::min(frames, queue.getFreeSpace()));
        auto most = 0.0f;
        const auto fill = [&](int start, int size, int from) {
            for (int index = 0; index < size; ++index) {
                auto sum = 0.0f;
                auto heard = 0;
                for (int channel = 0; channel < count; ++channel) {
                    if (channels[channel] == nullptr) { continue; }
                    sum += channels[channel][from + index];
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
    }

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
                        for (const auto& each : listening) { each->hear(followers, standing, now); }
                    }
                    listener.take(step.data(), followers, juce::Time::getMillisecondCounterHiRes() / 1000, standing);
                    heard->add(listener.heard());
                }
                position -= 1;
                before = value;
            }
        }
    }

    const juce::String id;
    std::vector<float> samples = std::vector<float>(room);
    juce::AbstractFifo queue {room};
    std::atomic<double> sampleRate {48000};
    std::atomic<float> peak {0};
    LiveListener listener;
    const std::shared_ptr<LiveBands> heard = std::make_shared<LiveBands>();
    juce::CriticalSection stepping;
    juce::SpinLock guard;
    std::vector<std::shared_ptr<LiveEars>> listening;
    std::unique_ptr<soundinput::Stream> stream;
    std::optional<soundinput::State> retrying;
};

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
        bool on = false, connected = false;
        soundinput::State state = soundinput::State::starting;
    };
    std::optional<Sound> sound(Id id) {
        const auto asset = liveAsset(id);
        const auto input = asset != nullptr ? livesound::decode(asset->data) : std::nullopt;
        if (!input.has_value()) { return std::nullopt; }
        const auto& devices = inputs();
        Sound result {input->name, false, std::any_of(devices.begin(), devices.end(), [&](const auto& device) { return device.id == input->id; })};
        const auto found = sessions.find(asset->liveIdentity);
        if (found != sessions.end() && found->second.input != nullptr) {
            result.on = true;
            result.state = found->second.input->state();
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
    void turn(Id id, bool on) {
        const auto asset = liveAsset(id);
        const auto input = asset != nullptr ? livesound::decode(asset->data) : std::nullopt;
        if (!input.has_value()) { return; }
        auto& session = sessions[asset->liveIdentity];
        session.device = input->id;
        if (on) { connect(asset->liveIdentity, session); } else { disconnect(asset->liveIdentity, session); }
    }
    // For the library: only where it says more than that it is one.
    juce::String statusText(Id id) {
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
        for (const auto& [asset, on] : placed(track)) {
            const auto found = sessions.find(asset->liveIdentity);
            if (!on(time) || found == sessions.end() || found->second.input == nullptr || found->second.input->state() != soundinput::State::running) { continue; }
            return Heard {found->second.input->bands(), earsOf(asset->liveIdentity)};
        }
        return std::nullopt;
    }
    // Whether there is any on it, coming in or not.
    bool anyOn(Id track) const { return !placed(track).empty(); }
    // As the project is now: also on a timer.
    void follow() {
        const auto& project = document.mainProject();
        for (auto each = sessions.begin(); each != sessions.end();) {
            const auto found = std::find_if(project.assets.begin(), project.assets.end(), [&](const auto& asset) { return asset->liveIdentity == each->first; });
            const auto input = found != project.assets.end() ? livesound::decode((*found)->data) : std::nullopt;
            auto& session = each->second;
            if (!input.has_value() || document.assetUses((*found)->id) == 0) {
                disconnect(each->first, session);
                each = sessions.erase(each);
                continue;
            }
            // Another input chosen carries on, if it was on.
            if (session.device != input->id) {
                session.device = input->id;
                if (session.input != nullptr) { connect(each->first, session); }
            }
            ++each;
        }
        retry();
        const juce::SpinLock::ScopedLockType lock(earsGuard);
        std::erase_if(ears, [](const auto& each) { return each.first.expired(); });
    }

private:
    struct Session {
        juce::String device;
        std::shared_ptr<LiveSoundInput> input;
    };

    // The live sounds on a track, or on all of them, and when each is.
    std::vector<std::pair<std::shared_ptr<const Asset>, std::function<bool(double)>>> placed(Id track) const {
        std::vector<std::pair<std::shared_ptr<const Asset>, std::function<bool(double)>>> result;
        const auto& project = document.mainProject();
        for (const auto& each : project.tracks) {
            if (each.kind != TrackKind::audio || (track != 0 && each.id != track)) { continue; }
            for (const auto& clip : each.clips) {
                const auto asset = liveAsset(clip.asset);
                if (asset == nullptr) { continue; }
                const auto timing = clip.timing(project.tempo());
                result.emplace_back(asset, [from = timing.start, to = timing.end()](double time) { return time >= from && time < to; });
            }
        }
        return result;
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
        for (const auto& [other, each] : sessions) {
            if (each.input != nullptr && each.input->device() == session.device) { session.input = each.input; }
        }
        if (session.input == nullptr) { session.input = std::make_shared<LiveSoundInput>(session.device); }
        session.input->add(earsOf(sound));
    }
    void disconnect(const std::shared_ptr<const LiveSourceIdentity>& sound, Session& session) {
        if (session.input == nullptr) { return; }
        session.input->remove(earsOf(sound));
        session.input = nullptr;
    }
    // One that went away, or that another app had, is tried again.
    void retry() {
        const auto now = juce::Time::getMillisecondCounterHiRes() / 1000;
        if (now - retried < 2) { return; }
        retried = now;
        std::vector<LiveSoundInput*> tried;
        for (const auto& [sound, session] : sessions) {
            auto* input = session.input.get();
            if (input == nullptr || std::find(tried.begin(), tried.end(), input) != tried.end()) { continue; }
            const auto state = input->state();
            if (state == soundinput::State::running || state == soundinput::State::starting || state == soundinput::State::asking) { continue; }
            tried.push_back(input);
            const auto& devices = inputs();
            if (state != soundinput::State::unplugged || std::any_of(devices.begin(), devices.end(), [&](const auto& device) { return device.id == input->device(); })) { input->reopen(); }
        }
    }
    void timerCallback() override { follow(); }

    Document& document;
    std::map<std::shared_ptr<const LiveSourceIdentity>, Session> sessions;
    juce::SpinLock earsGuard;
    std::vector<std::pair<std::weak_ptr<const LiveSourceIdentity>, std::shared_ptr<LiveEars>>> ears;
    std::vector<soundinput::Device> known;
    double listed = -10, retried = 0;
};
}
