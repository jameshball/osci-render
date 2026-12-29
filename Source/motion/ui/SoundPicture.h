#pragma once

#include <JuceHeader.h>
#include <optional>
#include "MotionStyle.h"
#include "../MotionProcessor.h"
#include "../render/HeardSoundtrack.h"

namespace motion::ui {
// The soundtrack about the playhead, low notes at the foot and high ones at
// the top, with the part a Music modulator listens to lit; and under it what
// the modulator gives. While a live sound is on under the playhead it is that,
// going by: now is at the right.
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
        // Another track is another sound to hear, in the same project.
        if (shape.track != next.track) { heardRevision = notHeard; }
        shape = next;
        if (changed) { trace.reset(); }
        listen();
        repaint();
    }

    void visibilityChanged() override {
        if (isVisible()) {
            listen();
            startTimerHz(60);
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
        const auto live = processor.soundInputs().heardAt(processor.position.load(), shape.track);
        if (live.has_value()) {
            paintLive(g, area, *live);
            return;
        }
        if (heard == nullptr) {
            if (listening) { return; }
            if (processor.soundInputs().anyOn(shape.track)) {
                words("This shows live sound while it's on, and the playhead is over its clip.");
                return;
            }
            words(hasSound(processor.document.project()) ? "Nothing to hear: it's muted, or there's nothing on its track."
                : hasSound(processor.document.mainProject()) ? "The song is outside this composition, so what follows it only moves in the main one."
                                                              : "No song or live sound in this project yet. Add one to see it here.");
            return;
        }
        auto line = area.removeFromBottom(26);
        const auto& spectrum = *heard->spectrum;
        const auto now = processor.position.load();
        const auto from = now - seconds / 2;
        const auto across = std::max(1, getWidth());
        const Columns columns {from * sound::rate, across};
        paintBands(g, area, columns, loudest, [&spectrum](std::int64_t frame, std::size_t band) {
            return frame >= 0 && frame < static_cast<std::int64_t>(spectrum.frames) ? std::optional(spectrum.at(static_cast<std::size_t>(frame), band)) : std::nullopt;
        });
        g.setColour(juce::Colours::black.withAlpha(.35f));
        g.fillRect(line);
        const auto values = traced();
        if (values != nullptr && !nothingHits) {
            // Steps only go up: as far as they do in view, from the foot.
            const auto steps = shape.follows == MusicFollows::steps;
            const auto foot = steps && from >= 0 ? values->at(from) : 0.0;
            const auto climb = steps ? std::max(1.0, values->at(from + seconds) - foot) : 1.0;
            paintLine(g, line, columns, foot, climb, [&values](std::int64_t first, std::int64_t last) {
                auto value = 0.0;
                for (auto frame = std::max<std::int64_t>(0, first); frame < last; ++frame) { value = std::max(value, values->at(static_cast<double>(frame) / sound::rate)); }
                return value;
            });
        }
        g.setColour(juce::Colours::white.withAlpha(.8f));
        g.fillRect(juce::Rectangle<float>(static_cast<float>(across) / 2, 0, 1, nothingHits ? area.getBottom() : static_cast<float>(getHeight())));
        if (nothingHits) {
            // Where its line would be.
            g.setColour(osci::Colours::textMuted());
            g.setFont(motion::style::caption());
            g.drawText("Nothing hits here", line, juce::Justification::centred);
        }
    }

private:
    static constexpr double seconds = 4;

    // The steps of the sound that each column stands for. A column is always the
    // same ones, wherever it has got to: they are moved along whole, so nothing
    // in them changes as it goes.
    struct Columns {
        // The step at the left edge.
        double left;
        int across;
        double each() const { return seconds * sound::rate / across; }
        std::int64_t first() const { return static_cast<std::int64_t>(std::floor(left / each())); }
        std::int64_t start(std::int64_t column) const { return static_cast<std::int64_t>(std::ceil(static_cast<double>(column) * each())); }
        float x(std::int64_t column) const { return static_cast<float>(static_cast<double>(column) - left / each()); }
    };
    // Low notes at the foot and high ones at the top, `level` in dB, from 40
    // under `top` up to it.
    template <typename Level>
    void paintBands(juce::Graphics& g, juce::Rectangle<float> area, const Columns& columns, float top, Level&& level) const {
        // Worked out for every pixel each time: from a table, as that adds up.
        static const auto brightness = [] {
            std::array<float, 256> values {};
            for (std::size_t index = 0; index < values.size(); ++index) { values[index] = std::pow(static_cast<float>(index) / 255, 1.5f); }
            return values;
        }();
        const auto range = soundRange(shape.band);
        const auto ink = motion::style::motionPath();
        const auto wide = columns.across + 2;
        juce::Image picture(juce::Image::ARGB, wide, static_cast<int>(sound::bandCount), true);
        {
            // Open all along, rather than for each point of it; closed before it's drawn.
            juce::Image::BitmapData pixels(picture, juce::Image::BitmapData::readWrite);
            std::array<float, sound::bandCount> strengths;
            for (std::size_t band = 0; band < strengths.size(); ++band) { strengths[band] = range.holds(band) ? 1.0f : .34f; }
            for (int x = 0; x < wide; ++x) {
                const auto step = columns.start(columns.first() + x);
                for (std::size_t band = 0; band < sound::bandCount; ++band) {
                    const auto then = level(step, band);
                    if (!then.has_value()) { break; }
                    const auto share = std::clamp((*then - top + 40) / 40, 0.0f, 1.0f);
                    pixels.setPixelColour(x, static_cast<int>(sound::bandCount - 1 - band), ink.withAlpha(brightness[static_cast<std::size_t>(share * 255)] * strengths[band]));
                }
            }
        }
        g.setImageResamplingQuality(juce::Graphics::lowResamplingQuality);
        g.setOpacity(1);
        g.drawImage(picture, area.withX(area.getX() + columns.x(columns.first())).withWidth(static_cast<float>(wide)));
        paintPart(g, area, range);
    }
    // What it gives, each column as high as the `most` in it: a hit can come and
    // go between two pixels.
    template <typename Most>
    static void paintLine(juce::Graphics& g, juce::Rectangle<float> line, const Columns& columns, double foot, double climb, Most&& most) {
        juce::Path path;
        const auto start = columns.first() - 1;
        for (auto column = start; column <= columns.first() + columns.across + 1; ++column) {
            const auto value = std::max(0.0, (most(columns.start(column), columns.start(column + 1)) - foot) / climb);
            const juce::Point<float> at(line.getX() + columns.x(column), line.getBottom() - 3 - static_cast<float>(value) * (line.getHeight() - 6));
            if (column == start) { path.startNewSubPath(at); } else { path.lineTo(at); }
        }
        g.setColour(motion::style::key());
        g.strokePath(path, juce::PathStrokeType(1.4f, juce::PathStrokeType::curved));
    }

    void paintLive(juce::Graphics& g, juce::Rectangle<float> area, const LiveSoundController::Heard& live) {
        auto line = area.removeFromBottom(26);
        const auto levels = live.ears->levels(shape);
        // The sound comes a block at a time; it goes by evenly, as far behind
        // as the latest of them has been.
        const auto clock = juce::Time::getMillisecondCounterHiRes() / 1000;
        if (levels->heard()) { behind = std::max(clock - levels->latest(), behind - .0002); }
        const auto newest = levels->heard() ? static_cast<double>(levels->reached()) - std::max(0.0, levels->latest() - (clock - behind)) * sound::rate : static_cast<double>(live.bands->reached());
        const Columns columns {newest - seconds * sound::rate, std::max(1, getWidth())};
        const auto reached = static_cast<std::int64_t>(live.bands->reached());
        paintBands(g, area, columns, live.bands->loudest(), [&live, reached](std::int64_t step, std::size_t band) {
            return step >= 0 && step < reached ? live.bands->at(static_cast<std::size_t>(reached - 1 - step), band) : std::nullopt;
        });
        g.setColour(juce::Colours::black.withAlpha(.35f));
        g.fillRect(line);
        const auto steps = shape.follows == MusicFollows::steps;
        const auto most = [&levels](std::int64_t first, std::int64_t last) { return last > 0 ? levels->most(static_cast<std::uint64_t>(std::max<std::int64_t>(0, first)), static_cast<std::uint64_t>(last)) : 0.0; };
        const auto now = levels->ago(0), foot = steps ? levels->ago(seconds) : 0.0;
        paintLine(g, line, columns, foot, steps ? std::max(1.0, now - foot) : 1.0, [&, newestStep = static_cast<std::int64_t>(levels->reached())](std::int64_t first, std::int64_t last) {
            // Past the newest, as it is now.
            return first >= newestStep ? now : most(first, last);
        });
    }
    // The part it listens to, between two lines.
    void paintPart(juce::Graphics& g, juce::Rectangle<float> area, const sound::Range& range) const {
        if (shape.band == ModulationBand::all) { return; }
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

    void timerCallback() override {
        listen();
        const auto now = processor.position.load();
        const auto live = processor.soundInputs().heardAt(now, shape.track).has_value();
        // Once more as it stops, to go back to the song.
        if (now == shownAt && !live && !wasLive) { return; }
        wasLive = live;
        shownAt = now;
        repaint();
    }

    // What the modulator gives, worked out from what was heard.
    std::shared_ptr<const SoundtrackEnvelope> traced() {
        if (trace == nullptr) {
            trace = musicEnvelope(*heard, shape);
            nothingHits = shape.follows != MusicFollows::loudness && trace != nullptr && std::all_of(trace->values.begin(), trace->values.end(), [](float value) { return value <= 0; });
        }
        return trace;
    }

    // Hears the soundtrack again once the project has changed, and then only
    // if its sound has: off the message thread, one at a time.
    void listen() {
        if (!isShowing() || listening) { return; }
        const auto revision = std::pair(processor.document.generation(), processor.document.revision());
        if (revision == heardRevision) { return; }
        heardRevision = revision;
        const auto& project = processor.document.project();
        const PreparedSoundtrack playing(project, nullptr, shape.track);
        const auto sounds = std::pair(playing.fingerprint(), project.duration);
        if (sounds == heardSound) { return; }
        heardSound = sounds;
        if (!hasSound(project)) {
            heard.reset();
            trace.reset();
            repaint();
            return;
        }
        listening = true;
        const juce::Component::SafePointer<SoundPicture> owner(this);
        const auto started = juce::Thread::launch([owner, stop = cancel, project = std::make_shared<const Project>(project), track = shape.track] {
            const PreparedSoundtrack soundtrack(*project, stop.get(), track);
            auto made = std::make_shared<SoundtrackEnvelopes>(everythingHeard(soundtrack, project->duration, stop.get()));
            // All but its loudest hundredth: one crash would dim the rest.
            float loud = 0;
            if (made->spectrum != nullptr && !made->spectrum->empty()) {
                auto levels = made->spectrum->levels;
                const auto at = levels.begin() + static_cast<std::ptrdiff_t>(levels.size() * 99 / 100);
                std::nth_element(levels.begin(), at, levels.end());
                // Nearly all of it silent: its loudest moment, then.
                const auto level = *at > 0 ? *at : *std::max_element(levels.begin(), levels.end());
                loud = level * (sound::Spectrum::span / 65535);
            }
            juce::MessageManager::callAsync([owner, stop, made, loud] {
                if (*stop || owner == nullptr) { return; }
                owner->listening = false;
                // Silence has no loud parts for the rest to be beside.
                owner->heard = made->spectrum != nullptr && !made->spectrum->empty() && loud > 0 ? made : nullptr;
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
    std::pair<std::uint64_t, double> heardSound {0, -1};
    std::shared_ptr<const SoundtrackEnvelopes> heard;
    std::shared_ptr<const SoundtrackEnvelope> trace;
    static constexpr std::pair<std::uint64_t, std::uint64_t> notHeard {~std::uint64_t {0}, 0};
    std::pair<std::uint64_t, std::uint64_t> heardRevision = notHeard;
    bool listening = false, nothingHits = false, wasLive = false;
    float loudest = 0;
    double shownAt = -1, behind = 0;
};
}
