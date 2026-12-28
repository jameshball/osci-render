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
            sound::LiveHits hits(motion::soundRange(ModulationBand::bass), 50);
            std::vector<double> found, strengths;
            for (std::size_t from = 0; from + sound::hop <= mono.size(); from += sound::hop) {
                spectrum.take(mono.data() + from);
                const auto hit = hits.listen(spectrum);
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
            motion::liveMoment() = {20, 1};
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

        beginTest("An input is only on because someone turned it on, and gives nothing once it is off or nothing uses it");
        {
            // Two inputs whose sound is whatever the test plays into them.
            struct Pretend final : motion::soundinput::System {
                struct Line final : motion::soundinput::Stream {
                    Line(Pretend& owner, motion::soundinput::Receive receive) : owner(owner), receive(std::move(receive)) { owner.line = this; ++owner.opened; }
                    ~Line() override { if (owner.line == this) { owner.line = nullptr; } }
                    motion::soundinput::State state() const override { return motion::soundinput::State::running; }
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
                        line->receive(channels.data(), 2, 512, 48000);
                        // As fast as it is taken in, but never faster.
                        juce::Thread::sleep(1);
                    }
                    juce::Thread::sleep(100);
                }
                Line* line = nullptr;
                int opened = 0;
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
                expectWithinAbsoluteError(counted->ago(0), given(drums(4), counting).back(), 1.0);
                expect(counted->ago(0) >= 3, juce::String(counted->ago(0)));
                expect(sounds.loudest(id) > .1f && sounds.loudest(id) == 0);
                // Asked for again, it's the same one, still counting.
                expect(sounds.levels(identity(), counting) == counted);
                // Another input chosen carries on, on that one.
                expect(document.setLiveSoundInput(id, motion::livesound::encode({"Side", "side"})).wasOk());
                sounds.follow();
                expect(pretend.opened == 2 && pretend.last == "side" && sounds.sound(id)->on);
                sounds.turn(id, false);
                expect(pretend.line == nullptr && counted->ago(0) == 0 && !sounds.sound(id)->on);
                sounds.turn(id, true);
                expect(pretend.line != nullptr);
                clipped(false);
                sounds.follow();
                expect(pretend.line == nullptr && sounds.on().empty());
            }
            motion::soundinput::System::replacement() = nullptr;
        }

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
            expect(live.preparationError.isEmpty() && live.hearsLive && !exported.hearsLive);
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
    }
};

static MotionLiveSoundTest motionLiveSoundTest;
