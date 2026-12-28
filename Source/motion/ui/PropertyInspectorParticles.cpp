#include "PropertyInspector.h"
#include "DocumentMenu.h"
#include "ModulatorPanels.h"

// What Properties shows of a clip of particles: how they come out, what sets
// them off, what each is drawn as, and only the settings that do something.

MotionPropertyInspector::ListRow::ListRow(const juce::String& name, const juce::String& tooltip) {
    // The list has the name: what looks for it by that finds the list.
    setName(name + " row");
    list.setName(name);
    list.setTitle(name);
    list.setTooltip(tooltip);
    list.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(list);
}
void MotionPropertyInspector::ListRow::paint(juce::Graphics& g) {
    g.setFont(motion::style::caption());
    g.setColour(osci::Colours::textMuted());
    g.drawText(list.getName(), getLocalBounds(), juce::Justification::centredLeft);
}
void MotionPropertyInspector::ListRow::resized() {
    const motion::style::PropertyGrid grid(getWidth());
    list.setBounds(getLocalBounds().withLeft(grid.column + motion::style::gap).withRight(grid.value + grid.column));
}

void MotionPropertyInspector::addParticleChoices() {
    using motion::particles::Way;
    using motion::ui::pictures::particlePicture;
    wayTiles = std::make_unique<motion::ui::TileGrid>("Particles", std::vector<motion::ui::TileGrid::Choice> {
        {"Burst", "All at once, from a point", particlePicture(Way::burst)},
        {"Jet", "Steadily, from a point", particlePicture(Way::jet)},
        {"Fall", "Steadily down, through an area", particlePicture(Way::fall)},
        {"Drift", "Hanging about in an area", particlePicture(Way::drift)}}, 4, motion::ui::TileGrid::Look::pictures, true);
    wayTiles->setCompact(46, 0, 0);
    wayTiles->onClick = [this](std::size_t index) { processor.document.setParticleWay(target, static_cast<Way>(index)); };
    auto note = motion::icons::path(motion::icons::Icon::note);
    note.applyTransform(note.getTransformToScaleToFit(-.8f, -.8f, 1.6f, 1.6f, true));
    whenTiles = std::make_unique<motion::ui::TileGrid>("Bursts", std::vector<motion::ui::TileGrid::Choice> {
        {"Once", "As the clip starts", particlePicture(Way::burst)},
        {"With the music", "At each of the music's hits", {note, {}, true}}}, 2, motion::ui::TileGrid::Look::chips, true);
    whenTiles->onClick = [this](std::size_t index) {
        if (index == 1) {
            burstWithMusic();
            return;
        }
        const auto* clip = motion::findClip(processor.document.project(), target);
        if (clip != nullptr && !motion::burstsSetOffBy(processor.document.project(), *clip).empty()) { processor.document.burstOnce(target); }
    };
    outTiles = std::make_unique<motion::ui::TileGrid>("Come out", std::vector<motion::ui::TileGrid::Choice> {
        {"Where each ends", "All at once, where each of those lands or goes out", particlePicture(Way::burst)},
        {"All along its way", "Steadily, along the way each of those goes", particlePicture(Way::jet)}}, 2, motion::ui::TileGrid::Look::chips, true);
    outTiles->onClick = [this](std::size_t index) { processor.document.setParticleWay(target, index == 0 ? Way::burst : Way::jet); };
    lookList = std::make_unique<ListRow>("Drawn as", "What each one is drawn as");
    lookList->list.addItemList(juce::StringArray(motion::particles::lookLabels.data(), firstFigure), 1);
    lookList->list.onChange = [this] {
        const auto id = lookList->list.getSelectedId();
        if (id > firstFigure) {
            processor.document.setParticlesDrawnAs(target, figures[static_cast<std::size_t>(id - firstFigure - 1)]);
        } else {
            processor.document.setParticleLook(target, static_cast<motion::particles::Look>(id - 1));
        }
    };
    sourceList = std::make_unique<ListRow>("Come out of", "A drawing for these to come off the lines of, or other particles for them to come out of");
    sourceList->list.onChange = [this] {
        const auto index = sourceList->list.getSelectedItemIndex();
        if (index >= 0 && index < static_cast<int>(sources.size())) { processor.document.setParticleSource(target, sources[static_cast<std::size_t>(index)]); }
    };
    for (auto* child : std::initializer_list<juce::Component*> {wayTiles.get(), whenTiles.get(), outTiles.get(), lookList.get(), sourceList.get()}) { content.addAndMakeVisible(child); }
}

