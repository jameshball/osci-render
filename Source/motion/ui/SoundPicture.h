#pragma once

#include <JuceHeader.h>
#include "MotionStyle.h"
#include "../MotionProcessor.h"
#include "../render/PreparedSoundtrack.h"

namespace motion::ui {
// The soundtrack about the playhead, low notes at the foot and high ones at
// the top, with the part a Music modulator listens to lit; and under it what
// the modulator gives.
class SoundPicture final : public juce::Component, private juce::Timer {
public:
    explicit SoundPicture(MotionProcessor& owner) : processor(owner) {
        setName("Sound picture");
        setInterceptsMouseClicks(false, false);
    }
    ~SoundPicture() override { *cancel = true; }

    static constexpr int height = 92;

    void show(const Modulation& next) {
        const auto changed = shape != next;
        shape = next;
        if (changed) { trace.reset(); }
        listen();
        repaint();
    }

    void visibilityChanged() override {
        if (isVisible()) {
            listen();
            startTimerHz(30);
        } else {
            stopTimer();
        }
    }

    void paint(juce::Graphics& g) override {
        auto area = getLocalBounds().toFloat();
        motion::style::fillWell(g, area);
        juce::Graphics::ScopedSaveState state(g);
        juce::Path round;
        round.addRoundedRectangle(area, motion::style::radiusControl);
        g.reduceClipRegion(round);
        const auto words = [&](const juce::String& text) {
            g.setColour(osci::Colours::textMuted());
            g.setFont(motion::style::caption());
            g.drawFittedText(text, getLocalBounds().reduced(12, 8), juce::Justification::centred, 3, 1.0f);
        };
        if (heard == nullptr) {
            if (!listening) { words("No sound in this project yet. Add a song to see it here."); }
            return;
        }
        auto line = area.removeFromBottom(26);
        const auto& spectrum = *heard->spectrum;
        const auto now = processor.position.load();
        const auto from = now - seconds / 2;
        // Each column a moment, each row a band.
        const auto range = rangeOf(shape.band);
        const auto across = std::max(1, getWidth());
        const juce::Colour ink(0xffb8d4ea);
        juce::Image picture(juce::Image::ARGB, across, static_cast<int>(sound::bandCount), true);
        for (int x = 0; x < across; ++x) {
            const auto frame = static_cast<std::ptrdiff_t>((from + seconds * x / across) * sound::rate);
            if (frame < 0 || frame >= static_cast<std::ptrdiff_t>(spectrum.frames)) { continue; }
            for (std::size_t band = 0; band < sound::bandCount; ++band) {
                // From 40 dB under the song's loud parts up to them.
                const auto level = std::clamp((spectrum.at(static_cast<std::size_t>(frame), band) - loudest + 40) / 40, 0.0f, 1.0f);
                picture.setPixelAt(x, static_cast<int>(sound::bandCount - 1 - band), ink.withAlpha(std::pow(level, 1.5f) * (range.holds(band) ? 1.0f : .34f)));
            }
        }
        g.setImageResamplingQuality(juce::Graphics::lowResamplingQuality);
        g.setOpacity(1);
        g.drawImage(picture, area);
        if (shape.band != ModulationBand::all) {
            // Its part, between two lines.
            std::size_t lowest = sound::bandCount, highest = 0;
            for (std::size_t band = 0; band < sound::bandCount; ++band) {
                if (range.holds(band)) {
                    lowest = std::min(lowest, band);
                    highest = band;
                }
            }
            const auto row = [&](std::size_t band) { return area.getBottom() - area.getHeight() * static_cast<float>(band) / static_cast<float>(sound::bandCount); };
            g.setColour(motion::style::key().withAlpha(.9f));
            g.fillRect(area.withTop(std::round(row(highest + 1))).withHeight(1));
            g.fillRect(area.withTop(std::round(row(lowest)) - 1).withHeight(1));
        }
        g.setColour(juce::Colours::black.withAlpha(.35f));
        g.fillRect(line);
        const auto values = traced();
        if (values != nullptr) {
            juce::Path path;
            for (int x = 0; x <= across; ++x) {
                const auto time = from + seconds * x / across;
                const auto value = time >= 0 ? values->at(time) : 0.0;
                const juce::Point<float> at(static_cast<float>(x), line.getBottom() - 3 - static_cast<float>(value) * (line.getHeight() - 6));
                if (x == 0) { path.startNewSubPath(at); } else { path.lineTo(at); }
            }
            g.setColour(motion::style::key());
            g.strokePath(path, juce::PathStrokeType(1.4f, juce::PathStrokeType::curved));
        }
        if (nothingHits) { words("Nothing hits here"); }
        g.setColour(juce::Colours::white.withAlpha(.8f));
        g.fillRect(juce::Rectangle<float>(static_cast<float>(across) / 2, 0, 1, static_cast<float>(getHeight())));
    }

