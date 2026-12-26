#include <JuceHeader.h>
#include "../Source/motion/model/Document.h"
#include "../Source/motion/render/CompositionRenderer.h"
#include "../Source/motion/render/HeardSoundtrack.h"

// Finding what hits in a soundtrack, and a Music modulator that jumps with it.
class MotionSoundHitsTest : public juce::UnitTest {
public:
    MotionSoundHitsTest() : juce::UnitTest("Motion sound hits", "Motion") {}

    void runTest() override {
        namespace sound = motion::sound;
        using motion::ModulationBand;
        const auto found = [](const std::vector<float>& mono, ModulationBand band, double sensitivity = 50) { return sound::findHits(sound::spectrumOf(mono), motion::soundRange(band), sensitivity); };

        beginTest("Drums are found when they hit, each in its own part of the sound");
        {
            // A kick every half second and a hat between, over quiet hiss.
            auto mono = hiss(8, .004f);
            std::vector<double> kicks, hats;
            for (int beat = 0; beat < 15; ++beat) {
                kicks.push_back(.3 + beat * .5);
                hats.push_back(.55 + beat * .5);
                addKick(mono, kicks.back());
                addHat(mono, hats.back());
            }
            const auto matches = [&](const std::vector<sound::Hit>& hits, const std::vector<double>& wanted, const juce::String& what) {
                expectEquals(static_cast<int>(hits.size()), static_cast<int>(wanted.size()), what);
                for (std::size_t index = 0; index < std::min(hits.size(), wanted.size()); ++index) { expectWithinAbsoluteError(hits[index].time, wanted[index], .02, what); }
            };
            matches(found(mono, ModulationBand::bass), kicks, "bass");
            matches(found(mono, ModulationBand::highs), hats, "highs");
            auto both = kicks;
            both.insert(both.end(), hats.begin(), hats.end());
            std::sort(both.begin(), both.end());
            matches(found(mono, ModulationBand::all), both, "all");
        }

        beginTest("Hiss, a held chord and silence never hit");
        {
            std::vector<float> held(static_cast<std::size_t>(6 * sound::analysisRate));
            for (std::size_t index = 0; index < held.size(); ++index) {
                for (const auto frequency : {110.0, 220.0, 330.0, 440.0, 1760.0}) { held[index] += static_cast<float>(.1 * std::sin(2 * std::numbers::pi * frequency * static_cast<double>(index) / sound::analysisRate)); }
            }
            for (const auto band : {ModulationBand::all, ModulationBand::bass, ModulationBand::mids, ModulationBand::highs}) {
                expect(found(hiss(6, .1f), band).empty() && found(std::vector<float>(48000), band).empty());
                expect(found(held, band).size() <= 1, "but for where it starts");
            }
        }

        beginTest("Sensitivity takes in quieter ones, and each jumps at once and falls away");
        {
            auto mono = hiss(6, .002f);
            for (int beat = 0; beat < 11; ++beat) { addKick(mono, .3 + beat * .5, beat % 2 == 0 ? 1.0f : .12f); }
            const auto strong = found(mono, ModulationBand::bass, 0).size(), all = found(mono, ModulationBand::bass, 100).size();
            expect(strong < all && all >= 10, juce::String(static_cast<int>(strong)) + " " + juce::String(static_cast<int>(all)));
            const auto jumps = sound::jumpsFrom({{1, 1}, {1.1, .5}}, 2, .2);
            const auto at = [&](double time) { return jumps[static_cast<std::size_t>(std::llround(time * sound::rate))]; };
            expect(at(.99) == 0 && at(1) > .98f && at(1.05) < at(1) && at(1.1) == .5f && at(1.35) == 0, "the higher of two that overlap");
        }

        beginTest("A kick over a held, buzzing bass note is found when it hits, in order and once");
        {
            // Every wave of it clicks, up where a kick's own click is.
            auto mono = hiss(4, .001f);
            for (std::size_t index = 0; index < mono.size(); ++index) { mono[index] += static_cast<float>(.12 * (2 * std::fmod(55.0 * static_cast<double>(index) / sound::analysisRate, 1.0) - 1)); }
            for (int beat = 0; beat < 7; ++beat) { addKick(mono, .5 + beat * .5); }
            const auto found = sound::findHits(sound::spectrumOf(mono), motion::soundRange(ModulationBand::bass), 50);
            for (int beat = 0; beat < 7; ++beat) {
                const auto wanted = .5 + beat * .5;
                expect(std::any_of(found.begin(), found.end(), [wanted](const auto& hit) { return std::abs(hit.time - wanted) < .0167; }), "the one at " + juce::String(wanted));
            }
            for (std::size_t index = 1; index < found.size(); ++index) { expect(found[index].time > found[index - 1].time); }
        }

        beginTest("Loud hits seconds apart are found over a held chord or hiss, and its ripples aren't");
        {
            for (const auto held : {true, false}) {
                auto mono = held ? chord(24) : hiss(24, .002f);
                for (int beat = 0; beat < 6; ++beat) {
                    addKick(mono, 2 + beat * 4);
                    addHat(mono, 2 + beat * 4);
                }
                for (const auto band : {ModulationBand::all, ModulationBand::bass, ModulationBand::highs}) {
                    const auto hits = found(mono, band);
                    for (int beat = 0; beat < 6; ++beat) { expect(hitAt(hits, 2 + beat * 4), "the one at " + juce::String(2 + beat * 4)); }
                    expect(hits.size() <= 7, "but for where the chord starts");
                }
            }
        }

        beginTest("A hit on the first sample is found, or just after it");
        {
            for (const auto first : {0.0, .004, .01}) {
                auto mono = hiss(4, .001f);
                for (int beat = 0; beat < 8; ++beat) {
                    addKick(mono, first + beat * .5);
                    addHat(mono, first + beat * .5);
                }
                for (const auto band : {ModulationBand::all, ModulationBand::bass, ModulationBand::highs}) {
                    const auto hits = found(mono, band);
                    expectEquals(static_cast<int>(hits.size()), 8);
                    expect(hitAt(hits, first) && sound::jumpsFrom(hits, 4, .28)[3] > .5f, "the one at " + juce::String(first));
                }
            }
        }

        beginTest("A drum over a held chord isn't found before it hits");
        {
            auto mono = chord(12);
            for (int beat = 1; beat < 24; ++beat) { addKick(mono, beat * .5); }
            for (const auto band : {ModulationBand::all, ModulationBand::bass}) {
                const auto hits = found(mono, band);
                for (int beat = 1; beat < 24; ++beat) {
                    const auto early = std::any_of(hits.begin(), hits.end(), [&](const auto& hit) { return hit.time > beat * .5 - .1 && hit.time < beat * .5 - .009; });
                    expect(hitAt(hits, beat * .5) && !early, "the one at " + juce::String(beat * .5));
                }
            }
        }

        beginTest("A song that goes on past the end doesn't hit where it is cut off");
        {
            // Cut at each quarter of a wave of a held note, after a few drums.
            for (int quarter = 0; quarter < 4; ++quarter) {
                std::vector<float> mono(static_cast<std::size_t>(5 * sound::analysisRate) + static_cast<std::size_t>(quarter) * 100);
                for (std::size_t index = 0; index < mono.size(); ++index) { mono[index] = .4f * static_cast<float>(std::sin(2 * std::numbers::pi * 60 * static_cast<double>(index) / sound::analysisRate)); }
                for (int beat = 1; beat < 9; ++beat) { addHat(mono, beat * .5); }
                for (const auto band : {ModulationBand::all, ModulationBand::bass, ModulationBand::mids, ModulationBand::highs}) {
                    const auto hits = found(mono, band);
                    expect(hits.empty() || hits.back().time < 4.6, juce::String(quarter));
                }
            }
        }

        beginTest("A Music modulator on hits drives a property, is saved, and an old one is as it was");
        {
            auto mono = hiss(4, .002f);
            for (int beat = 0; beat < 7; ++beat) { addKick(mono, .5 + beat * .5); }
            motion::SoundtrackEnvelopes heard;
            heard.spectrum = std::make_shared<const sound::Spectrum>(sound::spectrumOf(mono));
            motion::Modulation shape;
            shape.waveform = motion::ModulationWaveform::soundtrack;
            shape.band = ModulationBand::bass;
            expect(motion::musicEnvelope(heard, shape) == nullptr, "loudness wasn't heard");
            shape.follows = motion::MusicFollows::hits;
            const auto given = motion::musicEnvelope(heard, shape);
            expect(given->at(1.52) > .5 && given->at(1.45) == 0);
            expect(motion::musicEnvelope(heard, shape) == given, "found once");
            shape.fall = 1;
            expect(motion::musicEnvelope(heard, shape)->at(1.45) > 0, "and again for another fall");
            shape.fall = motion::Modulation {}.fall;

            juce::UndoManager undo;
            motion::Document document(undo);
            document.edit("Add", [&](motion::Project& project) {
                project.modulators.push_back({5, "Bass hits 1", shape});
                shape.follows = motion::MusicFollows::loudness;
                project.modulators.push_back({6, "Bass 1", shape});
            });
            // One that doesn't use hits is written as it always was.
            const auto xml = document.save();
            int written = 0;
            for (const auto* item : xml.getChildWithTagNameIterator("modulator")) {
                const auto usesHits = item->getStringAttribute("name") == "Bass hits 1";
                expect(item->hasAttribute("hits") == usesHits && !item->hasAttribute("sensitivity") && !item->hasAttribute("fall"));
                ++written;
            }
            expectEquals(written, 2);
            motion::Project reopened;
            expect(motion::Document::prepareLoad(xml, reopened).wasOk());
            expect(reopened.modulators == document.project().modulators && reopened.modulators[0].shape.follows == motion::MusicFollows::hits && reopened.modulators[1].shape.follows == motion::MusicFollows::loudness);
        }
    }

private:
    static bool hitAt(const std::vector<motion::sound::Hit>& hits, double wanted) {
        return std::any_of(hits.begin(), hits.end(), [wanted](const auto& hit) { return std::abs(hit.time - wanted) < .0125; });
    }
    // Notes that beat against each other as they are held.
    static std::vector<float> chord(double seconds) {
        std::vector<float> mono(static_cast<std::size_t>(seconds * motion::sound::analysisRate));
        for (std::size_t index = 0; index < mono.size(); ++index) {
            for (const auto frequency : {110.0, 164.8, 220.0, 277.2, 440.0}) { mono[index] += .08f * static_cast<float>(std::sin(2 * std::numbers::pi * frequency * static_cast<double>(index) / motion::sound::analysisRate + frequency)); }
        }
        return mono;
    }
    static std::vector<float> hiss(double seconds, float level) {
        juce::Random random(3);
        std::vector<float> mono(static_cast<std::size_t>(seconds * motion::sound::analysisRate));
        for (auto& value : mono) { value = level * (2 * random.nextFloat() - 1); }
        return mono;
    }
    static void addKick(std::vector<float>& mono, double at, float level = 1) {
        const auto start = static_cast<std::size_t>(at * motion::sound::analysisRate);
        for (std::size_t index = 0; index < 4800 && start + index < mono.size(); ++index) {
            const auto time = static_cast<double>(index) / motion::sound::analysisRate;
            mono[start + index] += level * static_cast<float>(.8 * std::exp(-time * 18) * std::sin(2 * std::numbers::pi * (55 * time + 3 * (1 - std::exp(-time * 40)))));
        }
    }
    static void addHat(std::vector<float>& mono, double at) {
        juce::Random random(static_cast<juce::int64>(at * 1000));
        const auto start = static_cast<std::size_t>(at * motion::sound::analysisRate);
        float last = 0;
        for (std::size_t index = 0; index < 1200 && start + index < mono.size(); ++index) {
            const auto now = 2 * random.nextFloat() - 1;
            mono[start + index] += .3f * static_cast<float>(std::exp(-static_cast<double>(index) / 260)) * (now - last);
            last = now;
        }
    }
};

static MotionSoundHitsTest motionSoundHitsTest;