// One song: it follows that. Several tracks of sound: which. None: one is chosen first.
void MotionPropertyInspector::burstWithMusic() {
    const auto& document = processor.document;
    const auto tracks = motion::audioTracks(document.project());
    if (tracks.empty()) {
        if (onMusicWanted) { onMusicWanted(target); }
        return;
    }
    const auto burst = [this](motion::Id particles, motion::Id track) {
        motion::ui::burstWithMusic(processor.document, particles, track);
        if (motion::onlyLiveSound(processor.document.project(), track) && onBurstsWait) { onBurstsWait(); }
    };
    if (tracks.size() == 1) {
        burst(target, 0);
        return;
    }
    const auto* clip = motion::findClip(document.project(), target);
    if (clip == nullptr) { return; }
    const auto setOff = motion::burstsSetOffBy(document.project(), *clip);
    const auto now = setOff.empty() ? std::nullopt : std::optional(setOff.front()->shape.track);
    juce::PopupMenu menu;
    menu.addItem(1, "All the music", true, now == motion::Id(0));
    menu.addSeparator();
    for (std::size_t index = 0; index < tracks.size(); ++index) { menu.addItem(static_cast<int>(index) + 2, juce::String(tracks[index].second), true, now == tracks[index].first); }
    motion::ui::showDocumentMenu(menu, *this, document, juce::PopupMenu::Options().withTargetComponent(&whenTiles->tile(1)).withMinimumWidth(whenTiles->tile(1).getWidth()), [burst, tracks, particles = target](int result) {
        burst(particles, result == 1 ? motion::Id(0) : tracks[static_cast<std::size_t>(result) - 2].first);
    });
}