    static sound::Range rangeOf(ModulationBand band) { return soundRange(band); }

private:
    static constexpr double seconds = 4;

    void timerCallback() override {
        listen();
        const auto now = processor.position.load();
        if (now == shownAt) { return; }
        shownAt = now;
        repaint();
    }

    // What the modulator gives, worked out from what was heard.
    std::shared_ptr<const SoundtrackEnvelope> traced() {
        if (trace == nullptr) {
            trace = musicEnvelope(*heard, shape);
            nothingHits = shape.hits && trace != nullptr && std::all_of(trace->values.begin(), trace->values.end(), [](float value) { return value <= 0; });
        }
        return trace;
    }

    // Whether two versions of a project share everything that makes its sound:
    // an edit copies only the tracks it changes.
    static bool soundsTheSame(const Project& a, const Project& b) {
        if (a.duration != b.duration || a.bpm != b.bpm || a.tempoChanges != b.tempoChanges || a.definitions != b.definitions || a.assets != b.assets) { return false; }
        const auto heardIn = [](const Project& project) {
            std::vector<const Track*> tracks;
            for (const auto& track : project.tracks) {
                // A clip of another composition brings its sound with it.
                if (track.kind == TrackKind::audio || !project.definitions.empty()) { tracks.push_back(&track); }
            }
            return tracks;
        };
        return heardIn(a) == heardIn(b);
    }

    // Hears the soundtrack again once the project has changed, and then only
    // if its sound has: off the message thread, one at a time.
    void listen() {
        if (!isShowing() || listening) { return; }
        const auto revision = std::pair(processor.document.generation(), processor.document.revision());
        if (revision == heardRevision) { return; }
        heardRevision = revision;
        const auto& project = processor.document.project();
        if (heardProject != nullptr && soundsTheSame(*heardProject, project)) { return; }
        // Kept, so what an edit left as it was can be told by where it is.
        heardProject = std::make_shared<const Project>(project);
        const auto hasSound = std::any_of(project.tracks.begin(), project.tracks.end(), [](const auto& track) { return track.kind == TrackKind::audio && !track.clips.empty(); });
        if (!hasSound && project.definitions.empty()) {
            heard.reset();
            trace.reset();
            repaint();
            return;
        }
        listening = true;
        const juce::Component::SafePointer<SoundPicture> owner(this);
        const auto started = juce::Thread::launch([owner, stop = cancel, project = heardProject] {
            const PreparedSoundtrack soundtrack(*project, stop.get());
            auto made = std::make_shared<SoundtrackEnvelopes>(everythingHeard(project->duration, [&soundtrack](double time) { return soundtrack.sample(time); }, stop.get()));
            // All but its loudest hundredth: one crash would dim the rest.
            float loud = 0;
            if (made->spectrum != nullptr && !made->spectrum->empty()) {
                auto levels = made->spectrum->levels;
                const auto at = levels.begin() + static_cast<std::ptrdiff_t>(levels.size() * 99 / 100);
                std::nth_element(levels.begin(), at, levels.end());
                loud = *at;
            }
            juce::MessageManager::callAsync([owner, stop, made, loud] {
                if (*stop || owner == nullptr) { return; }
                owner->listening = false;
                owner->heard = made->spectrum != nullptr && !made->spectrum->empty() ? made : nullptr;
                owner->trace.reset();
                owner->loudest = loud;
                owner->repaint();
            });
        });
        if (!started) { listening = false; }
    }

    MotionProcessor& processor;
    Modulation shape;
    std::shared_ptr<std::atomic<bool>> cancel = std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<const Project> heardProject;
    std::shared_ptr<const SoundtrackEnvelopes> heard;
    std::shared_ptr<const SoundtrackEnvelope> trace;
    std::pair<std::uint64_t, std::uint64_t> heardRevision {~std::uint64_t {0}, 0};
    bool listening = false, nothingHits = false;
    float loudest = 0;
    double shownAt = -1;
};
}
