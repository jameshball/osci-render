#pragma once

#include "../model/CompositionGraph.h"
#include "../model/Document.h"
#include "../model/LuaClipBake.h"
#include "../model/PropertySchema.h"
#include "LuaBaker.h"
#include "BakedSourceArchive.h"
#include "../render/HeardSoundtrack.h"
#include "../render/PreparedDrivers.h"
#include "../../../modules/osci_file_import/third_party/chinese_postman/ParallelWork.h"
#include <functional>
#include <map>

namespace motion {
// Message-thread owner of background slider bakes. A Lua clip with slider
// properties gets its own frames: the script runs off the audio thread with
// the clip's slider curves (keys, routes and links) sampled per frame,
// over the clip's content. Results install as a cache (no undo step); stale
// results are discarded. Playback and export only ever read baked frames.
class LuaSliderBakes : private juce::Timer {
public:

    explicit LuaSliderBakes(Document& owner) : document(owner) {}
    ~LuaSliderBakes() override {
        stopTimer();
        for (auto& [id, job] : jobs) { job->cancelled.store(true); }
        workers.removeAllJobs(true, 2000);
    }
    // Coalesces bursts of change messages (drags, previews) into one scan.
    void requestUpdate() { startTimer(150); }
    // What it is baking, that the last of them is baked, and why one can't be.
    std::function<void(const juce::String&)> onBaking, onBaked, onFailed;
    // Called when the last bake ends, however it ended (baked, failed,
    // cancelled or no longer wanted).
    std::function<void()> onIdle;

    struct Plan : LuaSliderPlan {
        Plan() = default;
        Plan(LuaSliderPlan plan) : LuaSliderPlan(std::move(plan)) {}
        // Drives sliders that follow the music. It has the song to listen to
        // first, so it runs with the bake; the rest are driven already.
        std::function<void(PropertyMap&, const std::atomic<bool>*)> followMusic;
    };
    // The music of the project a clip is drawn in: all that plays, or one track
    // by itself, each prepared once however many clips follow it.
    class Music {
    public:
        explicit Music(const Project& project) : project(project) {}
        std::shared_ptr<const PreparedSoundtrack> of(Id track) {
            auto& sound = sounds[track];
            if (sound == nullptr) { sound = std::make_shared<const PreparedSoundtrack>(project, nullptr, track); }
            return sound;
        }
        const Project& project;