bool MotionPropertyInspector::refreshParticles(const motion::PropertyTarget& found, double time) {
    using motion::particles::Look;
    using motion::particles::Way;
    const auto& project = processor.document.project();
    const auto* clip = motion::findClip(project, target);
    if (clip == nullptr) { return false; }
    const auto& chosen = clip->particles;
    const auto out = motion::comesOutOfParticles(project.assets, project, *clip), lined = chosen.from != 0 && !out;
    bool changed = false;
    const auto show = [&changed](juce::Component& component, bool shown) {
        if (component.isVisible() == shown) { return; }
        component.setVisible(shown);
        changed = true;
    };
    show(*wayTiles, !out);
    show(*outTiles, out);
    // What sets a burst off shows here however it was connected.
    show(*whenTiles, !out && chosen.way == Way::burst);
    if (whenTiles->isVisible()) {
        const auto setOff = motion::burstsSetOffBy(project, *clip);
        const auto song = !motion::audioTracks(processor.document.project()).empty();
        const auto listened = setOff.empty() ? juce::String() : motion::ui::trackListenedTo(processor.document.project(), setOff.front()->shape);
        whenTiles->setState(0, setOff.empty());
        whenTiles->setState(1, !setOff.empty());
        whenTiles->rename(1, listened.isNotEmpty() ? "With " + listened : song ? juce::String("With the music") : juce::String(juce::CharPointer_UTF8("With the music\xe2\x80\xa6")),
            listened.isNotEmpty() && motion::onlyLiveSound(processor.document.project(), setOff.front()->shape.track) ? "At each hit of " + listened + ", once you've recorded it"
            : listened.isNotEmpty() ? "At each hit of " + listened : song ? juce::String("At each of the music's hits") : juce::String("Choose a song, and burst at each of its hits"));
        whenTiles->setLocked(found.locked);
    }
    for (std::size_t index = 0; index < motion::particles::wayNames.size(); ++index) { wayTiles->setState(index, index == static_cast<std::size_t>(chosen.way)); }
    outTiles->setState(0, chosen.way != Way::jet);
    outTiles->setState(1, chosen.way == Way::jet);
    wayTiles->setLocked(found.locked);
    outTiles->setLocked(found.locked);
    lookList->list.setEnabled(!found.locked);
    // Every drawing here, and every other clip of particles that doesn't come
    // out of these.
    std::vector<motion::Id> others {0}, drawings;
    // By themselves they come from the clip's own place, or all over its area.
    juce::StringArray names {chosen.way == Way::fall || chosen.way == Way::drift ? "An area" : "A point"}, drawingNames;
    for (const auto& track : project.tracks) {
        for (const auto& other : track.clips) {
            if (motion::hasOwnLines(project.assets, other)) {
                drawings.push_back(other.id);
                drawingNames.add(juce::String(other.name));
                others.push_back(other.id);
                names.add(juce::String(other.name));
                continue;
            }
            const auto asset = other.id != target && other.composition == 0 ? motion::findAsset(project.assets, other.asset) : nullptr;
            const auto* generator = asset != nullptr ? motion::generatorOf(*asset) : nullptr;
            if (generator == nullptr || generator->category != motion::GeneratorCategory::particles) { continue; }
            if (motion::comesOutOf(project, other.id, target)) { continue; }
            others.push_back(other.id);
            names.add(juce::String(other.name));
        }
    }
    juce::StringArray listedNames;
    for (int index = 0; index < sourceList->list.getNumItems(); ++index) { listedNames.add(sourceList->list.getItemText(index)); }
    if (others != sources || names != listedNames) {
        sources = others;
        sourceList->list.clear(juce::dontSendNotification);
        sourceList->list.addItemList(names, 1);
    }
    juce::StringArray listedFigures;
    for (int index = firstFigure; index < lookList->list.getNumItems(); ++index) { listedFigures.add(lookList->list.getItemText(index)); }
    if (drawings != figures || drawingNames != listedFigures) {
        figures = drawings;
        lookList->list.clear(juce::dontSendNotification);
        lookList->list.addItemList(juce::StringArray(motion::particles::lookLabels.data(), firstFigure), 1);
        if (!figures.empty()) { lookList->list.addSeparator(); }
        lookList->list.addItemList(drawingNames, firstFigure + 1);
    }
    const auto figure = std::find(figures.begin(), figures.end(), chosen.drawnAs);
    lookList->list.setSelectedId(chosen.look == Look::clip && figure != figures.end() ? firstFigure + 1 + static_cast<int>(figure - figures.begin()) : static_cast<int>(chosen.look) + 1, juce::dontSendNotification);
    const auto from = std::find(sources.begin(), sources.end(), chosen.from);
    sourceList->list.setSelectedItemIndex(from != sources.end() ? static_cast<int>(from - sources.begin()) : 0, juce::dontSendNotification);
    sourceList->list.setEnabled(!found.locked && sources.size() > 1);
    // Only what does something shows.
    advancedAvailable = true;
    const auto open = advanced.getToggleState();
    show(*sourceList, open || chosen.from != 0);
    const auto still = chosen.look == Look::ripple, area = chosen.way == Way::fall || chosen.way == Way::drift;
    const auto floored = baseValue(found, "particles.floor", time) > motion::generator_specs::noFloor;
    for (auto& row : rows) {
        if (row->section != "Particles") { continue; }
        const auto& group = row->group;
        auto shown = true;
        if (group == "How many") {
            shown = !(still && out);
            const juce::String when = motion::burstsSetOffBy(project, *clip).empty() ? "" : "at each hit";
            if (row->note != when) {
                row->note = when;
                row->repaint();
            }
        } else if (group == "Area") {
            // Off lines, only how far they fall is left of it.
            shown = lined ? chosen.way == Way::fall : area;
        } else if (group == "Throw") {
            shown = chosen.way != Way::fall && !still;
        } else if (group == "Weight") {
            shown = !still;
            const auto weight = baseValue(found, "particles.weight", time);
            const juce::String feels = weight < 0 ? "floats up" : weight < 3 ? "hangs" : weight < 18 ? "like a feather" : weight < 41 ? "like a leaf" : weight < 80 ? "like a spark" : "like a stone";
            if (row->note != feels) {
                row->note = feels;
                row->repaint();
            }
        } else if (group == "Lasts") {
            shown = chosen.way != Way::fall;
        } else if (group == "Tail") {
            shown = chosen.look == Look::dot;
        } else if (group == "Size") {
            shown = chosen.look != Look::dot;
        } else if (group == "Hollow") {
            shown = !still && !area;
        } else if (group == "Swirl") {
            shown = !still;
        } else if (group == "Floor") {
            shown = !still && chosen.way != Way::fall;
        } else if (group == "Bounce") {
            shown = !still && floored && chosen.way != Way::fall;
        }
        row->applies = shown;
        show(*row, shown && (open || !isAdvanced(*row)));
    }
    return changed;
}
