#pragma once

#include "../MotionProcessor.h"
#include "Chip.h"
#include "DocumentMenu.h"
#include "../model/ModulationGraph.h"
#include "MotionIcons.h"
#include "ScrubField.h"
#include "FormControls.h"
#include "SoundPicture.h"
#include "LibraryCard.h"

namespace motion::ui {
inline constexpr PropertySpec rateHzSpec {"rate", "Rate", "", "", 0.001, 1000, 1, .01, 3, " Hz"};
inline constexpr PropertySpec beatsSpec {"beats", "Beats", "", "", 0.0625, 64, 1, .25, 3, " beats"};
inline constexpr PropertySpec phaseSpec {"phase", "Phase", "", "", 0, 360, 0, 1, 1, "\xc2\xb0"};
inline constexpr PropertySpec sensitivitySpec {"sensitivity", "Sensitivity", "", "", 0, 100, 50, 1, 0, "%"};
inline constexpr PropertySpec fallSpec {"fall", "Fall", "", "", .02, 10, .28, .01, 2, "s"};
inline constexpr PropertySpec seedSpec {"seed", "Seed", "", "", 0, 4294967295.0, 0, 1, 0, ""};
inline constexpr PropertySpec amountSpec {"amount", "Amount", "", "", -unbounded, unbounded, 1, .01, 3, ""};
inline constexpr PropertySpec delaySpec {"delay", "Delay", "", "", -3600, 3600, 0, .01, 3, "s"};

// A labelled scrub row; owners set the spec and callbacks.
struct LabelledScrub {
    juce::Label label;
    motion::ui::ScrubField field;
    void setup(juce::Component& owner, const juce::String& text, const juce::String& name, const PropertySpec& spec);
    void setVisible(bool visible) { label.setVisible(visible); field.setVisible(visible); }
    void layout(juce::Rectangle<int>& area);
};

// One modulator route, seen from either end: what it connects to above its
// amount, add or multiply, and removal. Rows are reused as routes change, so
// owners call show() rather than rebuilding them.
class RouteRow final : public juce::Component {
public:
    static constexpr int height = style::controlHeight * 2;

    RouteRow(Document& document, std::function<void(const juce::Result&)> report);
    // `text` names the route's other end: its target, or its modulator.
    void show(const ModulationRoute& value, const juce::String& text);
    bool isEditing() const { return amount.isEditing(); }
    void resized() override;

    // Shows `routes` in `rows`, reusing rows in order and adding or removing
    // the difference.
    static void showAll(std::vector<std::unique_ptr<RouteRow>>& rows, juce::Component& parent, const std::vector<std::pair<ModulationRoute, juce::String>>& routes, Document& document, const std::function<void(const juce::Result&)>& report);

private:
    PropertySpec amountShown = amountSpec;
    void apply(double value, ModulationMode next);

    Document& document;
    std::function<void(const juce::Result&)> report;
    ModulationRoute route;
    juce::Label label;
    motion::ui::ScrubField amount;
    // Both modes in view, in words, so neither reads as "add another" or
    // as a second close button.
    motion::ui::SegmentedControl mode {"Route mode", {"Add", "Scale"}};
    osci::CloseButton remove {"Remove route"};
};
}