    private:
        std::map<Id, std::shared_ptr<const PreparedSoundtrack>> sounds;
    };
    // A plan's frames, baked on this thread; null (and why) if they can't be.
    // Past `mostSaved` bytes compressed they are too big to keep in the
    // project: drawn all the same, and baked again when it's opened. At 0 they
    // aren't compressed at all, which takes longer than most scripts do.
    static std::shared_ptr<LuaClipBake> bakeNow(const Plan& plan, const std::atomic<bool>* cancel, juce::String& error, std::size_t mostSaved = BakedSourceArchive::maximumCompressedBytes) {
        auto sliders = plan.sliders;
        if (plan.followMusic) {
            plan.followMusic(sliders, cancel);
            // What they were made from isn't known until it's heard again, so
            // they are baked again when the project is opened.
            mostSaved = 0;
        }
        auto frames = LuaBaker::bake(plan.name, plan.script, plan.settings, cancel, nullptr, [&sliders](double seconds, double* values) {
            for (const auto& spec : luaSliderSpecs) {
                const auto found = sliders.find(std::string(spec.id));
                const auto index = static_cast<std::size_t>(spec.id.back() - 'a');
                values[index] = found == sliders.end() ? 0.0 : std::clamp(found->second.evaluate(seconds), 0.0, 1.0);
            }
        });
        if (!frames) {
            error = juce::String(frames.error);
            return nullptr;
        }
        auto bake = std::make_shared<LuaClipBake>();
        bake->key = plan.key;
        bake->source = std::make_shared<const PreparedSource>(frames.source);
        if (mostSaved > 0) { bake->archive = std::move(BakedSourceArchive::encode(*frames.source, {}, mostSaved).data); }
        return bake;
    }
    static juce::String couldNot(const Plan& plan, const juce::String& error) { return "Couldn't prepare the sliders of " + plan.name + ": " + error; }
    // How many scripts run at once: each is a program of its own, and its
    // frames can take a few hundred MB.
    static int atOnce() { return std::clamp(juce::SystemStats::getNumPhysicalCpus() - 2, 1, 4); }
    // Every Lua clip's slider frames baked now, in a project drawn where
    // nothing bakes in the background (the command line), and only drawn: they
    // aren't kept to be saved.
    static juce::Result bakeAll(Project& project, const std::atomic<bool>* cancel) {
        juce::Result result = juce::Result::ok();
        // As it was to begin with: baking changes the clips, not what they hear.
        const auto heard = project;
        Music music(heard);
        const auto bakeIn = [&](Composition& composition) {
            struct Wanted {
                Plan plan;
                bool audible;
                juce::String error;
                std::shared_ptr<const LuaClipBake> bake;
            };
            std::vector<Wanted> wanted;
            for (const auto& track : composition.tracks) {
                for (const auto& clip : track.clips) {
                    const auto asset = clip.composition == 0 ? findAsset(project.assets, clip.asset) : nullptr;
                    auto plan = asset != nullptr ? planFor(*asset, clip, composition, &music) : std::nullopt;
                    if (!plan.has_value() || (clip.luaBake != nullptr && clip.luaBake->key == plan->key)) { continue; }
                    wanted.push_back({std::move(*plan), trackIsAudible(composition, track), {}, nullptr});
                }
            }
            ParallelWork(atOnce()).forEach(wanted.size(), [&](std::size_t index) { wanted[index].bake = bakeNow(wanted[index].plan, cancel, wanted[index].error, 0); });
            std::map<Id, std::shared_ptr<const LuaClipBake>> made;
            for (auto& each : wanted) {
                if (each.bake != nullptr) {
                    made[each.plan.clip] = std::move(each.bake);
                } else if (each.audible) {
                    result = juce::Result::fail(couldNot(each.plan, each.error));
                }
            }
            const auto bakes = [&made](const Track& track) { return std::any_of(track.clips.begin(), track.clips.end(), [&made](const Clip& clip) { return made.contains(clip.id); }); };
            composition.tracks.changeEach(bakes, [&made](Track& track) {
                for (auto& clip : track.clips) {
                    const auto found = made.find(clip.id);
                    if (found != made.end()) { clip.luaBake = found->second; }
                }
            });
        };
        bakeIn(project);
        for (auto& definition : project.definitions) {
            auto copy = std::make_shared<CompositionDefinition>(*definition);
            bakeIn(*copy);
            definition = std::move(copy);
        }
        return result;
    }
    // The plan with its driven sliders' routes and links attached, so they
    // reach the script like any other property. Without `music`, what follows
    // it gives nothing.
    static std::optional<Plan> planFor(const Asset& asset, const Clip& clip, const Composition& composition, Music* music = nullptr) {
        auto made = luaSliderPlan(asset, clip, composition);
        if (!made.has_value()) { return std::nullopt; }
        Plan plan(std::move(*made));
        const auto drive = [driven = plan.driven, id = plan.clip](PropertyMap& sliders, const Composition& scope, const ClipTiming& clock, PreparedDrivers::Loudness loudness) {
            PreparedDrivers drivers(std::move(loudness));
            for (const auto& name : driven) { drivers.drive(sliders[name], scope, clock, id, name, findPropertySpec(luaSliderSpecs, name)); }
        };
        if (plan.music.empty() || music == nullptr) {
            drive(plan.sliders, composition, ClipTiming {}, nullptr);
            return plan;
        }
        // The song plays in the project's time: inside another composition,
        // that is where it's first placed.
        const auto clock = scopeClockOf(music->project, clip.id);
        const auto duration = music->project.duration;
        std::map<Id, std::shared_ptr<const PreparedSoundtrack>> sounds;
        for (const auto& shape : plan.music) { sounds[shape.track] = music->of(shape.track); }
        Digest digest;
        digest.add(duration, clock.start, clock.end(), clock.offset, clock.rate);
        for (const auto& [track, sound] : sounds) { digest.add(sound->fingerprint()); }
        plan.key += ":" + std::to_string(digest.value());
        plan.followMusic = [drive, clock, duration, sounds, scope = std::make_shared<const Composition>(composition)](PropertyMap& sliders, const std::atomic<bool>* cancel) {
            drive(sliders, *scope, clock, [&](const Modulation& shape) -> std::shared_ptr<const SoundtrackEnvelope> {
                const auto& sound = *sounds.at(shape.track);
                SoundtrackEnvelopes heard;
                if (shape.follows == MusicFollows::loudness) {
                    heard[static_cast<std::size_t>(shape.band)] = Heard::all().loudness(sound, duration, shape.band, cancel);
                } else {
                    heard.spectrum = Heard::all().spectrum(sound, duration, cancel);
                }
                return musicEnvelope(heard, shape);
            });
        };
        return plan;
    }

