#include <JuceHeader.h>
#include "../Source/motion/live/LiveSoundController.h"
#include "../Source/motion/live/SoundSource.h"
#include "../Source/motion/render/BeamRenderer.h"
#include "motion/TestProjects.h"

// Music that is coming in now: its hits as they happen, and what a modulator
// gives from it.
class MotionLiveSoundTest : public juce::UnitTest {
public:
    MotionLiveSoundTest() : juce::UnitTest("Motion live sound", "Motion") {}

    void runTest() override {
        namespace sound = motion::sound;
        using motion::LiveListener, motion::Modulation, motion::ModulationBand, motion::MusicFollows;
        using Followers = std::vector<std::shared_ptr<LiveListener::Follower>>;
        const auto shaped = [](MusicFollows follows, ModulationBand band = ModulationBand::all) {
            Modulation shape;
            shape.waveform = motion::ModulationWaveform::soundtrack;
            shape.follows = follows;
            shape.band = band;
            return shape;
        };
        // Everything a follower gave, a step at a time.
        const auto given = [](const std::vector<float>& mono, const Modulation& shape) {
            LiveListener listener;
            const Followers followers {std::make_shared<LiveListener::Follower>(shape)};
            std::vector<double> values;
            for (std::size_t from = 0; from + sound::hop <= mono.size(); from += sound::hop) {
                listener.take(mono.data() + from, followers);
                values.push_back(followers[0]->levels->ago(0));
            }
            return values;
        };
        const auto drums = [](double seconds) {
            juce::Random random(3);
            std::vector<float> mono(static_cast<std::size_t>(seconds * sound::analysisRate));
            for (auto& value : mono) { value = .002f * (random.nextFloat() * 2 - 1); }
            for (auto at = 1.0; at < seconds - .5; at += .5) { motion::test::addKick(mono, at); }
            return mono;
        };

        beginTest("Each drum is found within a few hundredths of a second of it, once");
        {
            const auto mono = drums(12);
            sound::LiveSpectrum spectrum;
            sound::LiveRises rises(motion::soundRange(ModulationBand::bass));
            sound::LiveHits hits(50);
            std::vector<double> found, strengths;
            for (std::size_t from = 0; from + sound::hop <= mono.size(); from += sound::hop) {
                spectrum.take(mono.data() + from);
                const auto hit = hits.take(rises.listen(spectrum));
                if (!hit.has_value()) { continue; }
                if (!hit->more) {
                    found.push_back(static_cast<double>(from + sound::hop) / sound::analysisRate);
                    strengths.push_back(hit->strength);
                } else {
                    strengths.back() = hit->strength;
                }
            }
            expectEquals(static_cast<int>(found.size()), 21);
            for (std::size_t index = 0; index < found.size(); ++index) {
                const auto late = found[index] - (1 + .5 * static_cast<double>(index));
                expect(late > 0 && late < .03, juce::String(late));
                // All the same drum, so all as strong.
                expect(strengths[index] > .9, juce::String(strengths[index]));
            }
        }

        beginTest("Silence, a room's hiss and a held note hit nothing");
        {
            juce::Random random(5);
            std::vector<float> quiet(static_cast<std::size_t>(12 * sound::analysisRate)), hiss = quiet, held = quiet;
            for (auto& value : hiss) { value = .001f * (random.nextFloat() * 2 - 1); }
            for (std::size_t index = 0; index < held.size(); ++index) { held[index] = .3f * static_cast<float>(std::sin(2 * std::numbers::pi * 220 * static_cast<double>(index) / sound::analysisRate)); }
            for (const auto& [mono, most] : {std::pair(quiet, 0), {hiss, 0}, {held, 1}}) {
                for (const auto band : {ModulationBand::all, ModulationBand::bass, ModulationBand::highs}) { expect(given(mono, shaped(MusicFollows::steps, band)).back() <= most); }
            }
        }

        beginTest("It jumps and falls, holds, counts and follows loudness, in the shape it's given");
        {
            const auto mono = drums(6);
            const auto at = [](const std::vector<double>& values, double time) { return values[static_cast<std::size_t>(time * sound::rate)]; };
            auto hits = shaped(MusicFollows::hits, ModulationBand::bass);
            hits.fall = .2;
            const auto falling = given(mono, hits);
            expect(at(falling, 4.98) == 0 && at(falling, 5.05) > .5 && at(falling, 5.4) == 0);
            hits.hold = .2;
            hits.even = true;
            const auto holding = given(mono, hits);
            expect(at(holding, 5.05) == 1 && at(holding, 5.19) == 1 && at(holding, 5.45) == 0);
            // A rise would have to start before it: left out, and not in what is asked for.
            auto rising = hits;
            rising.rise = .3;
            expect(LiveListener::heardAs(rising) == LiveListener::heardAs(hits) && given(mono, rising) == holding);
            auto steps = shaped(MusicFollows::steps, ModulationBand::bass);
            steps.settle = 0;
            const auto counted = given(mono, steps);
            expectEquals(counted.back(), 9.0);
            for (const auto value : counted) { expect(value == std::floor(value)); }
            const auto loud = given(mono, shaped(MusicFollows::loudness));
            expect(*std::max_element(loud.begin() + 480, loud.end()) > .95 && at(loud, 4.98) < .3);
            for (const auto value : loud) { expect(value >= 0 && value <= 1); }
        }

        beginTest("Changing its shape changes only that: what was heard before is still there, and it goes on finding the same hits");
        {
            const auto mono = drums(12);
            const auto changed = static_cast<std::size_t>(8.1 * sound::rate);
            auto first = shaped(MusicFollows::hits, ModulationBand::bass);
            first.fall = .1;
            std::vector<Modulation> others(6, first);
            others[0].even = true;
            others[1].hold = .2;
            others[2].fall = .3;
            others[3].sensitivity = 70;
            others[4].band = ModulationBand::all;
            others[5].follows = MusicFollows::loudness;
            for (const auto& shape : others) {
                motion::LiveEars ears;
                LiveListener listener;
                const auto always = std::make_shared<LiveListener::Follower>(shape);
                auto levels = ears.levels(first);
                auto clock = 100.0;
                for (std::size_t step = 0; (step + 1) * sound::hop <= mono.size(); ++step) {
                    clock += 1 / sound::rate;
                    if (step == changed) {
                        levels = ears.levels(shape);
                        // At once: it isn't blank for a moment, nor for the seconds before.
                        for (const auto ago : {0.0, .05, .5, 1.3, 4.0, 7.0}) { expectWithinAbsoluteError(levels->ago(ago), always->levels->ago(ago), 1.0e-6, juce::String(ago)); }
                        expectEquals(levels->reached(), always->levels->reached());
                    }
                    Followers followers {always};
                    motion::LiveEars::Standing standing;
                    ears.hear(followers, standing, clock, listener.all());
                    listener.take(mono.data() + step * sound::hop, followers, clock, standing);
                    if (step > changed) { expectWithinAbsoluteError(levels->ago(0), always->levels->ago(0), 1.0e-6); }
                }
                std::vector<std::uint64_t> hits, all;
                levels->eachHit(105, 200, [&](std::uint64_t step, double) { hits.push_back(step); });
                always->levels->eachHit(105, 200, [&](std::uint64_t step, double) { all.push_back(step); });
                expect(hits == all && (shape.follows == MusicFollows::loudness || hits.size() > 8), "each hit is still the same one");
            }
            // Steps go on from where they had got to, however many more there now are.
            motion::LiveEars ears;
            LiveListener listener;
            auto steps = shaped(MusicFollows::steps, ModulationBand::bass);
            auto levels = ears.levels(steps);
            for (std::size_t step = 0; step < changed; ++step) {
                Followers followers;
                motion::LiveEars::Standing standing;
                ears.hear(followers, standing, static_cast<double>(step) / sound::rate, listener.all());
                listener.take(mono.data() + step * sound::hop, followers, static_cast<double>(step) / sound::rate, standing);
            }
            const auto before = levels->ago(0);
            steps.settle = .4;
            steps.sensitivity = 80;
            expect(before > 10 && std::abs(ears.levels(steps)->ago(0) - before) < 1);
            // Turned off, it gives nothing, and nothing from before that comes back.
            ears.hush();
            steps.follows = MusicFollows::hits;
            expect(!ears.levels(steps)->heard());
        }

        beginTest("What it was a moment ago is kept, between its steps too, and no further back than it knows");
        {
            motion::LiveLevels levels;
            expectEquals(levels.ago(0), 0.0);
            for (int step = 0; step < 10000; ++step) { levels.add(step); }
            expectEquals(levels.ago(0), 9999.0);
            expectWithinAbsoluteError(levels.ago(10.5 / sound::rate), 9988.5, 1.0e-6);
            expect(levels.ago(1000) > 9999 - 4096 && std::isfinite(levels.ago(-5)) && levels.ago(-5) == 9999);
            // Nothing to anyone who isn't drawing it as it comes in.
            expectEquals(levels.at(20), 0.0);
            motion::liveMoment() = {20, 1, levels.latest()};
            expectWithinAbsoluteError(levels.at(20 - 48 / sound::rate), 9951.0, 1.0e-6);
            expectEquals(levels.at(25), 9999.0);
            motion::liveMoment() = {};
        }

        beginTest("A source of it opens as it was, and its clip is a silent one on a sound track");
        {
            juce::UndoManager undo;
            motion::Document document {undo};
            motion::Id id = 0;
            const motion::livesound::Input microphone {"Desk \"mic\" & co", "CoreAudio|desk"};
            expect(document.addLiveSound(motion::livesound::encode(microphone), microphone.name, id).wasOk());
            expect(!document.addLiveSound({}, "Nothing", id).wasOk());
            const auto placed = [&](const motion::Document& from) { return motion::findAsset(from.project().assets, id); };
            const auto asset = placed(document);
            expect(asset != nullptr && asset->liveIdentity != nullptr && asset->audio != nullptr && !motion::Document::hasOwnLength(*asset));
            const auto clip = motion::Document::makeClip(900, *asset, 2, 7);
            expectEquals(clip.duration, 5.0);
            document.edit("Place", [&](motion::Project& project) {
                motion::Track track;
                track.id = 901;
                track.kind = motion::TrackKind::audio;
                track.clips.push_back(clip);
                project.tracks.push_back(track);
            });
            expectEquals(document.liveSourcesInUse().size(), std::size_t {1});
            juce::UndoManager openedUndo;
            motion::Document opened {openedUndo};
            expect(opened.load(document.save()).wasOk());
            const auto again = placed(opened);
            expect(again != nullptr && again->audio != nullptr && motion::livesound::decode(again->data) == microphone);
            expect(opened.setLiveSoundInput(id, motion::livesound::encode({"Other", "CoreAudio|other"})).wasOk());
            expect(motion::livesound::decode(placed(opened)->data)->name == "Other");
        }

        beginTest("Which of a sound card's inputs it listens to is kept, and said as outputs are");
        {
            using namespace motion::livesound;
            const auto back = [](std::vector<int> channels) { return decode(encode({"Card", "card", std::move(channels)}))->channels; };
            expect(back({}).empty() && back({2}) == std::vector<int> {2} && back({3, 2, 3}) == std::vector<int>({2, 3}));
            expect(listenedTo({}, 1) == std::vector<int> {0} && listenedTo({}, 16) == std::vector<int>({0, 1}));
            expect(listenedTo({2, 3}, 16) == std::vector<int>({2, 3}) && listenedTo({8}, 2) == std::vector<int>({0, 1}), "one with fewer than before gives its first two");
            expectEquals(said({2}), juce::String("3"));
            expectEquals(said({2, 3}), juce::String::fromUTF8("3\xe2\x80\x93" "4"));
            expectEquals(said({0, 2, 4}), juce::String("1, 3, 5"));
        }

        beginTest("An input is only on because someone turned it on, and gives nothing once it is off or nothing uses it");
        {
            // Two inputs whose sound is whatever the test plays into them.
            struct Pretend final : motion::soundinput::System {
                struct Line final : motion::soundinput::Stream {
                    Line(Pretend& owner, motion::soundinput::Receive receive) : owner(owner), receive(std::move(receive)) { owner.line = this; ++owner.opened; }
                    ~Line() override { if (owner.line == this) { owner.line = nullptr; } }
                    motion::soundinput::State state() const override { return owner.now; }
                    Pretend& owner;
                    motion::soundinput::Receive receive;
                };
                std::vector<motion::soundinput::Device> devices() override { return {{"Desk", "desk"}, {"Side", "side"}}; }
                std::unique_ptr<motion::soundinput::Stream> open(const juce::String& id, motion::soundinput::Receive receive) override {
                    last = id;
                    return std::make_unique<Line>(*this, std::move(receive));
                }
                // Drums at 48 kHz, in stereo.
                void play(const std::vector<float>& mono) {
                    std::vector<float> doubled;
                    for (std::size_t index = 0; index + 1 < mono.size(); ++index) { doubled.insert(doubled.end(), {mono[index], (mono[index] + mono[index + 1]) / 2}); }
                    for (std::size_t from = 0; from + 512 <= doubled.size(); from += 512) {
                        const std::array<const float*, 2> channels {doubled.data() + from, doubled.data() + from};
                        if (from == 0) { playedAfter = juce::Time::getMillisecondCounterHiRes(); }
                        line->receive(channels.data(), 2, 512, 48000);
                        if (from == 0) { playedBefore = juce::Time::getMillisecondCounterHiRes(); }
                        // Twice as fast as it would come, which a checked build keeps up with.
                        juce::Thread::sleep(5);
                    }
                    juce::Thread::sleep(100);
                }
                Line* line = nullptr;
                motion::soundinput::State now = motion::soundinput::State::running;
                int opened = 0;
                // The first of it was taken between these.
                double playedAfter = 0, playedBefore = 0;
                juce::String last;
            };
            auto own = std::make_unique<Pretend>();
            auto& pretend = *own;
            motion::soundinput::System::replacement() = std::move(own);
            juce::UndoManager undo;
            motion::Document document {undo};
            motion::Id id = 0;
            expect(document.addLiveSound(motion::livesound::encode({"Desk", "desk"}), "Live sound", id).wasOk());
            const auto clipped = [&](bool there) {
                document.edit("Clip", [&](motion::Project& project) {
                    project.tracks.clear();
                    if (there) { project.tracks.push_back(motion::test::trackOf(901, 902, *motion::findAsset(project.assets, id), 5)); }
                });
            };
            clipped(true);
            {
                motion::LiveSoundController sounds(document);
                const auto identity = [&] { return motion::findAsset(document.project().assets, id)->liveIdentity; };
                auto counting = shaped(MusicFollows::steps, ModulationBand::bass);
                counting.settle = 0;
                const auto counted = sounds.levels(identity(), counting);
                sounds.follow();
                expect(pretend.opened == 0 && sounds.on().empty() && !sounds.sound(id)->on && sounds.sound(id)->connected);
                sounds.turn(id, true);
                expect(pretend.opened == 1 && pretend.last == "desk" && sounds.on() == std::vector<motion::Id> {id});
                pretend.play(drums(4));
                // The same drums the listening finds in them by itself.
                const auto wanted = given(drums(4), counting).back();
                for (int wait = 0; wait < 100 && counted->ago(0) < wanted; ++wait) { juce::Thread::sleep(50); }
                expectWithinAbsoluteError(counted->ago(0), wanted, 1.0);
                expect(counted->ago(0) >= 3, juce::String(counted->ago(0)));
                expect(sounds.loudest(id) > .1f && sounds.loudest(id) == 0);
                // Asked for again, it's the same one, still counting.
                expect(sounds.levels(identity(), counting) == counted);
                // Recorded, it's what was played, in stereo, after as much silence as its clip was already under way for.
                const auto askedAfter = juce::Time::getMillisecondCounterHiRes();
                expect(sounds.beginCapture(id, .5, 0).wasOk() && sounds.capturing(id) && !sounds.beginCapture(id, 0, 0).wasOk());
                const auto askedBefore = juce::Time::getMillisecondCounterHiRes();
                const auto played = drums(4);
                pretend.play(played);
                const auto soonest = 24000 + (pretend.playedAfter - askedBefore) * 48 - 512, latest = 24000 + (pretend.playedBefore - askedAfter) * 48 - 512;
                const auto recording = sounds.finishCapture(id);
                expect(recording != nullptr && !sounds.capturing(id) && recording->ending() == motion::CaptureEnding::none);
                juce::MemoryBlock data;
                const auto kept = recording->finish(data);
                expect(kept.wasOk(), kept.getErrorMessage());
                juce::FlacAudioFormat flac;
                const std::unique_ptr<juce::AudioFormatReader> reader(flac.createReaderFor(new juce::MemoryInputStream(data, false), true));
                expect(reader != nullptr && reader->numChannels == 2 && reader->sampleRate == 48000);
                if (reader != nullptr) {
                    juce::AudioBuffer<float> read(2, static_cast<int>(reader->lengthInSamples));
                    reader->read(&read, 0, read.getNumSamples(), 0, true, true);
                    int first = 0;
                    while (first < read.getNumSamples() && read.getSample(0, first) == 0) { ++first; }
                    // From when its first block came, however long after it was asked for that was.
                    expect(first > soonest - 100 && first < latest + 100, "begins at " + juce::String(first) + ", not between " + juce::String(soonest) + " and " + juce::String(latest));
                    auto furthest = 0.0f;
                    const auto whole = static_cast<int>(played.size() * 2 / 512 * 512);
                    expect(read.getNumSamples() - first >= whole - 512 && read.getNumSamples() - first <= whole + 512, juce::String(read.getNumSamples() - first) + " of " + juce::String(whole));
                    for (int sample = 0; sample + 1 < whole - 512 && first + sample < read.getNumSamples(); sample += 2) { furthest = std::max(furthest, std::abs(read.getSample(1, first + sample) - played[static_cast<std::size_t>(sample / 2)])); }
                    expect(furthest < 1.0f / 8000, juce::String(furthest));
                }
                // Of a card with more, only those chosen, which can change as it plays.
                {
                    const auto card = [&](std::vector<int> channels) {
                        expect(document.setLiveSoundInput(id, motion::livesound::encode({"Desk", "desk", std::move(channels)})).wasOk());
                        sounds.follow();
                    };
                    const std::vector<float> quiet(512), loud(512, .5f);
                    const auto send = [&](int with) {
                        std::array<const float*, 16> all;
                        all.fill(quiet.data());
                        all[static_cast<std::size_t>(with)] = loud.data();
                        pretend.line->receive(all.data(), 16, 512, 48000);
                    };
                    const auto opened = pretend.opened;
                    sounds.loudest(id);
                    send(4);
                    expect(sounds.sound(id)->channels == 16 && sounds.sound(id)->listenedTo == std::vector<int>({0, 1}));
                    expect(sounds.loudest(id) == 0 && sounds.loudest(id, 4) == .5f && sounds.loudest(id, 3) == 0, "not listened to, but it can be seen");
                    card({4});
                    send(4);
                    expect(sounds.loudest(id) == .5f && pretend.opened == opened, "without opening it again");
                    card({4, 5});
                    send(4);
                    expectWithinAbsoluteError(sounds.loudest(id), .25f, .001f);
                    card({});
                }
                // Unplugged, it gives nothing, rather than hold what it moves where it was; and says so, once, and when it's back.
                auto lost = 0, back = 0;
                sounds.onLost = [&](auto, const auto&) { ++lost; };
                sounds.onBack = [&](auto, const auto&) { ++back; };
                sounds.follow();
                expect(counted->heard() && lost == 0 && back == 0);
                pretend.now = motion::soundinput::State::unplugged;
                sounds.follow();
                sounds.follow();
                expect(!counted->heard() && counted->ago(0) == 0 && lost == 1 && back == 0, "unplugged");
                pretend.now = motion::soundinput::State::running;
                sounds.follow();
                expect(lost == 1 && back == 1);
                pretend.play(drums(1));
                for (int wait = 0; wait < 100 && !counted->heard(); ++wait) { juce::Thread::sleep(20); }
                expect(counted->heard(), "and is listened to again");
                const auto opened = pretend.opened;
                // Another input chosen carries on, on that one.
                expect(document.setLiveSoundInput(id, motion::livesound::encode({"Side", "side"})).wasOk());
                sounds.follow();
                expect(pretend.opened == opened + 1 && pretend.last == "side" && sounds.sound(id)->on);
                sounds.turn(id, false);
                expect(pretend.line == nullptr && counted->ago(0) == 0 && !sounds.sound(id)->on);
                sounds.turn(id, true);
                expect(pretend.line != nullptr);
                clipped(false);
                sounds.follow();
                expect(pretend.line == nullptr && sounds.on().empty());
                // Its clip back again, it stays off until it is turned on, but that is offered.
                auto offered = 0;
                sounds.onReturned = [&] { ++offered; };
                sounds.follow();
                expect(offered == 0);
                clipped(true);
                sounds.follow();
                sounds.follow();
                expect(offered == 1 && pretend.line == nullptr && sounds.on().empty());
            }
            motion::soundinput::System::replacement() = nullptr;
        }

        // A microphone and two apps, of which any can be there or not.
        struct Apps final : motion::soundinput::System {
            struct Line final : motion::soundinput::Stream {
                Line(Apps& owner, juce::String id) : owner(owner), id(std::move(id)) {}
                // Once it has stopped, only another is ever running.
                motion::soundinput::State state() const override {
                    gone = gone || !owner.there.contains(id);
                    return gone ? motion::soundinput::State::unplugged : motion::soundinput::State::running;
                }
                Apps& owner;
                const juce::String id;
                mutable bool gone = false;
            };
            std::vector<motion::soundinput::Device> devices() override { return listed({"desk"}); }
            bool hearsApps() override { return true; }
            std::vector<motion::soundinput::Device> apps() override {
                ++looked;
                return listed({"app|player", "app|browser"});
            }
            std::unique_ptr<motion::soundinput::Stream> open(const juce::String& id, motion::soundinput::Receive) override {
                opened.add(id);
                return std::make_unique<Line>(*this, id);
            }
            std::vector<motion::soundinput::Device> listed(const juce::StringArray& all) const {
                std::vector<motion::soundinput::Device> result;
                for (const auto& id : all) {
                    if (there.contains(id)) { result.push_back({id, id}); }
                }
                return result;
            }
            juce::StringArray there {"desk", "app|player", "everything|"}, opened;
            int looked = 0;
        };
        // Each turned on, and followed as the app's timer would.
        const auto withApps = [&](const juce::StringArray& ids, const auto& test) {
            auto own = std::make_unique<Apps>();
            auto& apps = *own;
            motion::soundinput::System::replacement() = std::move(own);
            juce::UndoManager undo;
            motion::Document document {undo};
            std::vector<motion::Id> sounds;
            for (const auto& id : ids) {
                motion::Id sound = 0;
                expect(document.addLiveSound(motion::livesound::encode({id, id}), id, sound).wasOk());
                sounds.push_back(sound);
            }
            document.edit("Clips", [&](motion::Project& project) {
                for (std::size_t index = 0; index < sounds.size(); ++index) {
                    const auto first = 901 + static_cast<motion::Id>(index) * 2;
                    project.tracks.push_back(motion::test::trackOf(first, first + 1, *motion::findAsset(project.assets, sounds[index]), 5));
                }
            });
            {
                motion::LiveSoundController controller(document);
                controller.follow();
                for (const auto sound : sounds) { controller.turn(sound, true); }
                const auto follow = [&](double seconds, const std::function<bool()>& until) {
                    const auto began = juce::Time::getMillisecondCounterHiRes();
                    while (juce::Time::getMillisecondCounterHiRes() - began < seconds * 1000) {
                        controller.follow();
                        if (until()) { return true; }
                        juce::Thread::sleep(20);
                    }
                    return false;
                };
                test(apps, controller, sounds, follow);
            }
            motion::soundinput::System::replacement() = nullptr;
        };
        const auto never = [] { return false; };

        beginTest("An app that closes is listened to again once it plays again, and apps are only looked for while one is waited for");
        withApps({"app|player", "desk"}, [&](Apps& apps, motion::LiveSoundController& controller, const std::vector<motion::Id>& sounds, const auto& follow) {
            auto lost = 0, back = 0;
            controller.onLost = [&](auto, const auto&) { ++lost; };
            controller.onBack = [&](auto, const auto&) { ++back; };
            follow(2.5, never);
            expect(apps.opened.size() == 2 && apps.looked == 0 && controller.on() == sounds, "both, and nothing to look for");
            // The microphone, which isn't an app.
            apps.there.removeString("desk");
            follow(2.5, never);
            expect(apps.opened.size() == 2 && apps.looked == 0 && lost == 1);
            apps.there.add("desk");
            expect(follow(5, [&] { return back == 1; }) && apps.opened.size() == 3 && apps.looked == 0);
            // The app.
            apps.there.removeString("app|player");
            follow(2.5, never);
            expect(controller.sound(sounds[0])->state == motion::soundinput::State::unplugged && lost == 2 && apps.opened.size() == 3, "gone");
            apps.there.add("app|browser");
            follow(2.5, never);
            expect(apps.opened.size() == 3, "another app isn't it");
            apps.there.add("app|player");
            expect(follow(5, [&] { return back == 2; }), "back within a few seconds");
            expect(controller.sound(sounds[0])->state == motion::soundinput::State::running && apps.opened.size() == 4 && apps.opened[3] == "app|player", apps.opened.joinIntoString(", "));
            const auto looked = apps.looked;
            follow(2.5, never);
            expect(looked > 0 && apps.looked == looked && apps.opened.size() == 4, "and no longer looked for");
        });

        beginTest("An app that never comes back is never opened again, and is looked for no more than every two seconds");
        withApps({"app|player"}, [&](Apps& apps, motion::LiveSoundController& controller, const std::vector<motion::Id>& sounds, const auto& follow) {
            apps.there.removeString("app|player");
            follow(6.5, never);
            expect(apps.opened.size() == 1 && controller.sound(sounds[0])->on && controller.sound(sounds[0])->state == motion::soundinput::State::unplugged, apps.opened.joinIntoString(", "));
            expect(apps.looked >= 2 && apps.looked <= 4, juce::String(apps.looked));
            // Turned off, nobody waits for it.
            controller.turn(sounds[0], false);
            const auto looked = apps.looked;
            follow(2.5, never);
            expect(apps.looked == looked && apps.opened.size() == 1);
        });

        beginTest("Everything playing is always there to be listened to again");
        withApps({"everything|"}, [&](Apps& apps, motion::LiveSoundController& controller, const std::vector<motion::Id>& sounds, const auto& follow) {
            apps.there.removeString("everything|");
            controller.follow();
            expect(controller.sound(sounds[0])->state == motion::soundinput::State::unplugged);
            apps.there.add("everything|");
            expect(follow(5, [&] { return controller.sound(sounds[0])->state == motion::soundinput::State::running; }) && apps.opened.size() == 2 && apps.looked == 0);
        });

        beginTest("What follows it moves as it comes in, with the timeline stopped, only while the playhead is over it");
        {
            struct Heard final : motion::LiveSounds {
                std::shared_ptr<motion::LiveLevels> given = std::make_shared<motion::LiveLevels>();
                std::shared_ptr<const motion::LiveLevels> levels(const std::shared_ptr<const motion::LiveSourceIdentity>&, const Modulation&) override { return given; }
            } heard;
            // A square as wide as what comes in, from two seconds to five.
            motion::Project project;
            project.duration = 6;
            const auto square = motion::test::generatorAsset(1, "rectangle");
            auto microphone = std::make_shared<motion::Asset>();
            microphone->id = 2;
            microphone->extension = motion::livesound::extension;
            microphone->data = motion::livesound::encode({"Desk", "desk"});
            expect(motion::decodeAsset(*microphone).wasOk());
            project.assets = {square, microphone};
            project.tracks.push_back(motion::test::trackOf(3, 4, *square, 6));
            auto sound = motion::test::trackOf(5, 6, *microphone, 3);
            sound.clips.front().start = 2;
            project.tracks.push_back(sound);
            motion::Modulator music;
            music.id = 7;
            music.name = "Music";
            music.shape = shaped(MusicFollows::loudness);
            project.modulators.push_back(music);
            project.routes.push_back({8, 7, 4, "scale.x", .5, motion::ModulationMode::add});
            const motion::PreparedComposition live(project, 48000, nullptr, motion::CompositionPurpose::signal, motion::squareScope(), {}, &heard);
            const motion::PreparedComposition exported(project);
            expect(live.preparationError.isEmpty() && !live.live.empty() && exported.live.empty());
            motion::BeamRenderer beam;
            beam.playLive();
            std::int64_t index = 0;
            // How far right the picture reaches over a few frames at one time.
            const auto reaches = [&](const motion::PreparedComposition& composition, motion::BeamRenderer& drawer, double time) {
                auto most = 0.0;
                for (int sample = 0; sample < 48000 / 10; ++sample, ++index) {
                    const auto point = drawer.sample(composition, time, index, 48000, false, 1);
                    if (sample > 48000 / 20) { most = std::max(most, static_cast<double>(point.x)); }
                }
                return most;
            };
            const auto say = [&](double value) { for (int step = 0; step < 48; ++step) { heard.given->add(value); } };
            say(0);
            const auto quiet = reaches(live, beam, 3);
            say(1);
            const auto loud = reaches(live, beam, 3);
            say(0);
            const auto after = reaches(live, beam, 3);
            expect(loud > quiet + .1, juce::String(quiet) + " " + juce::String(loud));
            expectWithinAbsoluteError(after, quiet, 1.0e-6);
            say(1);
            // Before its clip, and in what isn't drawn live, it does nothing.
            expectWithinAbsoluteError(reaches(live, beam, 1), quiet, 1.0e-6);
            motion::BeamRenderer offline;
            expectWithinAbsoluteError(reaches(live, offline, 3), quiet, 1.0e-6);
            expectWithinAbsoluteError(reaches(exported, beam, 3), quiet, 1.0e-6);
        }

        beginTest("A modulator that listens to a song's own track leaves a live sound beside it alone, and a stopped song holds nothing up");
        {
            struct Heard final : motion::LiveSounds {
                std::shared_ptr<motion::LiveLevels> given = std::make_shared<motion::LiveLevels>();
                std::shared_ptr<const motion::LiveLevels> levels(const std::shared_ptr<const motion::LiveSourceIdentity>&, const Modulation&) override { return given; }
            } heard;
            auto microphone = std::make_shared<motion::Asset>();
            microphone->id = 2;
            microphone->extension = motion::livesound::extension;
            microphone->data = motion::livesound::encode({"Desk", "desk"});
            expect(motion::decodeAsset(*microphone).wasOk());
            motion::Project project;
            project.duration = 6;
            project.assets = {microphone};
            project.tracks.push_back(motion::test::trackOf(3, 4, *microphone, 6));
            motion::Track song;
            song.id = 9;
            song.name = "Song";
            song.kind = motion::TrackKind::audio;
            project.tracks.push_back(song);
            expect(motion::liveSoundsOn(project, 0).size() == 1 && motion::liveSoundsOn(project, 3).size() == 1);
            expect(motion::liveSoundsOn(project, 9).empty(), "only what is on the track");
            project.tracks.change(0).muted = true;
            expect(motion::liveSoundsOn(project, 0).empty() && motion::liveSoundsOn(project, 3).size() == 1, "muted, only by itself");

            motion::PreparedModulator music;
            music.shape = shaped(MusicFollows::loudness);
            auto loud = std::make_shared<motion::SoundtrackEnvelope>();
            loud->values.assign(2000, .9f);
            music.soundtrack = loud;
            music.live.push_back({heard.given, {{0, 6}}});
            const auto at = [&](bool still) {
                motion::liveMoment() = {3, 1, heard.given->latest(), still};
                const auto value = music.value(3, 3);
                motion::liveMoment() = {};
                return value;
            };
            expect(at(true) > .5, "nothing coming in yet, the song is all there is");
            heard.given->add(.2, 1.0);
            expectWithinAbsoluteError(at(false), .9, .05);
            expectWithinAbsoluteError(at(true), .2, .01);
            expect(music.value(3, 3) > .5, "and an export hears the song");
        }

        beginTest("A solid that follows it hides what it would at that size, all of the picture of one moment");
        {
            struct Heard final : motion::LiveSounds {
                std::shared_ptr<motion::LiveLevels> given = std::make_shared<motion::LiveLevels>();
                std::shared_ptr<const motion::LiveLevels> levels(const std::shared_ptr<const motion::LiveSourceIdentity>&, const Modulation&) override { return given; }
            } heard;
            // A box that grows with the sound, in front of a ball.
            const auto scene = [&](double size, bool follows) {
                motion::Project project;
                project.duration = 6;
                const auto box = motion::test::generatorAsset(1, "box"), ball = motion::test::generatorAsset(2, "sphere");
                auto microphone = std::make_shared<motion::Asset>();
                microphone->id = 3;
                microphone->extension = motion::livesound::extension;
                microphone->data = motion::livesound::encode({"Desk", "desk"});
                expect(motion::decodeAsset(*microphone).wasOk());
                project.assets = {box, ball, microphone};
                project.tracks.push_back(motion::test::trackOf(4, 5, *box, 6));
                project.tracks.push_back(motion::test::trackOf(6, 7, *ball, 6));
                project.tracks.push_back(motion::test::trackOf(8, 9, *microphone, 6));
                project.tracks.change(0).clips[0].properties["scale.x"] = motion::Curve(size);
                project.tracks.change(1).clips[0].properties["position.z"] = motion::Curve(-1.5);
                if (follows) {
                    motion::Modulator music;
                    music.id = 10;
                    music.name = "Music";
                    music.shape = shaped(MusicFollows::loudness);
                    project.modulators.push_back(music);
                    project.routes.push_back({11, 10, 5, "scale.x", .5, motion::ModulationMode::add});
                }
                return project;
            };
            const motion::PreparedComposition live(scene(.5, true), 48000, nullptr, motion::CompositionPurpose::signal, motion::squareScope(), {}, &heard);
            expect(live.hiddenLines != nullptr && !live.live.empty());
            motion::hidden::LiveHider hider(heard);
            hider.follow(live.hiddenLines, 48000);
            motion::BeamRenderer beam;
            beam.playLive(&hider);
            std::int64_t index = 0;
            const auto play = [&](double value) {
                // The sound at this loudness, as it comes, for as long as it takes to be drawn.
                for (int step = 0; step < 240; ++step) {
                    heard.given->add(value, motion::hidden::LiveHider::clock());
                    for (int sample = 0; sample < 200; ++sample) { beam.sample(live, 3, index++, 48000, false, 1); }
                    juce::Thread::sleep(4);
                }
                return hider.read(live.hiddenLines.get());
            };
            for (const auto value : {0.0, 1.0, .4}) {
                const auto* shown = play(value);
                expect(shown != nullptr, "worked out in time");
                if (shown == nullptr) { continue; }
                expect(shown->time == 3 && motion::hidden::LiveHider::clock() - shown->wall < 1, "lately");
                // The same box set to that size by hand.
                const motion::PreparedComposition still(scene(.5 + .5 * static_cast<float>(value), false), 48000);
                const auto workspace = std::make_unique<motion::hidden::Workspace>();
                const auto byHand = motion::hidden::cull(still, 3, *workspace);
                expectEquals(shown->frame->drawings.size(), byHand->drawings.size());
                double furthest = 0;
                for (std::size_t each = 0; each < std::min(shown->frame->drawings.size(), byHand->drawings.size()); ++each) {
                    const auto& one = *shown->frame->drawings[each].drawing;
                    const auto& other = *byHand->drawings[each].drawing;
                    expectEquals(one.shapeCount(), other.shapeCount());
                    for (int point = 0; point < 500 && !one.empty() && !other.empty(); ++point) {
                        const auto a = one.sample(point / 500.0), b = other.sample(point / 500.0);
                        furthest = std::max({furthest, std::abs(static_cast<double>(a.x) - b.x), std::abs(static_cast<double>(a.y) - b.y), std::abs(static_cast<double>(a.z) - b.z)});
                    }
                }
                expectWithinAbsoluteError(furthest, 0.0, 1.0e-4);
            }
            hider.follow(nullptr, 48000);
        }

        beginTest("Bars stand up as it plays and fall when it stops, and Landscape rolls on, with the timeline stopped");
        {
            struct Heard final : motion::LiveSounds {
                std::shared_ptr<LiveListener::Follower> loud = std::make_shared<LiveListener::Follower>(Modulation {});
                std::shared_ptr<motion::LiveHeights> standing;
                std::shared_ptr<const motion::LiveLevels> levels(const std::shared_ptr<const motion::LiveSourceIdentity>&, const Modulation&) override { return loud->levels; }
                std::shared_ptr<const motion::LiveHeights> heights(const std::shared_ptr<const motion::LiveSourceIdentity>&, double fall) override {
                    if (standing == nullptr) { standing = std::make_shared<motion::LiveHeights>(fall); }
                    return standing;
                }
            };
            for (const auto* kind : {"bars", "landscape"}) {
                Heard heard;
                motion::Project project;
                project.duration = 6;
                auto microphone = std::make_shared<motion::Asset>();
                microphone->id = 2;
                microphone->extension = motion::livesound::extension;
                microphone->data = motion::livesound::encode({"Desk", "desk"});
                expect(motion::decodeAsset(*microphone).wasOk());
                project.assets = {motion::test::generatorAsset(1, kind), microphone};
                project.tracks.push_back(motion::test::trackOf(3, 4, *project.assets[0], 6));
                project.tracks.push_back(motion::test::trackOf(5, 6, *microphone, 6));
                const motion::PreparedComposition composition(project, 48000, nullptr, motion::CompositionPurpose::signal, motion::squareScope(), {}, &heard);
                expect(heard.standing != nullptr && !composition.live.empty(), kind);
                LiveListener listener;
                auto clock = 1000.0;
                std::uint64_t count = 0;
                const auto listen = [&](const std::vector<float>& mono) {
                    for (std::size_t from = 0; from + sound::hop <= mono.size(); from += sound::hop) {
                        clock += 1 / sound::rate;
                        listener.take(mono.data() + from, {heard.loud}, clock, {heard.standing});
                    }
                };
                // How high what is drawn at one time on the timeline is, taken all together, and where its rows are.
                const auto look = [&] {
                    motion::liveMoment() = {3, ++count, composition.liveNow(3).value_or(0)};
                    std::pair<double, double> seen {0, 0};
                    int points = 0;
                    for (const auto& clip : composition.clips) {
                        if (!clip.visible(3)) { continue; }
                        for (int point = 0; point < 60; ++point) {
                            const auto at = clip.sample(3, point / 60.0);
                            seen.first += at.y;
                            seen.second += at.z;
                            ++points;
                        }
                    }
                    motion::liveMoment() = {};
                    return std::pair(seen.first / std::max(1, points), seen.second);
                };
                // Over a whole roll of a ridge, or of silence.
                const auto silent = [&] {
                    double sum = 0;
                    for (int part = 0; part < 20; ++part) {
                        listen(std::vector<float>(sound::hop, 0));
                        sum += look().first;
                    }
                    return sum / 20;
                };
                listen(std::vector<float>(24000, 0));
                const auto flat = silent();
                std::vector<float> chord(24000);
                for (std::size_t index = 0; index < chord.size(); ++index) {
                    for (const auto frequency : {110.0, 440.0, 1760.0}) { chord[index] += static_cast<float>(.25 * std::sin(2 * std::numbers::pi * frequency * static_cast<double>(index) / 24000)); }
                }
                listen(chord);
                const auto playing = look();
                listen(std::vector<float>(24000 / 30, 0));
                const auto later = look();
                listen(std::vector<float>(24000 * 6, 0));
                const auto stopped = silent();
                expect(playing.first > flat + .02, juce::String(kind) + " " + juce::String(flat) + " " + juce::String(playing.first));
                logMessage(juce::String(kind) + ": flat " + juce::String(flat, 4) + ", playing " + juce::String(playing.first, 4) + ", after " + juce::String(stopped, 4) + "; rolls " + juce::String(playing.second, 3) + " to " + juce::String(later.second, 3));
                expectWithinAbsoluteError(stopped, flat, .0005);
                expect(std::string_view(kind) == "bars" || std::abs(later.second - playing.second) > 1.0e-3, "it should roll");
            }
        }

        beginTest("Particles burst at each hit as it comes, as they would at a song's, with the timeline stopped");
        {
            struct Heard final : motion::LiveSounds {
                std::shared_ptr<motion::LiveLevels> given = std::make_shared<motion::LiveLevels>();
                std::shared_ptr<const motion::LiveLevels> levels(const std::shared_ptr<const motion::LiveSourceIdentity>&, const Modulation&) override { return given; }
            };
            // A burst set off by a microphone or once, and sparks out of where each of it ends.
            const auto scene = [&](bool follows, double louder, bool sparks) {
                motion::Project project;
                project.duration = 12;
                auto microphone = std::make_shared<motion::Asset>();
                microphone->id = 2;
                microphone->extension = motion::livesound::extension;
                microphone->data = motion::livesound::encode({"Desk", "desk"});
                expect(motion::decodeAsset(*microphone).wasOk());
                project.assets = {motion::test::generatorAsset(1, "particles"), microphone};
                project.tracks.push_back(motion::test::trackOf(3, 4, *project.assets[0], 12));
                project.tracks.push_back(motion::test::trackOf(5, 6, *microphone, 12));
                auto& burst = project.tracks.change(0).clips[0];
                burst.properties["particles.many"] = motion::Curve(20);
                if (sparks) {
                    project.tracks.push_back(motion::test::trackOf(7, 8, *project.assets[0], 12));
                    auto& out = project.tracks.change(2).clips[0];
                    out.particles.from = 4;
                    out.properties["particles.many"] = motion::Curve(5);
                }
                if (follows) {
                    motion::Modulator music;
                    music.id = 10;
                    music.name = "Music";
                    music.shape = shaped(MusicFollows::hits);
                    project.modulators.push_back(music);
                    project.routes.push_back({11, 10, 4, "particles.many", louder, motion::ModulationMode::add});
                }
                return project;
            };
            std::uint64_t count = 0;
            // What a clip draws at a moment by the clock, the timeline stopped at 3 seconds.
            const auto drawn = [&](const motion::PreparedComposition& composition, double wall, std::size_t clip = 0) {
                motion::liveMoment() = {3, ++count, wall, true};
                std::optional<double> share;
                const auto drawing = composition.clips[clip].exactDrawing(3, &share);
                motion::liveMoment() = {};
                return std::pair(drawing, share);
            };
            const auto apart = [](const motion::PreparedDrawing& one, const motion::PreparedDrawing& other) {
                double furthest = 0;
                for (int point = 0; point < 400; ++point) {
                    const auto a = one.sample(point / 400.0), b = other.sample(point / 400.0);
                    furthest = std::max({furthest, std::abs(static_cast<double>(a.x) - b.x), std::abs(static_cast<double>(a.y) - b.y), std::abs(static_cast<double>(a.r) - b.r)});
                }
                return furthest;
            };
            Heard heard;
            // A burst's pattern goes by the step its hit came in: the first here,
            // at 2 seconds, has that of one that bursts by itself.
            heard.given->beginAt(std::uint64_t {0} - (2 * static_cast<std::uint64_t>(sound::rate) - 1));
            auto hear = [&heard, step = 0, level = 0.0](double until, bool strikes = false) mutable {
                for (; step < static_cast<int>(until * sound::rate); ++step) {
                    const auto last = step + 1 >= static_cast<int>(until * sound::rate);
                    if (strikes && last) { heard.given->strike(); }
                    level = strikes && last ? 1 : std::max(0.0, level - .01);
                    heard.given->add(level, 500 + (step + 1) / sound::rate);
                }
            };
            const auto project = scene(true, 0, false);
            const motion::PreparedComposition live(project, 48000, nullptr, motion::CompositionPurpose::signal, motion::squareScope(), {}, &heard);
            expect(live.hiddenLines != nullptr && !live.live.empty() && live.clips[0].liveParticles != nullptr, "worked out as it comes");
            const motion::PreparedComposition once(scene(false, 0, false), 48000);
            hear(1);
            expect(drawn(live, 501).first->shapeCount() == 0, "nothing until something is heard");
            hear(2, true);
            hear(4);
            // Half a second later it is as one that burst as its clip started is at half a second.
            const auto half = drawn(live, 502 + 30.5 / 60);
            const auto drawing = once.clips[0].exactDrawing(.5) != nullptr ? once.clips[0].exactDrawing(.5) : once.clips[0].source->sharedDrawingAt(once.clips[0].source->frameIndex(.5));
            expect(half.first->shapeCount() == 20 && drawing->shapeCount() == 20);
            expectWithinAbsoluteError(apart(*half.first, *drawing), 0.0, 1.0e-3);
            expectWithinAbsoluteError(half.second.value_or(0), once.clips[0].particles->shareAt(.5), 1.0e-4);
            // Another leaves those of the first as they were.
            hear(4.1, true);
            hear(5);
            expectWithinAbsoluteError(apart(*drawn(live, 502 + 30.5 / 60).first, *drawing), 0.0, 1.0e-3);
            expectEquals(static_cast<int>(drawn(live, 504.2).first->shapeCount()), 20, "the first has burnt out");
            hear(5.1, true);
            hear(5.5);
            expectEquals(static_cast<int>(drawn(live, 505.4).first->shapeCount()), 40, "two at once");
            expect(drawn(live, 530).first->shapeCount() == 0, "and all burn out");
            motion::liveMoment() = {};
            expect(live.clips[0].exactDrawing(3)->shapeCount() == 0, "none of it is for an export");
            // A louder one has more, where that is what the modulator is for.
            const motion::PreparedComposition more(scene(true, 10, false), 48000, nullptr, motion::CompositionPurpose::signal, motion::squareScope(), {}, &heard);
            expect(drawn(more, 505.4).first->shapeCount() > 40);
            // What comes out of them does too.
            const motion::PreparedComposition both(scene(true, 0, true), 48000, nullptr, motion::CompositionPurpose::signal, motion::squareScope(), {}, &heard);
            const auto lasts = .7 * both.clips[0].particles->rate / 60 * 3;
            int sparks = 0;
            for (double wall = 505.1; wall < 505.1 + 4 + lasts; wall += .1) { sparks = std::max(sparks, static_cast<int>(drawn(both, wall, 1).first->shapeCount())); }
            expect(sparks >= 20, "sparks: " + juce::String(sparks));
        }
    }
};

static MotionLiveSoundTest motionLiveSoundTest;