namespace motion::ui {
// What a modulator does, drawn: two cycles of its wave, or the soundtrack's
// loudness. Shared by the cards and the shape picker.
inline void paintModulatorShape(juce::Graphics& g, const Modulator& modulator, juce::Rectangle<float> area, juce::Colour colour, float stroke = 1.4f) {
    juce::Path path;
    const auto point = [&](double x, double y) { return juce::Point<float>(area.getX() + static_cast<float>(x) * area.getWidth(), area.getCentreY() - static_cast<float>(y) * area.getHeight() * .5f); };
    if (modulator.shape.waveform == ModulationWaveform::soundtrack && modulator.shape.follows == MusicFollows::steps) {
        // Steps: up a stair at each hit.
        constexpr std::array<double, 4> stairs {.14, .4, .56, .84};
        path.startNewSubPath(point(0, -.9));
        for (std::size_t stair = 0; stair < stairs.size(); ++stair) {
            path.lineTo(point(stairs[stair], -.9 + .45 * static_cast<double>(stair)));
            path.lineTo(point(stairs[stair] + .02, -.9 + .45 * static_cast<double>(stair + 1)));
        }
        path.lineTo(point(1, .9));
    } else if (modulator.shape.waveform == ModulationWaveform::soundtrack && modulator.shape.follows == MusicFollows::hits) {
        // Hits: up at once, and away.
        path.startNewSubPath(point(0, -.9));
        for (const auto at : {.12, .42, .74}) {
            path.lineTo(point(at, -.9));
            for (int step = 0; step <= 8; ++step) {
                const auto gone = step / 8.0;
                path.lineTo(point(at + .22 * gone, -.9 + 1.8 * (1 - gone) * (1 - gone)));
            }
        }
        path.lineTo(point(1, -.9));
    } else if (modulator.shape.waveform == ModulationWaveform::soundtrack) {
        // Loudness: a level that follows the music, slower for the bass and
        // quicker for the highs.
        Modulation shape;
        shape.waveform = ModulationWaveform::noiseSmooth;
        shape.seed = 7;
        constexpr std::array<double, 4> bumps {6, 3.5, 8, 13};
        const auto cycles = bumps[static_cast<std::size_t>(modulator.shape.band)];
        const auto steps = static_cast<int>(std::ceil(cycles * 8));
        for (int step = 0; step <= steps; ++step) {
            const auto x = static_cast<double>(step) / steps;
            const auto y = -.9 + 1.7 * std::abs(shape.atCycles(x * cycles)) * (.6 + .4 * std::sin(x * 3.1));
            if (step == 0) { path.startNewSubPath(point(x, y)); } else { path.lineTo(point(x, y)); }
        }
    } else {
        auto shape = modulator.shape;
        shape.phase = 0;
        // Random ones over more cycles, so they read as random, and spread
        // to the height like the rest (a few values seldom reach it).
        const auto random = shape.waveform == ModulationWaveform::noiseSmooth || shape.waveform == ModulationWaveform::noiseHold;
        const auto cycles = random ? 6.0 : 2.0;
        const auto steps = static_cast<int>(area.getWidth());
        std::vector<double> values;
        for (int step = 0; step <= steps; ++step) { values.push_back(shape.atCycles(static_cast<double>(step) / steps * cycles)); }
        const auto [low, high] = std::minmax_element(values.begin(), values.end());
        const auto fit = [&](double value) { return random && *high - *low > 1.0e-6 ? (value - *low) / (*high - *low) * 2 - 1 : value; };
        for (int step = 0; step <= steps; ++step) {
            const auto x = static_cast<double>(step) / steps;
            const auto y = fit(values[static_cast<std::size_t>(step)]) * .9;
            if (step == 0) { path.startNewSubPath(point(x, y)); } else { path.lineTo(point(x, y)); }
        }
    }
    g.setColour(colour);
    g.strokePath(path, juce::PathStrokeType(stroke, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

inline juce::String modulatorKindName(const Modulator& modulator) {
    if (modulator.shape.waveform == ModulationWaveform::soundtrack) {
        const juce::String band(modulationBandNames[static_cast<std::size_t>(modulator.shape.band)]);
        const auto all = modulator.shape.band == ModulationBand::all;
        if (modulator.shape.follows == MusicFollows::hits) { return all ? juce::String("Hits") : band + " hits"; }
        if (modulator.shape.follows == MusicFollows::steps) { return all ? juce::String("Steps") : band + " steps"; }
        return all ? juce::String("Loudness") : band;
    }
    if (modulator.shape.waveform == ModulationWaveform::noiseSmooth || modulator.shape.waveform == ModulationWaveform::noiseHold) { return "Random"; }
    return "LFO";
}

// The name of the one track of sound it listens to, or nothing for all of it.
// One named for its file goes without its ".wav".
inline juce::String trackListenedTo(const Project& project, const Modulation& shape) {
    if (shape.waveform != ModulationWaveform::soundtrack || shape.track == 0) { return {}; }
    const auto tracks = audioTracks(project);
    const auto found = std::find_if(tracks.begin(), tracks.end(), [&shape](const auto& item) { return item.first == shape.track; });
    if (found == tracks.end()) { return {}; }
    const juce::String named(found->second);
    const auto dot = named.lastIndexOfChar('.');
    return (dot > 0 && osci::files::isAudio(named.substring(dot)) ? named.substring(0, dot) : named).substring(0, 40);
}

// How long what follows the music takes to fall to begin with: loudness
// gently, so what it moves doesn't tremble; a hit quickly.
inline double startingFall(MusicFollows follows) { return follows == MusicFollows::loudness ? .6 : .28; }

// A new modulator of `waveform`, named for its kind and numbered past the
// project's others ("LFO 2").
// The name a modulator starts with, numbered after the first of it; one that
// listens to one track is named for that.
inline std::string startingName(const Project& project, const Modulator& modulator) {
    const auto taken = [&](const std::string& name) { return std::any_of(project.modulators.begin(), project.modulators.end(), [&](const auto& item) { return item.id != modulator.id && item.name == name; }); };
    const auto track = trackListenedTo(project, modulator.shape);
    const auto base = track.isNotEmpty() ? track.toStdString() : modulatorKindName(modulator).toStdString();
    if (track.isNotEmpty() && !taken(base)) { return base; }
    for (int number = track.isNotEmpty() ? 2 : 1;; ++number) {
        const auto name = base + " " + std::to_string(number);
        if (!taken(name)) { return name; }
    }
}
// Whether it still has such a name, rather than one it was given.
inline bool hasStartingName(const Project& project, const Modulator& modulator) {
    const auto track = trackListenedTo(project, modulator.shape);
    const juce::String name(modulator.name), base = track.isNotEmpty() ? track : modulatorKindName(modulator);
    return (track.isNotEmpty() && name == base) || (name.startsWith(base + " ") && name.substring(base.length() + 1).containsOnly("0123456789"));
}

inline Modulator newModulator(const Project& project, ModulationWaveform waveform, MusicFollows follows = MusicFollows::loudness) {
    Modulator modulator;
    modulator.shape.waveform = waveform;
    modulator.shape.follows = follows;
    modulator.shape.fall = startingFall(follows);
    modulator.name = startingName(project, modulator);
    return modulator;
}

// Sets a clip's bursts of particles off at the hits of `track` (0: all the
// music). One already set off listens to that instead.
inline juce::Result burstWithMusic(Document& document, Id clip, Id track) {
    const auto& project = document.project();
    const auto* found = findClip(project, clip);
    if (found == nullptr) { return juce::Result::fail("The clip no longer exists."); }
    const auto already = burstsSetOffBy(project, *found);
    auto modulator = already.empty() ? newModulator(project, ModulationWaveform::soundtrack, MusicFollows::hits) : *already.front();
    const auto unnamed = already.empty() || hasStartingName(project, modulator);
    if (!already.empty() && modulator.shape.track == track) { return juce::Result::ok(); }
    modulator.shape.track = track;
    if (unnamed) { modulator.name = startingName(project, modulator); }
    return already.empty() ? document.burstWithMusic(clip, modulator) : document.setModulator(modulator);
}
}

// Library tab: the composition's shared modulators as cards, the selected one
// edited below with what it drives. Routes are made from a property's Graph.
class MotionModulatorLibrary final : public juce::Component, private juce::ChangeListener {
public:
    explicit MotionModulatorLibrary(MotionProcessor& owner);
    ~MotionModulatorLibrary() override { processor.document.removeChangeListener(this); }

    std::function<void(const juce::String&)> onError;
    void select(motion::Id id) {
        // A rename under way is finished first, on the modulator it began on.
        if (id != selected && name.isBeingEdited()) { name.hideEditor(false); }
        selected = id;
        refresh();
    }
    // Selects a modulator shown from elsewhere (Orbit, search, a property's
    // modulation) and scrolls its settings into view.
    void reveal(motion::Id id);

    void refresh();
    // Adds a modulator of a kind (a sine unless asked), selected and named for it.
    void add(motion::ModulationWaveform waveform = motion::ModulationWaveform::sine, motion::MusicFollows follows = motion::MusicFollows::loudness);
    // LFO, Random or Music, under its button.
    void showAddMenu();
    // Its kinds as the shape buttons name them.
    struct Kind { const char* name; motion::ModulationWaveform waveform; };
    static const std::array<Kind, 7>& kinds();

    void resized() override;
    void paint(juce::Graphics& g) override { g.fillAll(osci::Colours::surface()); }

private:
    // The modulator as a library card: its wave, its name and how much it
    // drives.
    class Card final : public motion::ui::LibraryCard {
    public:
        Card(MotionModulatorLibrary& library, const motion::Modulator& value, int routeCount);
        motion::Id id() const { return modulator.id; }
        void mouseDown(const juce::MouseEvent&) override { owner.select(modulator.id); }
        // Dragging the card onto a property in Properties routes it there.
        void mouseDrag(const juce::MouseEvent& event) override;
    private:
        void paintPicture(juce::Graphics& g, juce::Rectangle<float> well, float lit) override;
        MotionModulatorLibrary& owner;
        motion::Modulator modulator;
    };
    // One oscillator shape, drawn.
    class ShapeButton final : public juce::Button {
    public:
        ShapeButton(const juce::String& text, motion::ModulationWaveform waveform);
        void buttonStateChanged() override;
        // Laid out again while under the pointer: the ring follows.
        void moved() override {
            if (pointed && onHover) { onHover(*this, true); }
        }
        void paintButton(juce::Graphics& g, bool highlighted, bool down) override;
        // Music's picture: its loudness, its hits or its steps.
        void showFollowing(motion::MusicFollows follows) {
            if (shape.shape.follows == follows) { return; }
            shape.shape.follows = follows;
            repaint();
        }
        std::function<void(ShapeButton&, bool)> onHover;
    private:
        bool pointed = false;
        motion::Modulator shape;
        motion::style::Fade fade {*this};
    };
    const motion::Modulator* current() const;
    static std::size_t kindIndex(const motion::Modulator& modulator);
    void setKind(std::size_t index);
    // Changing the kind or band renames a modulator that still has its
    // default name ("Loudness 2" becomes "Bass 2").
    void reshape(const std::function<void(motion::Modulator&)>& update);
    void change(const std::function<void(motion::Modulator&)>& update);
    void bind(motion::ui::LabelledScrub& row, std::function<void(motion::Modulator&, double)> apply);
    void report(const juce::Result& result) {
        if (result.failed() && onError) { onError(result.getErrorMessage()); }
    }
    void showRoutes();
    void changeListenerCallback(juce::ChangeBroadcaster*) override;
    // The selected modulator's output over two cycles, above its settings.
    class Content final : public juce::Component {
    public:
        explicit Content(MotionModulatorLibrary& library) : owner(library) { lens.repaintOnlyItsArea(); }
        void paint(juce::Graphics& g) override;
        // The shapes share the Scene tools' ring, gliding between them.
        void paintOverChildren(juce::Graphics& g) override {
            if (lens.alpha() > 0.0f) { motion::style::paintLens(g, lens.bounds(), lens.alpha()); }
        }
        // More slides what is below it down as it opens.
        motion::style::Unfold unfold {*this};
        // Between shapes it waits over the gaps, fading once the pointer
        // leaves them all.
        void pointerOn(juce::Component& shape, bool over) {
            if (over) {
                hovered = &shape;
                lens.aim(shape.getBounds().toFloat());
            } else if (hovered == &shape) {
                hovered = nullptr;
                juce::Rectangle<int> shapes;
                for (auto* child : getChildren()) {
                    if (child->isVisible() && dynamic_cast<ShapeButton*>(child) != nullptr) { shapes = shapes.isEmpty() ? child->getBounds() : shapes.getUnion(child->getBounds()); }
                }
                lens.leave(shapes);
            }
        }
    private:
        osci::Glide lens {*this};
        juce::Component* hovered = nullptr;
        MotionModulatorLibrary& owner;
    };

    MotionProcessor& processor;
    motion::Id selected = 0;
    osci::ScrollFadeViewport viewport;
    Content content {*this};
    juce::TextButton addButton;
    juce::Label emptyHint;
    motion::icons::Button remove {"Delete modulator", motion::icons::Icon::trash};
    std::array<std::unique_ptr<ShapeButton>, 7> shapes;
    std::vector<std::pair<motion::Modulator, int>> listedCards;
    motion::style::Disclosure more {"More modulator settings"};
    bool showMore = false;
    motion::ui::Chip hertz {"Hz"}, beatsChip {"Beats"};
    // How loud the music is, or where it hits; which part of it; and what
    // that part sounds like.
    // Which track of sound it listens to, once there is a choice.
    juce::Label listensTitle;
    juce::ComboBox listensTo;
    std::vector<std::pair<motion::Id, std::string>> listed;
    motion::ui::SegmentedControl follows {"Music follows", {"Loudness", "Hits", "Steps"}};
    motion::ui::SoundPicture sound {processor};
    motion::ui::SegmentedControl band {"Soundtrack band", juce::StringArray(motion::modulationBandNames.data(), static_cast<int>(motion::modulationBandNames.size()))};
    juce::Label name, routesTitle, routesHint;
    motion::ui::LabelledScrub rate, phase, seed, sensitivity, fall;
    std::vector<std::unique_ptr<Card>> cards;
    std::vector<std::unique_ptr<motion::ui::RouteRow>> routes;
    juce::Rectangle<int> previewArea;
    int separatorY = 0;
};

// Graph column: modulators routed into the selected property, and its link.
class MotionRoutingPanel final : public juce::Component, private juce::ChangeListener {
public:
    explicit MotionRoutingPanel(MotionProcessor& owner);
    ~MotionRoutingPanel() override { processor.document.removeChangeListener(this); }

    std::function<void(const juce::String&)> onError;

    void setTarget(motion::Id id, std::string property);
    void refresh();
    int preferredHeight() const;
    void resized() override;
    void paint(juce::Graphics& g) override;

private:
    void showModulateMenu();
    void showLinkMenu();
    void report(const juce::Result& result) {
        if (result.failed() && onError) { onError(result.getErrorMessage()); }
    }
    void changeListenerCallback(juce::ChangeBroadcaster*) override;

public:
    std::function<void()> onLayoutChanged;

private:
    MotionProcessor& processor;
    motion::Id targetId = 0;
    std::string propertyName;
    juce::TextButton modulate, link, unlink;
    juce::Label linkSource;
    motion::ui::LabelledScrub scale, offset, delay;
    std::vector<std::unique_ptr<motion::ui::RouteRow>> rows;
    std::vector<std::pair<motion::Id, std::string>> choices;
    static constexpr int headerHeight = 26;
};