    // Starts bakes for clips whose frames are missing or stale, and clears
    // bakes from clips that no longer have sliders.
    void update() {
        std::map<Id, Plan> wanted;
        std::vector<Id> clear;
        forEachPlan([&](const Clip& clip, std::optional<Plan> plan) {
            if (!plan.has_value()) {
                if (clip.luaBake != nullptr) { clear.push_back(clip.id); }
            } else if (clip.luaBake == nullptr || clip.luaBake->key != plan->key) {
                wanted.emplace(clip.id, std::move(*plan));
            }
        });
        for (const auto id : clear) { document.setLuaBake(id, nullptr); }
        // A failure is remembered only while its clip still wants a bake.
        std::erase_if(failures, [&](const auto& failed) { return !wanted.contains(failed.first); });
        // Jobs whose clip no longer wants them (deleted, sliders removed)
        // stop, so they do not hold up the rest.
        for (auto& [id, job] : jobs) {
            if (!wanted.contains(id)) { job->cancelled.store(true); }
        }
        for (auto& [id, plan] : wanted) {
            const auto failed = failures.find(id);
            if (failed != failures.end() && failed->second.key == plan.key) { continue; }
            const auto running = jobs.find(id);
            if (running != jobs.end()) {
                if (running->second->plan.key == plan.key && !running->second->cancelled.load()) { continue; }
                running->second->cancelled.store(true);
            }
            start(std::move(plan));
        }
    }
    bool busy() const { return !jobs.empty(); }
    // Why a clip that would be drawn has no frames for its sliders as they
    // are, or nothing: drawn anyway, they would all be at 0.
    juce::String failure() const {
        juce::String found;
        forEachComposition(document.mainProject(), [&](const Composition& composition) {
            for (const auto& track : composition.tracks) {
                if (found.isNotEmpty() || !trackIsAudible(composition, track)) { continue; }
                for (const auto& clip : track.clips) {
                    const auto failed = failures.find(clip.id);
                    if (failed != failures.end()) {
                        found = failed->second.reason;
                        break;
                    }
                }
            }
        });
        return found;
    }

private:
    // Project seconds to those of the composition a clip is in.
    static ClipTiming scopeClockOf(const Project& project, Id clip) {
        for (const auto& track : project.tracks) {
            if (std::any_of(track.clips.begin(), track.clips.end(), [clip](const Clip& item) { return item.id == clip; })) { return ClipTiming(0, project.duration); }
        }
        std::optional<ClipTiming> found;
        expandComposition(project, [&](const auto&, const std::vector<CompositionStage>& stages) {
            if (!found.has_value() && stages.back().clip->id == clip) { found = stages.back().scopeClock; }
        });
        return found.value_or(ClipTiming(0, project.duration));
    }
    struct Job {
        Plan plan;
        std::atomic<bool> cancelled {false};
    };
    void start(Plan plan) {
        auto job = std::make_shared<Job>();
        job->plan = std::move(plan);
        const auto id = job->plan.clip;
        jobs[id] = job;
        if (onBaking) { onBaking("Baking Lua sliders for " + job->plan.name + " (" + juce::String(static_cast<int>(job->plan.settings.frameCount())) + " frames)..."); }
        workers.addJob([this, job, alive = std::weak_ptr<int>(alive)] {
            juce::String error;
            const auto bake = bakeNow(job->plan, &job->cancelled, error);
            juce::MessageManager::callAsync([this, job, alive, bake, error] {
                if (alive.expired()) { return; }
                const auto current = jobs.find(job->plan.clip);
                if (current == jobs.end() || current->second != job) { return; }
                jobs.erase(current);
                const juce::ScopeGuard idle {[this] { if (jobs.empty() && onIdle) { onIdle(); } }};
                if (job->cancelled.load()) { return; }
                if (bake == nullptr) {
                    // Remembered, so a broken script is not re-run on every edit.
                    auto& failed = failures[job->plan.clip];
                    failed = {job->plan.key, couldNot(job->plan, error)};
                    if (onFailed) { onFailed(failed.reason); }
                    return;
                }
                failures.erase(job->plan.clip);
                if (!stillWanted(*job)) { update(); return; }
                document.setLuaBake(job->plan.clip, bake);
                if (onBaked && jobs.empty() && failures.empty()) { onBaked("Lua sliders baked."); }
            });
        });
    }
    // Calls visit(clip, plan) for every clip; the plan is empty for a clip
    // without Lua sliders.
    template <typename Visit>
    void forEachPlan(Visit&& visit) const {
        const auto& project = document.mainProject();
        Music music(project);
        forEachComposition(project, [&](const Composition& composition) {
            for (const auto& track : composition.tracks) {
                for (const auto& clip : track.clips) {
                    const auto asset = clip.composition == 0 ? findAsset(project.assets, clip.asset) : nullptr;
                    visit(clip, asset != nullptr ? planFor(*asset, clip, composition, &music) : std::nullopt);
                }
            }
        });
    }
    bool stillWanted(const Job& job) const {
        bool wanted = false;
        forEachPlan([&](const Clip& clip, const std::optional<Plan>& plan) {
            if (clip.id == job.plan.clip) { wanted = plan.has_value() && plan->key == job.plan.key; }
        });
        return wanted;
    }

    void timerCallback() override {
        stopTimer();
        update();
    }

    Document& document;
    struct Failure {
        std::string key;
        juce::String reason;
    };
    std::map<Id, Failure> failures;
    juce::ThreadPool workers {juce::ThreadPool::Options().withNumberOfThreads(atOnce()).withThreadName("osci-motion Lua sliders")};
    std::map<Id, std::shared_ptr<Job>> jobs;
    std::shared_ptr<int> alive = std::make_shared<int>(0);
};
}
